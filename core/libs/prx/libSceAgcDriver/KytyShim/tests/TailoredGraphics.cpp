#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/pipeline/tailoredGraphics.h"

#include <spirv/unified1/spirv.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <vector>

namespace Libs::Graphics {

struct TailoredGraphicsTestAccess {
	static bool Build(TailoredGraphics& draws, const std::vector<ShaderModule>& modules, std::vector<uint32_t> words) {
		TailoredGraphics::Job job;
		job.variant        = std::make_shared<TailoredVariant>();
		job.variant->words = std::move(words);
		job.modules        = modules;
		draws.Build(job);
		return job.variant->ready.load() != VK_NULL_HANDLE;
	}
};

}

namespace {

using namespace Libs::Graphics;
namespace IR = ShaderRecompiler::IR;
using Words  = std::vector<uint32_t>;

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (!condition) {
		std::fprintf(stderr, "FAILED: %s\n", what);
		++g_failures;
	}
}

// Stands in for the driver: hands out numbers as handles and remembers what is alive.
struct Driver {
	uint64_t           next = 0x1000;
	bool               refuse = false; // pipelines
	std::set<uint64_t> pipelines, layouts, sets, modules;

	template <class Handle>
	VkResult Make(std::set<uint64_t>& alive, Handle* out) {
		alive.insert(++next);
		*out = reinterpret_cast<Handle>(next);
		return VK_SUCCESS;
	}
	template <class Handle>
	void Free(std::set<uint64_t>& alive, Handle handle) {
		if (handle == VK_NULL_HANDLE) return;
		Check(alive.erase(reinterpret_cast<uint64_t>(handle)) == 1u, "only living objects are freed");
	}
} g_driver;

void Install() {
	auto& to = VULKAN_HPP_DEFAULT_DISPATCHER;
	to.vkCreateShaderModule = [](VkDevice, const VkShaderModuleCreateInfo*, const VkAllocationCallbacks*, VkShaderModule* out) {
		return g_driver.Make(g_driver.modules, out);
	};
	to.vkDestroyShaderModule = [](VkDevice, VkShaderModule handle, const VkAllocationCallbacks*) { g_driver.Free(g_driver.modules, handle); };
	to.vkCreateDescriptorSetLayout = [](VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*,
	                                    VkDescriptorSetLayout* out) { return g_driver.Make(g_driver.sets, out); };
	to.vkDestroyDescriptorSetLayout = [](VkDevice, VkDescriptorSetLayout handle, const VkAllocationCallbacks*) { g_driver.Free(g_driver.sets, handle); };
	to.vkCreatePipelineLayout = [](VkDevice, const VkPipelineLayoutCreateInfo*, const VkAllocationCallbacks*, VkPipelineLayout* out) {
		return g_driver.Make(g_driver.layouts, out);
	};
	to.vkDestroyPipelineLayout = [](VkDevice, VkPipelineLayout handle, const VkAllocationCallbacks*) { g_driver.Free(g_driver.layouts, handle); };
	to.vkCreateGraphicsPipelines = [](VkDevice, VkPipelineCache, uint32_t, const VkGraphicsPipelineCreateInfo*, const VkAllocationCallbacks*,
	                                  VkPipeline* out) {
		*out = VK_NULL_HANDLE;
		return g_driver.refuse ? VK_ERROR_OUT_OF_DEVICE_MEMORY : g_driver.Make(g_driver.pipelines, out);
	};
	to.vkGetPhysicalDeviceProperties = [](VkPhysicalDevice, VkPhysicalDeviceProperties* out) {
		std::memset(&out->limits, 0x7f, sizeof(out->limits));
	};
	to.vkGetPhysicalDeviceFeatures2 = [](VkPhysicalDevice, VkPhysicalDeviceFeatures2*) {};
	to.vkGetPhysicalDeviceProperties2 = [](VkPhysicalDevice, VkPhysicalDeviceProperties2* out) {
		std::memset(&out->properties.limits, 0x7f, sizeof(out->properties.limits));
		for (auto* next = static_cast<VkBaseOutStructure*>(out->pNext); next != nullptr; next = next->pNext) {
			if (next->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES) continue;
			constexpr size_t head = offsetof(VkPhysicalDeviceVulkan12Properties, driverID);
			std::memset(reinterpret_cast<char*>(next) + head, 0x7f, sizeof(VkPhysicalDeviceVulkan12Properties) - head);
		}
	};
	to.vkDestroyPipeline = [](VkDevice, VkPipeline handle, const VkAllocationCallbacks*) { g_driver.Free(g_driver.pipelines, handle); };
}

void Op(Words& code, uint32_t opcode, const Words& operands) {
	code.push_back(static_cast<uint32_t>(operands.size() + 1u) << 16u | opcode);
	code.insert(code.end(), operands.begin(), operands.end());
}

// A shader that reads word 2 of its shader data, which is what the tailored one has as a constant.
ShaderModule Stage(ShaderType type) {
	Words code {spv::MagicNumber, 0x10300u, 0u, 100u, 0u};
	Op(code, spv::OpDecorate, {3u, spv::DecorationDescriptorSet, 0u});
	Op(code, spv::OpDecorate, {3u, spv::DecorationBinding, IR::NativeBinding(type, IR::DescriptorBindingKind::ShaderData)});
	Op(code, spv::OpTypeInt, {1u, 32u, 0u});
	for (uint32_t value = 0; value < 4u; ++value) Op(code, spv::OpConstant, {1u, 10u + value, value});
	Op(code, spv::OpVariable, {20u, 3u, spv::StorageClassStorageBuffer});
	Op(code, spv::OpFunction, {30u, 31u, 0u, 32u});
	Op(code, spv::OpAccessChain, {20u, 40u, 3u, 10u, 12u});
	Op(code, spv::OpLoad, {1u, 41u, 40u});
	Op(code, spv::OpFunctionEnd, {});
	ShaderModule module;
	module.id                                  = 1u + static_cast<uint64_t>(type);
	module.info.stage                          = type;
	module.info.bindings.push_data_start_dword = IR::PushData::NoStart;
	module.info.bindings.stride_count          = 1u;
	module.tailor_code                         = std::make_shared<const Words>(std::move(code));
	return module;
}

}

extern "C" int RunKytyTailoredGraphicsTest() {
	Install();
	GraphicContext graphics;
	graphics.device                   = vk::Device(reinterpret_cast<VkDevice>(uintptr_t {1}));
	graphics.pipeline_library_enabled = true;
	auto vertex = Stage(ShaderType::Vertex);
	auto pixel  = Stage(ShaderType::Pixel);
	// The word both shaders read is the first of their layout words.
	const auto first = vertex.info.bindings.StrideDword();
	Check(first == pixel.info.bindings.StrideDword(), "both stages place their words alike");
	if (first != 2u) {
		for (auto* module: {&vertex, &pixel}) {
			auto code = *module->tailor_code;
			for (size_t at = 5; at < code.size(); at += code[at] >> 16u) {
				if ((code[at] & 0xffffu) == spv::OpConstant && code[at + 2u] == 12u) code[at + 3u] = first;
			}
			module->tailor_code = std::make_shared<const Words>(std::move(code));
		}
	}
	{
		TailoredGraphics draws(graphics);
		Check(TailoredGraphicsTestAccess::Build(draws, {vertex, pixel}, {64u, 32u}), "a pipeline is built");
		Check(g_driver.pipelines.size() == 1u && g_driver.modules.empty(), "the shader modules are not kept");
		// NVIDIA's driver reads the set layouts of the bound pipeline at every draw.
		Check(g_driver.layouts.size() == 1u && g_driver.sets.size() == 2u, "the layouts live as long as the pipeline");
		Check(TailoredGraphicsTestAccess::Build(draws, {vertex, pixel}, {48u, 32u}), "a second one is built");
		Check(g_driver.pipelines.size() == 2u && g_driver.layouts.size() == 2u && g_driver.sets.size() == 4u, "each has its own layouts");
		g_driver.refuse = true;
		Check(!TailoredGraphicsTestAccess::Build(draws, {vertex, pixel}, {16u, 32u}), "a refused pipeline is not used");
		Check(g_driver.pipelines.size() == 2u && g_driver.layouts.size() == 2u && g_driver.sets.size() == 4u, "a refused one leaves nothing");
		g_driver.refuse = false;
	}
	Check(g_driver.pipelines.empty() && g_driver.layouts.empty() && g_driver.sets.empty() && g_driver.modules.empty(), "nothing is left at the end");
	if (g_failures == 0) std::puts("kyty_shim_tailored_graphics: ok");
	return g_failures == 0 ? 0 : 1;
}
