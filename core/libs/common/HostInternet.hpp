#ifndef CORE_LIBS_COMMON_HOSTINTERNET_HPP
#define CORE_LIBS_COMMON_HOSTINTERNET_HPP

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string_view>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

// With ANYPS5_BLOCK_INTERNET=1 nothing of the title leaves this computer: it finds no names and reaches only the
// computer itself. Every native connect, sendto and getaddrinfo made for the title goes through here.
namespace HostInternet {

#ifdef _WIN32
using Socket = SOCKET;
using Length = int;
#else
using Socket = int;
using Length = socklen_t;
#endif

inline bool Blocked() {
    static const bool blocked = [] {
        const char* const value = std::getenv("ANYPS5_BLOCK_INTERNET");
        return value != nullptr && std::string_view(value) == "1";
    }();
    return blocked;
}

// Whether the address is this computer's own, or none at all.
inline bool Local(const sockaddr* address) {
    if (address == nullptr) return true;
    if (address->sa_family == AF_INET) {
        const auto host = ntohl(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr);
        return host == 0 || host >> 24 == 127;
    }
    if (address->sa_family != AF_INET6) return true;
    unsigned char bytes[16];
    std::memcpy(bytes, &reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr, sizeof(bytes));
    constexpr unsigned char mapped[12]{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    if (std::memcmp(bytes, mapped, sizeof(mapped)) == 0) return bytes[12] == 127 || (bytes[12] | bytes[13] | bytes[14] | bytes[15]) == 0;
    for (int index = 0; index < 15; ++index) if (bytes[index] != 0) return false;
    return bytes[15] <= 1;
}

inline bool LocalName(const char* name) {
    if (name == nullptr || *name == '\0') return true;
    const std::string_view text(name);
    return text == "localhost" || text == "::1" || (text.starts_with("127.") && text.find_first_not_of("0123456789.") == std::string_view::npos);
}

inline bool Refuses(const sockaddr* address) {
    if (!Blocked() || Local(address)) return false;
#ifdef _WIN32
    WSASetLastError(WSAENETUNREACH);
#else
    errno = ENETUNREACH;
#endif
    return true;
}

inline int Connect(Socket socket, const sockaddr* address, Length length) {
    return Refuses(address) ? -1 : ::connect(socket, address, length);
}

template <typename Size>
inline auto SendTo(Socket socket, const char* data, Size size, int flags, const sockaddr* address, Length length) -> decltype(::sendto(socket, data, size, flags, address, length)) {
    return Refuses(address) ? -1 : ::sendto(socket, data, size, flags, address, length);
}

inline int Resolve(const char* name, const char* service, const addrinfo* hints, addrinfo** result) {
    const bool numeric = hints != nullptr && (hints->ai_flags & AI_NUMERICHOST) != 0;
    if (Blocked() && !numeric && !LocalName(name)) {
        if (result != nullptr) *result = nullptr;
        return EAI_NONAME;
    }
    return ::getaddrinfo(name, service, hints, result);
}

}

#endif
