#include "graphics/host_gpu/renderer/clothBatch.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineStoreTypes.h"
#include "graphics/shader/recompiler/ir/ResourceSnapshot.h"

#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>

namespace {

using namespace Libs::Graphics;
namespace IR = Libs::Graphics::ShaderRecompiler::IR;

constexpr uint64_t Region = 0x9000000000ull;
constexpr uint64_t Table  = 0x14ae2df100ull;
constexpr uint64_t Copy   = 0x14adfd6ff0ull;

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (condition) return;
	std::fprintf(stderr, "FAILED: %s\n", what);
	g_failures++;
}

struct Use {
	uint64_t address;
	uint32_t bytes;
	bool     written;
};

struct Stage {
	std::unique_ptr<ShaderModule> module = std::make_unique<ShaderModule>();
	IR::ResourceSnapshot          resources;
	ShaderStageRuntime            runtime;

	Stage(std::initializer_list<Use> uses) {
		for (const auto& use: uses) {
			IR::DescriptorValue value;
			value.dwords[0]   = static_cast<uint32_t>(use.address);
			value.dwords[1]   = static_cast<uint32_t>(use.address >> 32u) | 4u << 16u;
			value.dwords[2]   = use.bytes / 4u;
			value.dword_count = 4;
			resources.buffers.push_back(value);
			module->info.info.buffers.emplace_back().written = use.written;
		}
		runtime = {.module = module.get(), .resources = &resources};
	}
};

// The jobs of one player, whose points and normals are at the address.
struct Player {
	Stage table, copy, move, finish;

	explicit Player(uint64_t points, uint32_t table_bytes = 0xb2c80)
	    : table({{0x20d1714d0ull, 32, false}, {Table, table_bytes, true}}),
	      copy({{points, 0x6930, false}, {Copy, 0x6930, true}}),
	      move({{Copy, 0x6930, false}, {Table, table_bytes, false}, {points, 0x6930, true}}),
	      finish({{points, 0x6930, false}, {points + 0x10000, 0xd260, true}}) {}
};

struct Result {
	HairMove  move;
	ClothStep step;
};

Result Note(ClothScratch& scratch, const Stage& stage, uint64_t hash) {
	Result result;
	result.move = scratch.NoteJob(&stage.runtime, hash, hash, result.step);
	return result;
}

void PlayersGetTheirOwnMemory() {
	ClothScratch scratch;
	const Player a(0x14aed00000ull), b(0x14aee00000ull);
	const auto   table_a = Note(scratch, a.table, ClothScratch::TableProgram);
	Check(table_a.move.Active() && table_a.step.step == 0 && !table_a.step.flush, "the table is made at its place");
	const auto copy_a = Note(scratch, a.copy, ClothScratch::CopyProgram);
	const auto move_a = Note(scratch, a.move, ClothScratch::MoveProgram);
	const auto last_a = Note(scratch, a.copy, ClothScratch::CopyProgram);
	const auto done_a = Note(scratch, a.finish, ClothScratch::FinishProgram);
	Check(copy_a.step.step == 1 && move_a.step.step == 2 && last_a.step.step == 3, "steps count up");
	Check(done_a.step.step == ClothScratch::LastStep && !scratch.Active(), "the normals come last and end the player");
	Check(move_a.move.Moved(Table) == table_a.move.Moved(Table) && move_a.move.Moved(Copy) == copy_a.move.Moved(Copy),
	      "a player's jobs share its memory");
	Check(move_a.move.Moved(0x14aed00000ull) == 0x14aed00000ull, "the points stay");
	(void)Note(scratch, b.table, ClothScratch::TableProgram);
	const auto copy_b = Note(scratch, b.copy, ClothScratch::CopyProgram);
	Check(copy_b.step.step == 1, "the next player begins at the first step");
	Check(copy_b.move.Moved(Table) >= copy_a.move.Moved(Copy) + 0x6930 &&
	          copy_b.move.Moved(Copy) >= copy_b.move.Moved(Table) + 0xb2c80,
	      "nobody shares memory");
	(void)Note(scratch, b.finish, ClothScratch::FinishProgram);
	const Stage other({{0x20d175490ull, 16, false}, {0x148102fda0ull, 16, true}});
	const auto  loose = Note(scratch, other, ClothScratch::CopyProgram);
	Check(!loose.move.Active() && loose.step.step == 0, "a copy outside of a player is left alone");
}

void UnknownJobs() {
	ClothScratch scratch;
	const Player a(0x14aed00000ull);
	ClothStep    step;
	Check(!scratch.NoteJob(nullptr, 0, ClothScratch::TableProgram, step).Active(), "an unknown program");
	(void)Note(scratch, a.table, ClothScratch::TableProgram);
	(void)Note(scratch, a.copy, ClothScratch::CopyProgram);
	(void)Note(scratch, a.move, ClothScratch::MoveProgram);
	const auto blind = scratch.NoteJob(nullptr, 0, ClothScratch::MoveProgram, step);
	Check(blind.Active() && step.step == 0, "a job that could not be prepared moves, but is not held");
	Check(!scratch.NoteJob(nullptr, 0, ClothScratch::TableProgram, step).Active() && !scratch.Active(),
	      "a player that begins with one stays where it is");
	Check(!Note(scratch, a.copy, ClothScratch::CopyProgram).move.Active(), "and so does the rest of it");
	(void)Note(scratch, a.table, ClothScratch::TableProgram);
	const Stage huge({{0x14aed00000ull, 2u << 20u, false}, {Copy, 2u << 20u, true}});
	Check(Note(scratch, huge, ClothScratch::CopyProgram).step.step == 0 &&
	          Note(scratch, a.move, ClothScratch::MoveProgram).step.step == 0,
	      "without memory for the copy nothing is held");
}

void MemoryStartsOver() {
	ClothScratch scratch;
	const Player a(0x14aed00000ull);
	const auto [begin, end] = HairScratch::ClothRegion();
	int flushes = 0;
	for (int i = 0; i < 100; i++) {
		const auto table = Note(scratch, a.table, ClothScratch::TableProgram);
		const auto copy  = Note(scratch, a.copy, ClothScratch::CopyProgram);
		Check(table.move.Moved(Table) >= begin && copy.move.Moved(Copy) + 0x6930 <= end, "stays inside of the memory");
		flushes += table.step.flush;
		(void)Note(scratch, a.finish, ClothScratch::FinishProgram);
	}
	Check(flushes >= 2 && flushes <= 4, "used memory is only used again after what is held is done");
	const Player big(0x14aed00000ull, 40u << 20u);
	Check(!Note(scratch, big.table, ClothScratch::TableProgram).move.Active(), "a table larger than the memory stays");
}

void Conflicts() {
	ClothScratch scratch;
	ClothMemory  memory;
	const Player a(0x14aed00000ull), b(0x14aee00000ull);
	Check(memory.Empty() && !memory.Touches(a.move.runtime), "nothing held");
	const auto hold = [&](const Player& player) {
		Note(scratch, player.table, ClothScratch::TableProgram).move.MoveOwned(player.table.runtime);
		Check(!memory.Touches(player.table.runtime), "the next player's table passes the held jobs");
		for (const auto& [stage, hash]: {std::pair {&player.copy, ClothScratch::CopyProgram},
		                                 std::pair {&player.move, ClothScratch::MoveProgram},
		                                 std::pair {&player.finish, ClothScratch::FinishProgram}}) {
			Note(scratch, *stage, hash).move.MoveOwned(stage->runtime);
			memory.Add(stage->runtime);
		}
	};
	hold(a);
	hold(b);
	const Stage reads_normals({{0x14aed10000ull + 0xd000, 64, false}, {0x1480000000ull, 64, true}});
	const Stage writes_points({{0x14aee00000ull, 64, true}});
	const Stage other({{0x14aee00000ull + 0x6930, 64, true}, {0x1480000000ull, 64, false}});
	Check(memory.Touches(reads_normals.runtime), "a reader of the normals waits");
	Check(memory.Touches(writes_points.runtime), "so does a writer of the points");
	Check(!memory.Touches(other.runtime), "neighbours do not");
	memory.AddWritten(0x1480000020ull, 8);
	Check(memory.Touches(other.runtime), "what a held label writes counts");
	memory.Clear();
	Check(memory.Empty() && !memory.Touches(reads_normals.runtime), "done jobs hold nobody up");
}

}

int main() {
	HairScratch::SetAllocator(nullptr);
	{
		ClothScratch scratch;
		const Player a(0x14aed00000ull);
		Check(!Note(scratch, a.table, ClothScratch::TableProgram).move.Active(), "without memory nothing moves");
	}
	HairScratch::SetAllocator([](uint64_t) -> uint64_t { return Region; });
	PlayersGetTheirOwnMemory();
	UnknownJobs();
	MemoryStartsOver();
	Conflicts();
	if (g_failures == 0) std::puts("kyty_shim_cloth_batch: ok");
	return g_failures == 0 ? 0 : 1;
}
