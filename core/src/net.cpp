/**
 * @file net.cpp
 * @brief Implementación de la capa de sockets para Windows y POSIX.
 */
#include "vtvcore/net.h"
#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <cstring>

#ifdef _WIN32
#  include <iphlpapi.h>
#  include <windows.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <ifaddrs.h>
#  include <net/if.h>
#  include <unistd.h>
#endif

namespace vtv::net {

bool init()
{
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    return true;
#endif
}

void cleanup()
{
#ifdef _WIN32
    WSACleanup();
#endif
}

void closeSocket(socket_t s)
{
    if (s == kInvalidSocket) return;
#ifdef _WIN32
    ::closesocket(s);
#else
    ::close(s);
#endif
}

bool setNonBlocking(socket_t s)
{
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
#else
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

bool setReuseAddress(socket_t s)
{
    int on = 1;
    return setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on) == 0;
}

int lastError()
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool wouldBlock(int err)
{
#ifdef _WIN32
    return err == WSAEWOULDBLOCK;
#else
    return err == EAGAIN || err == EWOULDBLOCK || err == EINTR;
#endif
}

bool connectInProgress(int err)
{
#ifdef _WIN32
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
#else
    return err == EINPROGRESS || err == EINTR;
#endif
}

std::string errorString(int err)
{
#ifdef _WIN32
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, static_cast<DWORD>(err), 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::string r = buf ? util::wideToUtf8(buf) : std::string();
    if (buf) LocalFree(buf);
    return std::string(util::trim(r)) + " (" + std::to_string(err) + ")";
#else
    return std::string(std::strerror(err)) + " (" + std::to_string(err) + ")";
#endif
}

int poll(pollfd* fds, size_t count, int timeoutMs)
{
#ifdef _WIN32
    return WSAPoll(fds, static_cast<ULONG>(count), timeoutMs);
#else
    return ::poll(fds, static_cast<nfds_t>(count), timeoutMs);
#endif
}

int sendFlags()
{
#if defined(MSG_NOSIGNAL)
    return MSG_NOSIGNAL;
#else
    return 0;
#endif
}

std::string ipToString(uint32_t addr)
{
    in_addr a{};
    a.s_addr = addr;
    char buf[INET_ADDRSTRLEN] = {};
    if (!inet_ntop(AF_INET, &a, buf, sizeof buf)) return {};
    return buf;
}

bool parseIp(const std::string& text, uint32_t& addr)
{
    in_addr a{};
    if (inet_pton(AF_INET, text.c_str(), &a) != 1) return false;
    addr = a.s_addr;
    return true;
}

std::vector<Interface> listInterfaces(bool includeLoopback)
{
    std::vector<Interface> out;
#ifdef _WIN32
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && rc == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_INET,
                                  GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (rc != NO_ERROR) return out;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        const bool lo = a->IfType == IF_TYPE_SOFTWARE_LOOPBACK;
        if (lo && !includeLoopback) continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr);
            if (!sa || sa->sin_family != AF_INET) continue;
            Interface it;
            it.name = util::wideToUtf8(a->FriendlyName);
            it.addr = sa->sin_addr.s_addr;
            it.address = ipToString(it.addr);
            const unsigned prefix = u->OnLinkPrefixLength;
            it.mask = prefix == 0 ? 0u : htonl(prefix >= 32 ? 0xFFFFFFFFu : (0xFFFFFFFFu << (32 - prefix)));
            it.loopback = lo;
            out.push_back(std::move(it));
        }
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        if (!(i->ifa_flags & IFF_UP)) continue;
        const bool lo = (i->ifa_flags & IFF_LOOPBACK) != 0;
        if (lo && !includeLoopback) continue;
        Interface it;
        it.name = i->ifa_name ? i->ifa_name : "";
        it.addr = reinterpret_cast<const sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr;
        it.address = ipToString(it.addr);
        if (i->ifa_netmask) it.mask = reinterpret_cast<const sockaddr_in*>(i->ifa_netmask)->sin_addr.s_addr;
        it.loopback = lo;
        out.push_back(std::move(it));
    }
    freeifaddrs(list);
#endif
    return out;
}

std::string localAddressFor(const sockaddr_in& peer)
{
    // Truco habitual: un socket UDP "conectado" no envía nada, pero el sistema
    // elige la interfaz de salida y getsockname() devuelve su dirección.
    socket_t s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kInvalidSocket) return {};
    std::string result;
    sockaddr_in to = peer;
    if (to.sin_port == 0) to.sin_port = htons(9);
    if (::connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0) {
        sockaddr_in local{};
        socklen_t len = sizeof local;
        if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) result = ipToString(local.sin_addr.s_addr);
    }
    closeSocket(s);
    return result;
}

std::string hostName()
{
    char buf[256] = {};
    if (gethostname(buf, sizeof buf - 1) != 0) return {};
    return buf;
}

socket_t createTcpListener(uint16_t& port, int tries)
{
    for (int i = 0; i < (tries < 1 ? 1 : tries); ++i) {
        const uint16_t candidate = static_cast<uint16_t>(port + i);
        socket_t s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == kInvalidSocket) return kInvalidSocket;
#ifndef _WIN32
        // En Windows SO_REUSEADDR permitiría robar un puerto en uso: no se activa.
        setReuseAddress(s);
#endif
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(candidate);
        if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) == 0 && ::listen(s, 64) == 0 &&
            setNonBlocking(s)) {
            port = candidate;
            return s;
        }
        log::warn("net", "Puerto " + std::to_string(candidate) + " no disponible: " + errorString(lastError()));
        closeSocket(s);
    }
    return kInvalidSocket;
}

} // namespace vtv::net
