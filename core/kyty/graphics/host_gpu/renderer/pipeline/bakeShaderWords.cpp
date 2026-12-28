#include "graphics/host_gpu/renderer/pipeline/bakeShaderWords.h"

#include <spirv/unified1/spirv.hpp>

#include <cstddef>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace Libs::Graphics {

std::vector<uint32_t> BakeShaderWords(std::span<const uint32_t>                       spirv,
                                      const ShaderRecompiler::IR::CompiledShaderInfo& info, uint32_t first,
                                      std::span<const uint32_t> words) {
	constexpr size_t HeaderWords = 5;
	if (spirv.size() < HeaderWords || words.empty()) return {};
	const auto& layout  = info.bindings;
	const bool  push    = layout.UsesPushData();
	const auto  offset  = push ? layout.push_data_start_dword : 0u;
	const auto  binding = ShaderRecompiler::IR::NativeBinding(info.stage,
	                                                          ShaderRecompiler::IR::DescriptorBindingKind::ShaderData);

	std::optional<uint32_t>                block;
	std::unordered_set<uint32_t>           integers;
	std::unordered_map<uint32_t, uint32_t> constants;
	std::unordered_map<uint32_t, uint32_t> pointers;
	size_t                                 functions = 0;
	uint32_t                               type      = 0;
	struct Load {
		size_t   at;
		uint32_t value;
	};
	std::vector<Load> loads;
	for (size_t at = HeaderWords; at < spirv.size();) {
		const auto length = spirv[at] >> 16u;
		const auto opcode = spirv[at] & 0xffffu;
		if (length == 0 || length > spirv.size() - at) return {};
		const auto* in = &spirv[at];
		if (opcode == spv::OpDecorate && length == 4 && in[2] == spv::DecorationBinding && !push && in[3] == binding) {
			block = in[1];
		} else if (opcode == spv::OpVariable && push && in[3] == spv::StorageClassPushConstant) {
			block = in[2];
		} else if (opcode == spv::OpTypeInt && in[2] == 32u) {
			integers.insert(in[1]);
		} else if (opcode == spv::OpConstant && length == 4 && integers.contains(in[1])) {
			constants.emplace(in[2], in[3]);
		} else if (opcode == spv::OpFunction && functions == 0) {
			functions = at;
		} else if (opcode == spv::OpAccessChain && length == 6 && block && in[3] == *block) {
			const auto index = constants.find(in[5]);
			if (index != constants.end() && index->second >= offset + first &&
			    index->second - offset - first < words.size()) {
				pointers.emplace(in[2], words[index->second - offset - first]);
			}
		} else if (opcode == spv::OpLoad) {
			const auto pointer = pointers.find(in[3]);
			if (pointer != pointers.end() && integers.contains(in[1]) && (type == 0 || type == in[1])) {
				type = in[1];
				loads.push_back({at, pointer->second});
			}
		}
		at += length;
	}
	if (loads.empty() || functions == 0) return {};

	uint32_t                               bound = spirv[3];
	std::unordered_map<uint32_t, uint32_t> values;
	std::vector<uint32_t>                  out(spirv.begin(), spirv.begin() + static_cast<ptrdiff_t>(functions));
	out.reserve(spirv.size() + words.size() * 4u);
	for (const auto& load: loads) {
		if (values.try_emplace(load.value, bound).second) {
			out.insert(out.end(), {(4u << 16u) | uint32_t {spv::OpConstant}, type, bound, load.value});
			++bound;
		}
	}
	size_t at = functions;
	for (const auto& load: loads) {
		out.insert(out.end(), spirv.begin() + static_cast<ptrdiff_t>(at), spirv.begin() + static_cast<ptrdiff_t>(load.at));
		out.insert(out.end(), {(4u << 16u) | uint32_t {spv::OpCopyObject}, type, spirv[load.at + 2u], values.at(load.value)});
		at = load.at + (spirv[load.at] >> 16u);
	}
	out.insert(out.end(), spirv.begin() + static_cast<ptrdiff_t>(at), spirv.end());
	out[3] = bound;
	return out;
}

}
