#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_PRIMEDSHAREDMUTEX_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_PRIMEDSHAREDMUTEX_HPP

#include "prx/libc/include/HostSharedMutex.hpp"

class PrimedSharedMutex : public HostSharedMutex {
public:
    PrimedSharedMutex() {
        lock();
        unlock();
    }
};

#endif
