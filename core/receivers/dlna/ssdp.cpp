/**
 * @file ssdp.cpp
 * @brief Implementación de SSDP.
 */
#include "dlna/ssdp.h"

#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <cstring>

namespace vtv::dlna {

namespace {
constexpr const char* kMulticastIp = "239.255.255.250";
constexpr uint16_t kSsdpPort = 1900;

sockaddr_in multicastAddr()
{
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kSsdpPort);
    inet_pton(AF_INET, kMulticastIp, &a.sin_addr);
    return a;
}
} // namespace

SsdpServer::SsdpServer(EventLoop& loop, Config config) : loop_(loop), cfg_(std::move(config)) {}

SsdpServer::~SsdpServer() { stop(); }

std::vector<std::pair<std::string, std::string>> SsdpServer::targets() const
{
    const std::string udn = "uuid:" + cfg_.uuid;
    std::vector<std::pair<std::string, std::string>> t;
    t.emplace_back("upnp:rootdevice", udn + "::upnp:rootdevice");
    t.emplace_back(udn, udn);
    t.emplace_back(cfg_.deviceType, udn + "::" + cfg_.deviceType);
    for (const auto& s : cfg_.serviceTypes) t.emplace_back(s, udn + "::" + s);
    return t;
}

std::vector<net::Interface> SsdpServer::interfaces() const
{
    std::vector<net::Interface> out;
    for (auto& i : net::listInterfaces(false))
        if (cfg_.bindAddress.empty() || i.address == cfg_.bindAddress) out.push_back(i);
    return out;
}

std::string SsdpServer::location(const std::string& ip) const
{
    return "http://" + ip + ":" + std::to_string(cfg_.httpPort) + cfg_.locationPath;
}

bool SsdpServer::start()
{
    // --- Socket receptor en el puerto 1900 ---
    rx_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (rx_ == kInvalidSocket) {
        log::error("ssdp", "socket(): " + net::errorString(net::lastError()));
        return false;
    }
    // Windows (servicio "Detección SSDP") y otros programas usan también el 1900:
    // SO_REUSEADDR permite compartirlo y que todos reciban el multicast.
    net::setReuseAddress(rx_);
    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    any.sin_port = htons(kSsdpPort);
    if (::bind(rx_, reinterpret_cast<sockaddr*>(&any), sizeof any) != 0) {
        log::error("ssdp", "No se pudo usar el puerto UDP 1900: " + net::errorString(net::lastError()));
        net::closeSocket(rx_);
        rx_ = kInvalidSocket;
        return false;
    }
    net::setNonBlocking(rx_);

    // --- Socket emisor (puerto efímero) ---
    tx_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (tx_ == kInvalidSocket) {
        net::closeSocket(rx_);
        rx_ = kInvalidSocket;
        return false;
    }
    int ttl = 2;
    setsockopt(tx_, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&ttl), sizeof ttl);
    int loopOn = 1; // permite que un controlador en este mismo equipo nos vea
    setsockopt(tx_, IPPROTO_IP, IP_MULTICAST_LOOP, reinterpret_cast<const char*>(&loopOn), sizeof loopOn);
    net::setNonBlocking(tx_);

    refreshInterfaces();
    if (joined_.empty()) log::warn("ssdp", "No hay interfaces de red activas; se reintentará.");

    loop_.watch(rx_, POLLIN, [this](short) { onReadable(); });
    // Respuestas de M-SEARCH unicast llegan también al socket emisor.
    loop_.watch(tx_, POLLIN, [this](short) {
        char buf[512];
        while (::recv(tx_, buf, sizeof buf, 0) > 0) {
        }
    });

    // Anuncio inicial (tres veces, como recomienda la especificación, por si se pierde algún UDP).
    announce(true);
    pending_.push_back(loop_.setTimeout(1000, [this] { announce(true); }));
    pending_.push_back(loop_.setTimeout(3000, [this] { announce(true); }));
    aliveTimer_ = loop_.setInterval(static_cast<uint32_t>(cfg_.maxAge / 3) * 1000, [this] { announce(true); });
    ifaceTimer_ = loop_.setInterval(30000, [this] { refreshInterfaces(); });
    log::info("ssdp", "Anunciando uuid:" + cfg_.uuid);
    return true;
}

void SsdpServer::stop()
{
    if (rx_ == kInvalidSocket && tx_ == kInvalidSocket) return;
    for (auto id : pending_) loop_.cancel(id);
    pending_.clear();
    if (aliveTimer_) loop_.cancel(aliveTimer_);
    if (ifaceTimer_) loop_.cancel(ifaceTimer_);
    aliveTimer_ = ifaceTimer_ = 0;
    if (tx_ != kInvalidSocket) announce(false);
    if (rx_ != kInvalidSocket) {
        loop_.unwatch(rx_);
        net::closeSocket(rx_);
        rx_ = kInvalidSocket;
    }
    if (tx_ != kInvalidSocket) {
        loop_.unwatch(tx_);
        net::closeSocket(tx_);
        tx_ = kInvalidSocket;
    }
    joined_.clear();
}

void SsdpServer::refreshInterfaces()
{
    if (rx_ == kInvalidSocket) return;
    bool added = false;
    for (const auto& itf : interfaces()) {
        if (joined_.count(itf.addr)) continue;
        ip_mreq mreq{};
        inet_pton(AF_INET, kMulticastIp, &mreq.imr_multiaddr);
        mreq.imr_interface.s_addr = itf.addr;
        if (setsockopt(rx_, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&mreq), sizeof mreq) == 0) {
            log::info("ssdp", "Escuchando en " + itf.address + " (" + itf.name + ")");
            joined_.insert(itf.addr);
            added = true;
        } else {
            log::warn("ssdp", "No se pudo unir al grupo en " + itf.address + ": " + net::errorString(net::lastError()));
            joined_.insert(itf.addr); // no reintentar cada 30 s
        }
    }
    if (added && aliveTimer_) announce(true);
}

void SsdpServer::announce(bool alive)
{
    const sockaddr_in to = multicastAddr();
    const auto list = targets();
    for (const auto& itf : interfaces()) {
        in_addr ifAddr{};
        ifAddr.s_addr = itf.addr;
        setsockopt(tx_, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&ifAddr), sizeof ifAddr);
        for (const auto& t : list) {
            std::string msg = "NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n";
            if (alive) {
                msg += "CACHE-CONTROL: max-age=" + std::to_string(cfg_.maxAge) + "\r\n";
                msg += "LOCATION: " + location(itf.address) + "\r\n";
                msg += "SERVER: " + cfg_.server + "\r\n";
            }
            msg += "NT: " + t.first + "\r\n";
            msg += alive ? "NTS: ssdp:alive\r\n" : "NTS: ssdp:byebye\r\n";
            msg += "USN: " + t.second + "\r\n\r\n";
            ::sendto(tx_, msg.data(), static_cast<int>(msg.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
        }
    }
}

void SsdpServer::onReadable()
{
    char buf[2048];
    for (;;) {
        sockaddr_in from{};
        socklen_t len = sizeof from;
        const auto n = ::recvfrom(rx_, buf, sizeof buf - 1, 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n <= 0) return;
        std::string_view msg(buf, static_cast<size_t>(n));
        if (!util::istartsWith(msg, "M-SEARCH")) continue; // NOTIFY de otros dispositivos: no interesa

        std::string st, man;
        long long mx = 1;
        for (std::string_view line : util::split(msg, '\n')) {
            line = util::trim(line);
            const size_t c = line.find(':');
            if (c == std::string_view::npos) continue;
            const std::string_view k = util::trim(line.substr(0, c));
            const std::string_view v = util::trim(line.substr(c + 1));
            if (util::iequals(k, "ST")) st = std::string(v);
            else if (util::iequals(k, "MAN")) man = std::string(v);
            else if (util::iequals(k, "MX")) util::parseInt(v, mx);
        }
        if (man.find("ssdp:discover") == std::string::npos || st.empty()) continue;
        handleSearch(st, static_cast<int>(mx), from);
    }
}

void SsdpServer::handleSearch(const std::string& st, int mx, const sockaddr_in& from)
{
    std::vector<std::pair<std::string, std::string>> matches;
    for (const auto& t : targets()) {
        if (st == "ssdp:all" || util::iequals(st, t.first)) matches.push_back(t);
    }
    if (matches.empty()) return;
    if (log::enabled(log::Level::Debug))
        log::debug("ssdp", "M-SEARCH " + st + " de " + net::ipToString(from.sin_addr.s_addr));

    // Respuesta tras un retardo aleatorio dentro de MX (máx. 1,5 s para responder rápido).
    const uint32_t maxDelay = static_cast<uint32_t>(mx <= 0 ? 100 : (mx > 1 ? 1500 : 900));
    const uint32_t delay = util::randomInt(20, maxDelay);
    const auto id = loop_.setTimeout(delay, [this, matches, from] {
        for (const auto& m : matches) sendResponse(m.first, m.second, from);
    });
    pending_.push_back(id);
    if (pending_.size() > 64) pending_.erase(pending_.begin(), pending_.begin() + 32);
}

void SsdpServer::sendResponse(const std::string& st, const std::string& usn, const sockaddr_in& to)
{
    const std::string ip = net::localAddressFor(to);
    if (ip.empty()) return;
    if (!cfg_.bindAddress.empty() && ip != cfg_.bindAddress) return;
    std::string msg = "HTTP/1.1 200 OK\r\n";
    msg += "CACHE-CONTROL: max-age=" + std::to_string(cfg_.maxAge) + "\r\n";
    msg += "DATE: " + util::httpDate() + "\r\n";
    msg += "EXT:\r\n";
    msg += "LOCATION: " + location(ip) + "\r\n";
    msg += "SERVER: " + cfg_.server + "\r\n";
    msg += "ST: " + st + "\r\n";
    msg += "USN: " + usn + "\r\n";
    msg += "CONTENT-LENGTH: 0\r\n\r\n";
    ::sendto(tx_, msg.data(), static_cast<int>(msg.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}

} // namespace vtv::dlna
