#include "graphics/host_gpu/renderer/pipeline/bakeShaderWords.h"

#include <spirv/unified1/spirv.hpp>

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

namespace IR = Libs::Graphics::ShaderRecompiler::IR;
using Words  = std::vector<uint32_t>;

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (!condition) {
		std::fprintf(stderr, "FAILED: %s\n", what);
		++g_failures;
	}
}

void Op(Words& code, uint32_t opcode, const Words& operands) {
	code.push_back(static_cast<uint32_t>(operands.size() + 1u) << 16u | opcode);
	code.insert(code.end(), operands.begin(), operands.end());
}

// Ids: 1 integer type, 2 float type, 3 block, 4 another buffer, 10+n constant n, 20 pointer type.
Words Module(uint32_t binding, bool push, const Words& indices) {
	Words code {spv::MagicNumber, 0x10300u, 0u, 100u, 0u};
	Op(code, spv::OpDecorate, {3u, spv::DecorationBinding, binding});
	Op(code, spv::OpDecorate, {4u, spv::DecorationBinding, binding + 1u});
	Op(code, spv::OpTypeInt, {1u, 32u, 0u});
	Op(code, spv::OpTypeFloat, {2u, 32u});
	for (uint32_t value = 0; value < 8u; ++value) Op(code, spv::OpConstant, {1u, 10u + value, value});
	Op(code, spv::OpVariable, {20u, 3u, static_cast<uint32_t>(push ? spv::StorageClassPushConstant : spv::StorageClassStorageBuffer)});
	Op(code, spv::OpVariable, {20u, 4u, spv::StorageClassStorageBuffer});
	Op(code, spv::OpFunction, {30u, 31u, 0u, 32u});
	uint32_t id = 40u;
	for (const auto index: indices) {
		Op(code, spv::OpAccessChain, {20u, id, 3u, 10u, 10u + index});
		Op(code, spv::OpLoad, {1u, id + 1u, id});
		id += 2u;
	}
	Op(code, spv::OpAccessChain, {20u, id, 4u, 10u, 12u});
	Op(code, spv::OpLoad, {1u, id + 1u, id});
	Op(code, spv::OpFunctionEnd, {});
	return code;
}

struct Seen {
	uint32_t loads = 0;
	Words    copies; // result id, value
	uint32_t bound = 0;
	bool     whole = true;
};

Seen Read(const Words& code) {
	Seen  seen;
	Words values(256u, UINT32_MAX);
	if (code.size() < 5u) {
		seen.whole = false;
		return seen;
	}
	seen.bound = code[3];
	for (size_t at = 5; at < code.size();) {
		const auto length = code[at] >> 16u;
		const auto opcode = code[at] & 0xffffu;
		if (length == 0 || length > code.size() - at) {
			seen.whole = false;
			break;
		}
		if (opcode == spv::OpConstant) values.at(code[at + 2u]) = code[at + 3u];
		if (opcode == spv::OpLoad) ++seen.loads;
		if (opcode == spv::OpCopyObject) seen.copies.insert(seen.copies.end(), {code[at + 2u], values.at(code[at + 3u])});
		at += length;
	}
	return seen;
}

}

int main() {
	using Libs::Graphics::BakeShaderWords;
	IR::CompiledShaderInfo info {};
	const auto binding = IR::NativeBinding(Libs::Graphics::ShaderType::Compute, IR::DescriptorBindingKind::ShaderData);
	info.bindings.push_data_start_dword = IR::PushData::NoStart;
	const Words values {0x111u, 0x222u, 0x111u};

	// Words 2, 3 and 4 become constants; words 1 and 5 and the other buffer are still read.
	auto seen = Read(BakeShaderWords(Module(binding, false, {1u, 2u, 3u, 4u, 5u}), info, 2u, values));
	Check(seen.whole && seen.loads == 3u, "only the named words are replaced");
	Check(seen.copies == Words {43u, 0x111u, 45u, 0x222u, 47u, 0x111u}, "each word gets its own value");
	Check(seen.bound == 102u, "equal values share one constant");

	Check(BakeShaderWords(Module(binding, false, {0u, 1u, 5u}), info, 2u, values).empty(), "nothing to replace");
	Check(BakeShaderWords(Module(binding + 7u, false, {2u}), info, 2u, values).empty(), "another binding is left alone");
	Check(BakeShaderWords({}, info, 2u, values).empty(), "no code");
	auto cut = Module(binding, false, {2u});
	cut.back() = 9u << 16u;
	Check(BakeShaderWords(cut, info, 2u, values).empty(), "damaged code is refused");

	auto       pixel       = info;
	const auto pixel_place = IR::NativeBinding(Libs::Graphics::ShaderType::Pixel, IR::DescriptorBindingKind::ShaderData);
	pixel.stage            = Libs::Graphics::ShaderType::Pixel;
	seen                   = Read(BakeShaderWords(Module(pixel_place, false, {1u, 3u}), pixel, 2u, values));
	Check(pixel_place != binding && seen.whole && seen.loads == 2u && seen.copies.size() == 2u && seen.copies[1] == 0x222u,
	      "a pixel shader's words are found at its own binding");
	Check(BakeShaderWords(Module(binding, false, {3u}), pixel, 2u, values).empty(), "a pixel shader leaves the vertex shader's words");

	info.bindings.push_data_start_dword = 3u;
	seen = Read(BakeShaderWords(Module(binding, true, {2u, 5u, 6u, 7u}), info, 2u, values));
	Check(seen.whole && seen.loads == 2u && seen.copies == Words {43u, 0x111u, 45u, 0x222u, 47u, 0x111u},
	      "push constants count from their start");

	if (g_failures == 0) std::puts("kyty_shim_tailored_compute: ok");
	return g_failures == 0 ? 0 : 1;
}
