#ifndef KYTY_BAKE_SHADER_WORDS_H_
#define KYTY_BAKE_SHADER_WORDS_H_

#include "graphics/shader/recompiler/ir/ShaderIR.h"

#include <cstdint>
#include <span>
#include <vector>

namespace Libs::Graphics {

// A module's code with every load of the shader data words [first, first + words.size()) replaced by its value.
// Empty when the code loads none of them.
[[nodiscard]] std::vector<uint32_t> BakeShaderWords(std::span<const uint32_t>                       spirv,
                                                    const ShaderRecompiler::IR::CompiledShaderInfo& info,
                                                    uint32_t first, std::span<const uint32_t> words);

}

#endif
