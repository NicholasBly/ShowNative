#ifndef KYTY_COMMON_PICTURE_WATCH_H_
#define KYTY_COMMON_PICTURE_WATCH_H_

#include <atomic>
#include <cstdint>

namespace Common::PictureWatch {

// Told the address and size of every new picture in BC7 of 1024 by 1024 or 128 by 128
// pixels before it goes to the GPU. The renderer holds its lock meanwhile, so this may only look
// and remember.
using Seen = void (*)(uint64_t address, uint64_t size);
inline std::atomic<Seen> g_seen {nullptr};

} // namespace Common::PictureWatch

#endif
