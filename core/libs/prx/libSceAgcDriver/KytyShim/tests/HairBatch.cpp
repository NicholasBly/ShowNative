#include "graphics/host_gpu/renderer/hairBatch.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineStoreTypes.h"
#include "graphics/shader/recompiler/ir/ResourceSnapshot.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>

namespace {

using namespace Libs::Graphics;
namespace IR = Libs::Graphics::ShaderRecompiler::IR;
using Kind   = HairMove::Kind;

constexpr uint64_t Pool    = 0x1388420000ull;
constexpr uint64_t Scratch = 0x9000000000ull;

int g_failures    = 0;
int g_allocations = 0;

void Check(bool condition, const char* what) {
	if (condition) return;
	std::fprintf(stderr, "FAILED: %s\n", what);
	g_failures++;
}

uint64_t Allocate(uint64_t) {
	g_allocations++;
	return Scratch;
}

IR::DescriptorValue Buffer(uint64_t address, uint32_t bytes) {
	IR::DescriptorValue value;
	value.dwords[0]   = static_cast<uint32_t>(address);
	value.dwords[1]   = static_cast<uint32_t>(address >> 32u) | 4u << 16u;
	value.dwords[2]   = bytes / 4u;
	value.dword_count = 4;
	return value;
}

uint64_t Address(const IR::DescriptorValue& value) {
	return value.dwords[0] | (uint64_t {value.dwords[1] & 0xffffu} << 32u);
}

// One stage that writes (a job) or reads (a draw) the given ranges, and reads something outside of them.
struct Stage {
	std::unique_ptr<ShaderModule> module = std::make_unique<ShaderModule>();
	IR::ResourceSnapshot          resources;
	ShaderStageRuntime            runtime;

	Stage(bool writes, uint64_t first, uint32_t first_bytes, uint64_t second, uint32_t second_bytes) {
		module->info.info.buffers.resize(3);
		module->info.info.buffers[0].written = writes;
		module->info.info.buffers[1].written = writes;
		resources.buffers.push_back(Buffer(first, first_bytes));
		resources.buffers.push_back(Buffer(second, second_bytes));
		resources.buffers.push_back(Buffer(0x200800000ull, 256));
		runtime = {.module = module.get(), .resources = &resources};
	}
};

const Stage& HeadA() {
	static const Stage stage(true, Pool, 0x10000, Pool + 0x10000, 0x8000);
	return stage;
}
const Stage& HeadB() {
	static const Stage stage(true, Pool, 0x20000, Pool + 0x20000, 0x100);
	return stage;
}

const Stage& Elsewhere() {
	static const Stage stage(true, 0x200900000ull, 64, 0x200910000ull, 64);
	return stage;
}

HairMove Draw(HairScratch& scratch, const Stage& stage, uint64_t program = 1) {
	const std::array<const ShaderStageRuntime*, 1> stages {&stage.runtime};
	return scratch.NoteDraw(program, 2, stages, 0);
}

void HeadsGetTheirOwnMemory() {
	HairScratch scratch;
	Check(!scratch.NoteJob(&HeadA().runtime, true).Active(), "a job before the first draw may be in the middle of a head");
	scratch.NoteDrawn();
	const auto a1 = scratch.NoteJob(&HeadA().runtime, true);
	const auto a2 = scratch.NoteJob(&HeadA().runtime, false);
	Check(a1.kind == Kind::FirstJob && a2.kind == Kind::Job && a1.delta == a2.delta, "the jobs of a head share its memory");
	Check(a1.Moved(Pool) == Scratch, "the first head begins the memory");
	const Stage reader(false, Pool, 0x10000, Pool + 0x10000, 0x8000);
	const auto  draw_a = Draw(scratch, reader);
	Check(draw_a.kind == Kind::Draw && draw_a.delta == a1.delta, "the draws of a head read its memory");
	const auto b = scratch.NoteJob(&HeadB().runtime, true);
	Check(b.kind == Kind::Job, "the next head belongs to the same run");
	Check(b.Moved(Pool) >= a1.Moved(Pool + 0x18000), "the next head has other memory");
	Check(b.Moved(Pool + 0x400000) == Pool + 0x400000, "other addresses stay");
	Check(!Draw(scratch, Stage(false, 0x200900000ull, 64, 0x200910000ull, 64), 7).Active(), "a draw without hair is left alone");
	Check(!scratch.MustPrepare(7, 2) && scratch.MustPrepare(1, 2) && scratch.MustPrepare(8, 2), "which draws need preparation");
	Check(!scratch.NoteDraw(7, 2, {}, 0).Active(), "a draw known to be without hair keeps the fast path");
	Check(scratch.NoteDraw(7, 2, {}, Pool).Active(), "an index list in the hair memory counts");
	Check(scratch.NoteDraw(1, 2, {}, 0).Active(), "a hair draw that could not be prepared moves too");
}

void HeadsMoveWhole() {
	HairScratch scratch;
	scratch.NoteDrawn();
	const auto first = scratch.NoteJob(&HeadA().runtime, true);
	const auto blind = scratch.NoteJob(nullptr, false);
	Check(blind.kind == Kind::Job && blind.delta == first.delta, "a job that could not be prepared stays with its head");
	const auto waited = scratch.NoteJob(&HeadA().runtime, true);
	Check(waited.kind == Kind::FirstJob && waited.delta == first.delta, "a wait inside of a head is kept, the memory too");
	scratch.NoteOtherJob(&Elsewhere().runtime);
	const auto after = scratch.NoteJob(&HeadA().runtime, false);
	Check(after.kind == Kind::FirstJob && after.delta == first.delta, "a job in between ends the run, not the head");
	scratch.NoteDrawn();
	Check(!scratch.NoteJob(nullptr, true).Active(), "a head that begins with an unknown job is not moved");
	Check(!scratch.NoteJob(&HeadA().runtime, false).Active(), "and neither is the rest of it");
	Check(!Draw(scratch, HeadA()).Active(), "nor its draws");
	scratch.NoteDrawn();
	const auto next = scratch.NoteJob(&HeadA().runtime, true);
	Check(next.kind == Kind::FirstJob, "the head after it moves again");
	scratch.NoteOtherJob(&HeadA().runtime);
	Check(!scratch.Active(), "another program that uses the memory ends it");
}

IR::DescriptorValue Records(uint64_t address, uint32_t stride, uint32_t count) {
	auto value      = Buffer(address, 4);
	value.dwords[1] = static_cast<uint32_t>(address >> 32u) | stride << 16u;
	value.dwords[2] = count;
	return value;
}

// Every program that builds hair counts, also one never seen before.
void Builders() {
	Stage builder(true, Pool, 48, Pool, 40);
	auto& infos      = builder.module->info.info.buffers;
	auto& buffers    = builder.resources.buffers;
	infos[2].written = true;
	buffers          = {Records(Pool, 48, 100), Records(Pool + 0x2000, 40, 100), Records(Pool + 0x4000, 4, 900)};
	Check(HairScratch::Builds(builder.runtime), "strands, points and indices are hair");
	infos.resize(5);
	infos[4].written = true;
	buffers.push_back(Buffer(0x200800000ull, 256));
	buffers.push_back(Records(0, 0, 0));
	Check(HairScratch::Builds(builder.runtime), "what it reads and an empty output do not matter");
	buffers[4] = Records(Pool + 0x8000, 16, 8);
	Check(!HairScratch::Builds(builder.runtime), "one more output is something else");
	buffers[4] = Records(0, 0, 0);
	buffers[1] = Records(Pool + 0x2000, 24, 100);
	Check(!HairScratch::Builds(builder.runtime), "other records are something else");
	buffers[1] = Records(Pool + 0x2000, 4, 100);
	Check(!HairScratch::Builds(builder.runtime) && !HairScratch::Builds(HeadA().runtime), "each kind of record once");
}

// A part of the head that some other job made is where the game has it: the rest has to stay there too.
void OthersKeepTheHead() {
	HairScratch scratch;
	scratch.NoteDrawn();
	scratch.NoteOtherJob(&HeadB().runtime);
	Check(!scratch.NoteJob(&HeadA().runtime, false).Active() && !scratch.NoteJob(&HeadA().runtime, true).Active() &&
	          !Draw(scratch, HeadA()).Active(),
	      "a head with a part of an unknown job is not moved");
	scratch.NoteDrawn();
	scratch.NoteOtherJob(&Elsewhere().runtime);
	Check(scratch.NoteJob(&HeadA().runtime, true).Active(), "the next one is, jobs elsewhere do not matter");
	scratch.NoteOtherJob(&HeadB().runtime);
	scratch.NoteDrawn();
	Check(scratch.NoteJob(&HeadA().runtime, true).Active(), "what was written before the last draw does not matter");
}

// One round of the light of a head: what comes before its hair, the hair in two parts with a draw each, the evaluation
// in two parts. Returns how many operations were left out.
int Round(HairBake& bake, uint64_t submit, uint64_t head, uint64_t result, uint64_t before = 5) {
	using Step  = HairBake::Step;
	int  left   = 0;
	auto handle = [&](Step step, uint64_t what, uint64_t id) {
		if (bake.Skipping() && bake.Continues(step, submit)) {
			left++;
		} else if (bake.Note(step, submit, what, id)) {
			left++;
		}
	};
	handle(Step::Draw, before, 0);
	handle(Step::Other, 7, 0);
	for (uint64_t part = 0; part < 2; part++) {
		handle(Step::Build, 0, head + part);
		handle(Step::Build, 0, head + part);
		handle(Step::Draw, 3, 0);
	}
	handle(Step::Evaluate, 0, result);
	handle(Step::Evaluate, 0, result + 1);
	return left;
}

void RoundsAreLeftOut() {
	HairBake bake(3);
	int      done = 0, whole = 0;
	for (int round = 0; round < 102; round++) {
		const int left = Round(bake, 1, 100, 200);
		if (left == 0) done++;
		if (left == 8) whole++;
	}
	Check(done == 35 && whole == 67, "the first two rounds and then every third are done, the others left out from the hair on");
	Check(Round(bake, 1, 300, 400) == 0 && Round(bake, 1, 300, 400) == 0, "the next head starts with whole rounds");
	Check(Round(bake, 1, 300, 400) == 8, "and then leaves out too");

	HairBake other(3);
	for (int round = 0; round < 2; round++) (void)Round(other, 1, 100, 200);
	Check(Round(other, 1, 101, 200) == 0, "another head is done");
	HairBake changed(3);
	for (int round = 0; round < 2; round++) (void)Round(changed, 1, 100, 200);
	Check(Round(changed, 1, 100, 200, 6) == 0, "hair after something else is not a round");
	HairBake submits(3);
	for (int round = 0; round < 2; round++) (void)Round(submits, 1, 100, 200);
	Check(Round(submits, 2, 100, 200) == 0, "nor is hair of another submission");

	HairBake   ended(3);
	using Step = HairBake::Step;
	for (int round = 0; round < 2; round++) (void)Round(ended, 1, 100, 200);
	(void)ended.Note(Step::Draw, 1, 5, 0);
	(void)ended.Note(Step::Other, 1, 7, 0);
	Check(ended.Note(Step::Build, 1, 0, 100) && ended.Skipping(), "a round is left out");
	Check(!ended.Continues(Step::Other, 1) && !ended.Skipping(), "another job ends that at once");
	Check(!ended.Note(Step::Build, 1, 0, 100), "and the hair after it is done");

	HairBake every(1);
	int      left = 0;
	for (int round = 0; round < 10; round++) left += Round(every, 1, 100, 200);
	Check(left == 0, "with a step of one all are done");
}

void RunsStartOver() {
	HairScratch scratch;
	const Stage big(true, Pool, 100u << 20u, Pool + (100u << 20u), 0x100);
	uint32_t    restarts = 0;
	for (int head = 0; head < 6; head++) {
		scratch.NoteDrawn();
		const auto move = scratch.NoteJob(&big.runtime, true);
		Check(move.Active() && move.Moved(Pool) >= Scratch, "a big head gets memory");
		Check(move.Moved(big.resources.buffers[1].dwords[0] | (Pool >> 32u << 32u)) + 0x100 <= HairScratch::Region().second,
		      "a head stays inside of the memory");
		restarts += move.kind == Kind::FirstJob;
	}
	Check(restarts == 3, "full memory starts a new run");
	const Stage huge(true, Pool, 300u << 20u, Pool + (300u << 20u), 0x100);
	scratch.NoteDrawn();
	Check(!scratch.NoteJob(&huge.runtime, true).Active(), "a head larger than the memory stays where it is");
}

void Addresses() {
	const HairMove move {.low = Pool, .high = Pool + 0x18000, .delta = Scratch - Pool, .kind = Kind::Draw};
	Stage          stage(false, Pool, 0x10000, Pool + 0x10000, 0x8000);
	const auto     before  = stage.resources.buffers;
	auto           runtime = stage.runtime;
	IR::ResourceSnapshot copy;
	move.Apply(runtime, copy);
	Check(runtime.resources == &copy && stage.resources.buffers == before, "a copy is changed, not the original");
	Check(Address(copy.buffers[0]) == Scratch && Address(copy.buffers[1]) == Scratch + 0x10000, "new addresses");
	Check(copy.buffers[0].dwords[1] >> 16u == before[0].dwords[1] >> 16u && copy.buffers[2] == before[2], "the rest stays");
	move.MoveOwned(stage.runtime);
	Check(stage.resources.buffers == copy.buffers, "in place it is the same");
	auto again = stage.runtime;
	move.Apply(again, copy);
	Check(again.resources == &stage.resources, "moved once, not twice");
}

}

int main() {
	HairScratch::SetAllocator(nullptr);
	{
		HairScratch scratch;
		scratch.NoteDrawn();
		Check(!scratch.NoteJob(&HeadA().runtime, true).Active(), "without memory nothing moves");
	}
	HairScratch::SetAllocator(&Allocate);
	HeadsGetTheirOwnMemory();
	HeadsMoveWhole();
	Builders();
	OthersKeepTheHead();
	RunsStartOver();
	RoundsAreLeftOut();
	Addresses();
	Check(g_allocations == 1, "the memory is allocated once");
	if (g_failures == 0) std::puts("kyty_shim_hair_batch: ok");
	return g_failures == 0 ? 0 : 1;
}
