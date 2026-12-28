#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_CODESUM_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_CODESUM_HPP

#include <array>
#include <cstddef>
#include <cstdint>

namespace AgcDriver {

// Tells a run of a title's code by its length and checksum (FNV-1a), so that this source holds none of that code.
struct CodeSum {
    std::size_t size = 0;
    std::uint64_t sum = 0;

    constexpr CodeSum() = default;
    constexpr CodeSum(std::size_t size, std::uint64_t sum) : size(size), sum(sum) {}
    template <std::size_t Size>
    constexpr CodeSum(const std::array<std::uint8_t, Size>& code) : size(Size), sum(Of(code.data(), Size)) {}

    [[nodiscard]] constexpr bool Matches(const std::uint8_t* code) const { return Of(code, size) == sum; }

    static constexpr std::uint64_t Of(const std::uint8_t* code, std::size_t size) {
        std::uint64_t sum = 0xcbf29ce484222325;
        for (std::size_t index = 0; index < size; ++index) sum = (sum ^ code[index]) * 0x100000001b3;
        return sum;
    }
};

}

#endif
