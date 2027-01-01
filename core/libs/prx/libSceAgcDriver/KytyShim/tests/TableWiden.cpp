// The quick path of draws: which buffers and images a program serves besides those it was made for, where the push data of
// two programs goes when they need more than 128 bytes, and that a gather which names its level is taken.
#include "graphics/host_gpu/renderer/tableWiden.h"
#include "graphics/shader/recompiler/ShaderRecompiler.h"
#include "graphics/shader/recompiler/ir/passes/TableMode.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using namespace Libs::Graphics;
namespace Recompiler = Libs::Graphics::ShaderRecompiler;
namespace IR         = Libs::Graphics::ShaderRecompiler::IR;

constexpr const char* Name = "kyty_shim_table_widen";

void Require(bool condition, const std::string& message) {
	if (condition) return;
	std::fprintf(stderr, "%s: FAILED: %s\n", Name, message.c_str());
	std::abort();
}

IR::ImageResource Sampled(Recompiler::Decoder::ImageDimension dimension, IR::ImageMipMode mips) {
	IR::ImageResource image;
	image.resource_class = IR::ImageResourceClass::Sampled;
	image.dimension      = dimension;
	image.mip_mode       = mips;
	return image;
}

void Images() {
	using Dimension = Recompiler::Decoder::ImageDimension;
	const auto gather = Sampled(Dimension::Dim2D, IR::ImageMipMode::Dynamic);
	for (const uint32_t levels: {1u, 4u, 11u}) {
		IR::ResourceSpecialization::Image form;
		form.dimension = Dimension::Dim2D;
		form.mip_count = levels;
		Require(TableWidenImage(gather, form) && form.mip_count == IR::ImageBankMipViews, "a gather has a slot for every level");
		Require(!TableWidenImage(gather, form), "nothing changes the second time");
	}
	IR::ResourceSpecialization::Image plain;
	plain.dimension = Dimension::Dim2D;
	Require(!TableWidenImage(Sampled(Dimension::Dim2D, IR::ImageMipMode::None), plain) && plain.mip_count == 1u,
	        "an image whose level the sampler picks stays as it is");
	auto written = gather;
	written.written = true;
	plain.mip_count = 4;
	Require(!TableWidenImage(written, plain) && plain.mip_count == 4u, "a written image stays as it is");
	auto table = gather;
	table.table_capacity = 8;
	Require(!TableWidenImage(table, plain) && plain.mip_count == 4u, "a table of images stays as it is");

	const auto layers = Sampled(Dimension::Dim2DArray, IR::ImageMipMode::None);
	IR::ResourceSpecialization::Image flat;
	flat.dimension = Dimension::Dim2D;
	Require(TableWidenImage(layers, flat) && flat.dimension == Dimension::Dim2DArray, "an image without layers becomes one of a layer");
	flat.dimension = Dimension::Dim2D;
	flat.cube      = true;
	Require(!TableWidenImage(layers, flat), "a cube stays a cube");

	IR::DescriptorValue value;
	value.dword_count = 8;
	value.dwords      = {0x15000000u, 0x08200000u, 0u, 0x90100facu, 0u, 0u, 0u, 0u};
	const auto before = value;
	Require(TableLayerImage(layers, value) && value.dwords[3] == 0xd0100facu, "the descriptor says it has layers");
	value.dwords[3] = before.dwords[3];
	Require(value.dwords == before.dwords, "nothing else of the descriptor changes");
	Require(!TableLayerImage(gather, value), "a program without layers keeps the descriptor");
	value.dwords[4] = 3u;
	Require(!TableLayerImage(layers, value), "a descriptor that says more about depth stays");
	IR::DescriptorValue none;
	none.dword_count = 8;
	none.dwords[3]   = 0x90000000u;
	Require(!TableLayerImage(layers, none), "no image stays no image");
}

void EmptyBuffers() {
	if (!IR::SharesEmptyBuffers()) return;
	IR::BufferResource resource;
	const auto serves = [&](const IR::ResourceSpecialization::Buffer& program, uint32_t records, uint32_t bounds, uint32_t stride) {
		const std::array<uint32_t, 4> words {0x1000u, stride << 16u, records, 0x00000facu | (bounds << 28u)};
		return TableBufferSpecialized(resource, program, words, false, true);
	};
	IR::ResourceSpecialization::Buffer filled;
	filled.packed_stride = 16u | IR::StructuredBufferBounds;
	Require(serves(filled, 64, 0, 16), "a filled buffer has its own program");
	Require(serves(filled, 0, 0, 16) && serves(filled, 0, 3, 16) && serves(filled, 0, 0, 0), "an empty buffer goes with any program");
	IR::ResourceSpecialization::Buffer exact;
	exact.packed_stride = 16u | IR::ExactBufferBounds;
	Require(!serves(exact, 64, 0, 16) && serves(exact, 64, 3, 16), "a filled buffer needs the program with its bounds");
	resource.formatted = true;
	Require(!serves(exact, 0, 0, 16), "a formatted buffer is not taken for another");
}

void PushData() {
	using Push = IR::PushData;
	Require(Push::StartFor(Push::WideCursor, 20) == 0u, "the first wide program starts at the front");
	Require(Push::StartFor(Push::WideCursor + 40u, 24) == 40u, "the second goes where the cursor says");
	Require(Push::StartFor(Push::WideCursor + 40u, 25) == Push::NoStart, "no program reaches beyond the end");
	Require(Push::StartFor(Push::WideCursor + 8u, 0) == Push::NoStart, "a program without data has no start");
	Require(Push::StartFor(4, 8) == 4u && Push::StartFor(30, 8) == Push::NoStart, "the usual cursors are as before");
	Require(IR::WidePushConstantSize == 256u && IR::NativePushConstantSize == 128u, "sizes in bytes");
}

void Gather() {
	const std::vector<uint32_t> words {
	    0x7e0402ffu, 0x3fa00000u, // v2 = 1.25
	    0x7e0602f0u,              // v3 = 0.5
	    0x7e0802f2u,              // v4 = 1.0, the level
	    0xf1100108u, 0x00610402u, // image_gather4_l v4..v7, (v2, v3, v4), s4..s11, s12..s15
	    0xbf8c3f70u,
	    0xf800180fu, 0x07060504u, // export to target 0
	    0xbf810000u,
	};
	ShaderPixelInputInfo input {};
	input.wave_size = 64;
	const std::array<uint32_t, 16> user_data {};
	Recompiler::CompileOptions     options;
	options.stage              = ShaderType::Pixel;
	options.wave_size          = 64;
	options.host_subgroup_size = 64;
	options.user_data_base     = 0;
	options.shader_hash        = 0x1122334455667788ull;
	options.user_data          = user_data;
	options.input_info.pixel   = &input;
	options.table_mode         = true;
	auto translated = Recompiler::TranslateProgram(words, options);
	auto& images     = translated.program.info.images;
	Require(images.size() == 1 && images[0].mip_mode == IR::ImageMipMode::Dynamic, "the gather names its level");
	images[0].mip_count = IR::ImageBankMipViews;
	std::string reason;
	Require(IR::EnterTableMode(translated.program, reason), "a gather with a level is taken, got: " + reason);
	Require(translated.program.table_plan.images.size() == 1, "its image is in the plan");
}

} // namespace

int main() {
	Images();
	EmptyBuffers();
	PushData();
	Gather();
	std::printf("%s: ok\n", Name);
	return 0;
}
