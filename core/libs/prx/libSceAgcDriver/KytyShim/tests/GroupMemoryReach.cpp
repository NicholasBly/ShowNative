#include "graphics/shader/recompiler/ShaderRecompiler.h"
#include "graphics/shader/recompiler/ir/ShaderIR.h"
#include "graphics/shader/recompiler/ir/passes/ResourceMaterialization.h"
#include "graphics/shader/recompiler/ir/passes/ValueLimit.h"
#include "graphics/shader/shaderCompiler.h"

#include <spirv/unified1/spirv.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Libs::Graphics;
namespace Recompiler = Libs::Graphics::ShaderRecompiler;
namespace IR         = Recompiler::IR;

constexpr uint32_t LaneTimesFour   = 0x34020082u; // v1 = lane * 4
constexpr uint32_t LaneTimesSixteen = 0x34020084u;
constexpr uint32_t SixteenthS2     = 0x8f038402u;
constexpr uint32_t WriteFourWords  = 0xdb7c0000u;
constexpr uint32_t ReadFourWords   = 0xdbfc0000u;
constexpr uint32_t OnlyLaneZero    = 0x7da40080u; // exec = lane == 0
constexpr uint32_t ClearV11        = 0x7e160280u;
constexpr uint32_t ClearS2         = 0xbe820380u;
constexpr uint32_t FourthS2        = 0x8f038202u; // s3 = s2 * 4
constexpr uint32_t V2FromS3        = 0x7e040203u;
constexpr uint32_t AddV2ToV11      = 0x4a161702u;
constexpr uint32_t IncrementS2     = 0x80028102u;
constexpr uint32_t S2Below32       = 0xbf0aa002u;
constexpr uint32_t S2BelowS1       = 0xbf0a0102u;
constexpr uint32_t LoopBack        = 0xbf85fff7u;
constexpr uint32_t WaitAll         = 0xbf8c0000u;
constexpr uint32_t EndProgram      = 0xbf810000u;
constexpr uint32_t WriteWord       = 0xd8340000u;
constexpr uint32_t ReadWord        = 0xd8d80000u;
constexpr uint32_t LaneIntoGroup   = 0x00000001u; // address v1, data v0
constexpr uint32_t SumIntoGroup    = 0x00000b01u; // address v1, data v11
constexpr uint32_t V2FromGroupAtV2 = 0x02000002u;

int g_failures = 0;

void Check(bool condition, const std::string& what) {
	if (condition) return;
	std::fprintf(stderr, "FAILED: %s\n", what.c_str());
	g_failures++;
}

struct Case {
	uint32_t compare     = S2Below32;
	uint32_t read_offset = 0u;
	uint32_t dwords      = 64u;
	bool     one_lane    = false;
	uint32_t subgroup    = 64u;
	bool     four_words  = false;
};

struct Outcome {
	std::vector<uint32_t> read_limits;
	std::vector<uint32_t> write_limits;
	uint32_t              comparisons_with_size = 0;
	bool                  ok                    = false;
};

// Every lane writes a word, then the words are added up in a loop, by all lanes or by the first one.
std::vector<uint32_t> Program(const Case& setup) {
	const auto write = setup.four_words ? WriteFourWords : WriteWord;
	const auto read  = setup.four_words ? ReadFourWords : ReadWord;
	std::vector<uint32_t> code {setup.four_words ? LaneTimesSixteen : LaneTimesFour, write, LaneIntoGroup, ClearV11};
	if (setup.one_lane) code.push_back(OnlyLaneZero);
	code.insert(code.end(), {ClearS2, setup.four_words ? SixteenthS2 : FourthS2, V2FromS3, read | setup.read_offset, V2FromGroupAtV2, WaitAll, AddV2ToV11, IncrementS2,
	                         setup.compare, LoopBack, write, SumIntoGroup, EndProgram});
	return code;
}

uint32_t ComparisonsWith(const std::vector<uint32_t>& words, uint32_t number) {
	std::vector<uint32_t> ids;
	uint32_t              count = 0;
	for (size_t at = 5; at < words.size();) {
		const auto size = words[at] >> 16u;
		const auto op   = words[at] & 0xffffu;
		if (size == 0u) break;
		if (op == spv::OpConstant && size == 4u && words[at + 3u] == number) ids.push_back(words[at + 2u]);
		if (op == spv::OpULessThan && std::ranges::find(ids, words[at + 4u]) != ids.end()) count++;
		at += size;
	}
	return count;
}

Outcome Run(const Case& setup) {
	Outcome                     outcome;
	const auto                  code = Program(setup);
	const std::vector<uint32_t> user_data(4, 0u);
	ShaderComputeInputInfo      info {};
	info.wave_size          = 64;
	info.host_subgroup_size = setup.subgroup;
	info.threads_num[0]     = 64;
	info.threads_num[1]     = 1;
	info.threads_num[2]     = 1;
	info.thread_ids_num     = 1;
	info.lds_size_dwords    = setup.dwords;
	Recompiler::CompileOptions options;
	options.stage              = ShaderType::Compute;
	options.wave_size          = 64;
	options.shader_hash        = 0x53u;
	options.dump_ir            = false;
	options.user_data          = user_data;
	options.input_info.compute = &info;
	const auto source          = Recompiler::PrepareShaderSource(code, options);
	auto       translated      = Recompiler::TranslateProgram(source.decoded, options);
	for (const auto* block: translated.program.blocks) {
		for (const auto& inst: *block) {
			const bool read = inst.GetOpcode() == IR::ValueOpcode::LoadSharedU32;
			if (!read && inst.GetOpcode() != IR::ValueOpcode::WriteSharedU32) continue;
			const auto limit = IR::ValueLimit({64u, 1u, 1u}).Of(inst.Arg(0), inst.Arg(inst.NumArgs() - 1));
			(read ? outcome.read_limits : outcome.write_limits).push_back(limit);
		}
	}
	const auto                 plan = IR::ExtractResourcePlan(translated.program);
	IR::ResourceSnapshot       snapshot;
	IR::ResourceSpecialization specialization;
	const IR::SrtRuntime       runtime {.user_data = user_data};
	if (!IR::MaterializeResources(plan, runtime, snapshot, specialization)) return outcome;
	const auto compiled           = Recompiler::CompileProgram(std::move(translated), options, specialization, 0u);
	outcome.ok                    = !compiled.spirv.empty();
	outcome.comparisons_with_size = ComparisonsWith(compiled.spirv, setup.dwords);
	return outcome;
}

using Limits = std::vector<uint32_t>;

}

int main() {
	const auto all = Run({});
	Check(all.ok && all.read_limits == Limits {124u}, "a counter that stops at 32 reads up to word 31");
	Check(all.write_limits == Limits {252u, 252u}, "a lane writes its own word");
	Check(all.comparisons_with_size == 0u, "nothing is compared with the size of the memory where every word fits");

	const auto one = Run({.one_lane = true});
	Check(one.ok && one.read_limits == Limits {124u}, "the address of the lanes that do not read does not count");
	Check(one.comparisons_with_size == 0u, "one lane: nothing is compared either");

	const auto halves = Run({.one_lane = true, .subgroup = 32u});
	Check(halves.ok && halves.comparisons_with_size == 0u, "a wave that runs in two halves needs no comparison either");

	const auto wide = Run({.dwords = 256u, .one_lane = true, .subgroup = 32u, .four_words = true});
	Check(wide.ok && wide.comparisons_with_size == 0u, "four words at once are no different");

	const auto wide_small = Run({.dwords = 255u, .one_lane = true, .subgroup = 32u, .four_words = true});
	Check(wide_small.ok && wide_small.comparisons_with_size == 2u, "only the last of four words stays checked when it alone may not fit");

	const auto open = Run({.compare = S2BelowS1, .dwords = 77u});
	Check(open.ok && open.read_limits == Limits {IR::ValueLimit::Unknown}, "a counter without a known end has no limit");
	Check(open.comparisons_with_size == 1u, "its read stays checked, the writes do not");

	const auto small = Run({.dwords = 63u});
	Check(small.ok && small.comparisons_with_size == 2u, "memory of 63 words: the writes stay checked, the read does not");

	const auto moved = Run({.read_offset = 132u, .dwords = 64u});
	Check(moved.ok && moved.comparisons_with_size == 1u, "an offset past the end keeps the check of the read");

	const auto moved_fits = Run({.read_offset = 128u, .dwords = 64u});
	Check(moved_fits.ok && moved_fits.comparisons_with_size == 0u, "an offset that fits needs none");

	if (g_failures == 0) std::printf("kyty_shim_group_memory_reach: ok\n");
	return g_failures == 0 ? 0 : 1;
}
