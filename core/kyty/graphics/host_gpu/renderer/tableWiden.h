#ifndef EMULATOR_INCLUDE_EMULATOR_GRAPHICS_HOST_GPU_RENDERER_TABLEWIDEN_H_
#define EMULATOR_INCLUDE_EMULATOR_GRAPHICS_HOST_GPU_RENDERER_TABLEWIDEN_H_

// Which buffers and images the program of a quick draw serves besides the ones it was made for.

#include "graphics/guest_gpu/gpu_defs.h"
#include "graphics/shader/recompiler/ir/ResourceSnapshot.h"
#include "graphics/shader/recompiler/ir/ShaderIR.h"
#include "graphics/shader/recompiler/ir/passes/ResourceMaterialization.h"
#include "graphics/shader/shaderBindings.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace Libs::Graphics {

inline bool TableBufferSpecialized(const ShaderRecompiler::IR::BufferResource&                 resource,
                            const ShaderRecompiler::IR::ResourceSpecialization::Buffer& specialized,
                            const std::array<uint32_t, 4>& words4, bool runtime_format, bool vector_access) {
	runtime_format = runtime_format && specialized.descriptor_format == Prospero::BufferFormat::kInvalid;
	ShaderBufferResource descriptor;
	std::copy_n(words4.begin(), 4, descriptor.fields);
	if (descriptor.Type() != 0) descriptor = {};
	auto       packed_stride = descriptor.PackedStride();
	const auto stride        = packed_stride & 0x3fffu;
	const bool swizzle       = stride != 0u && ((packed_stride >> 14u) & 1u) != 0u;
	if (stride == 0u) {
		packed_stride &= ~((1u << 14u) | (3u << 16u));
	} else if (!swizzle) {
		packed_stride &= ~(3u << 16u);
	}
	if (stride != 0u && descriptor.OutOfBounds() == 0u)
		packed_stride |= ShaderRecompiler::IR::StructuredBufferBounds;
	if (descriptor.OutOfBounds() == 3u)
		packed_stride |= ShaderRecompiler::IR::ExactBufferBounds;
	if (descriptor.ChecksIndex() &&
	    descriptor.GetSize() <= ShaderRecompiler::IR::BufferResource::MaxIndexCheckedSize)
		packed_stride |= ShaderRecompiler::IR::BufferResource::IndexCheckBit;
	if (!vector_access) packed_stride = 0u;
	const bool any_stride = !swizzle && (specialized.packed_stride & (1u << 14u)) == 0u &&
	                        resource.indirect_root == ShaderRecompiler::IR::BufferResource::NoIndirectBuffer &&
	                        resource.indirect_resources.empty();
	// Every read of an empty buffer gives zero, whichever way the program checks its bounds.
	if (any_stride && !resource.formatted && descriptor.NumRecords() == 0u && ShaderRecompiler::IR::SharesEmptyBuffers()) return true;
	const auto stride_bits =
	    any_stride ? ~(ShaderRecompiler::IR::BufferStrideMask | ShaderRecompiler::IR::StructuredBufferBounds |
	                   ShaderRecompiler::IR::BufferResource::IndexCheckBit)
	               : ~0u;
	return (packed_stride & stride_bits) == (specialized.packed_stride & stride_bits) &&
	       (runtime_format ||
	        ((resource.formatted ? descriptor.Format() : Prospero::BufferFormat::kInvalid) == specialized.descriptor_format &&
	         (resource.formatted ? descriptor.DstSelXYZW() : DstSel(4, 5, 6, 7)) == specialized.descriptor_swizzle)) &&
	       (vector_access && descriptor.OutOfBounds() == 0u && stride == 0u) == specialized.zero_stride_oob &&
	       // A program for a filled buffer reads zeros from an empty one, as everywhere else (ShareEmptyBuffer).
	       ((resource.scalar && descriptor.GetSize() == 0u) == specialized.scalar_empty ||
	        (!specialized.scalar_empty && ShaderRecompiler::IR::SharesEmptyBuffers()));
}

// A program made for one image serves others of the same kind: a gather that names its level gets a slot for every level
// there can be (the program holds the level to those the image has), and an image without layers stands for one of a
// single layer where the program reads one with layers.
inline bool TableWidenImage(const ShaderRecompiler::IR::ImageResource& image, ShaderRecompiler::IR::ResourceSpecialization::Image& form) {
	using namespace ShaderRecompiler;
	if (form.heap || image.written || image.atomic || image.resource_class != IR::ImageResourceClass::Sampled ||
	    image.indirect_root != IR::ImageResource::NoIndirectImage || image.table_capacity != 0u) return false;
	bool changed = false;
	if (image.mip_mode == IR::ImageMipMode::Dynamic && form.mip_count != 0u && form.mip_count < IR::ImageBankMipViews) {
		form.mip_count = IR::ImageBankMipViews;
		changed        = true;
	}
	if (image.dimension == Decoder::ImageDimension::Dim2DArray && !image.r128 && form.dimension == Decoder::ImageDimension::Dim2D &&
	    !form.cube) {
		form.dimension = Decoder::ImageDimension::Dim2DArray;
		changed        = true;
	}
	return changed;
}

// Makes a descriptor of an image without layers one of a single layer. False where that would change what it says.
inline bool TableLayerImage(const ShaderRecompiler::IR::ImageResource& image, ShaderRecompiler::IR::DescriptorValue& value) {
	constexpr uint32_t Color2D = static_cast<uint32_t>(Prospero::ImageType::kColor2D);
	constexpr uint32_t Array2D = static_cast<uint32_t>(Prospero::ImageType::kColor2DArray);
	if (image.dimension != ShaderRecompiler::Decoder::ImageDimension::Dim2DArray || image.r128 || value.dword_count != 8u ||
	    image.written || (value.dwords[3] >> 28u) != Color2D || (value.dwords[4] & 0x1fff1fffu) != 0u ||
	    (value.dwords[0] == 0u && (value.dwords[1] & 0xffu) == 0u)) return false;
	value.dwords[3] = (value.dwords[3] & 0x0fffffffu) | (Array2D << 28u);
	return true;
}

} // namespace Libs::Graphics

#endif
