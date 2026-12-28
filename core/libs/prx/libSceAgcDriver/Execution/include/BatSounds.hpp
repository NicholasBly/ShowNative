#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_BATSOUNDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_BATSOUNDS_HPP

#include <cstddef>
#include <cstdint>
#include <future>
#include <span>
#include <vector>

namespace AgcDriver {

// A stadium comes with one bank of sounds. The bank of amateur games has recordings of metal bats where the others have wooden
// ones, and the title picks the bank when it loads the stadium. To change the sound of the bats at any time, the recordings of
// the amateur bank are put into the bank that is loaded.
struct BankChange {
    std::size_t offset = 0;
    std::vector<std::uint8_t> bytes;
};

// What to write into a bank so that its hits sound like those of the amateur bank. The changes do not overlap. Empty when one of
// them is not a bank as expected, or when the bank has metal sounds already.
std::vector<BankChange> MetalHits(std::span<const std::uint8_t> bank, std::span<const std::uint8_t> amateur);

// Puts the changes in and takes what was there out, so that doing it twice changes nothing.
void ExchangeBankBytes(std::span<std::uint8_t> bank, std::span<BankChange> changes);

// Keeps the hits of the loaded bank as wanted.
class BatSounds {
public:
    // The bank the title has loaded, or nothing between stadiums.
    void Hold(std::span<std::uint8_t> bank, bool metal);

private:
    std::span<std::uint8_t> known;     // the bank the changes are for
    std::vector<BankChange> changes;
    std::future<std::vector<std::uint8_t>> amateur;
    bool looked = false;
    bool given = false;
};

}

#endif
