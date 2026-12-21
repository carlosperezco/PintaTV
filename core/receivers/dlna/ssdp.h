/**
 * @file ssdp.h
 * @brief Anuncio y descubrimiento SSDP (UPnP Device Architecture 1.0, sección 1).
 *
 * Escucha en 239.255.255.250:1900, responde a M-SEARCH y envía NOTIFY
 * (ssdp:alive al arrancar y periódicamente; ssdp:byebye al parar).
 */
#pragma once

#include "vtvcore/event_loop.h"
#include "vtvcore/net.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace vtv::dlna {

class SsdpServer {
public:
    struct Config {
        std::string uuid;                      ///< Sin el prefijo "uuid:".
        std::string deviceType;                ///< urn:schemas-upnp-org:device:MediaRenderer:1
        std::vector<std::string> serviceTypes;
        std::string locationPath;              ///< "/dlna/device.xml"
        uint16_t httpPort = 0;
        std::string server;                    ///< Valor de la cabecera SERVER.
        std::string bindAddress;               ///< Vacío = todas las interfaces.
        int maxAge = 1800;
    };

    SsdpServer(EventLoop& loop, Config config);
    ~SsdpServer();
    SsdpServer(const SsdpServer&) = delete;
    SsdpServer& operator=(const SsdpServer&) = delete;

    bool start();
    /// Envía ssdp:byebye y cierra los sockets. No necesita el bucle en marcha.
    void stop();

private:
    /// Pares (NT/ST, USN) que se anuncian.
    std::vector<std::pair<std::string, std::string>> targets() const;
    void onReadable();
    void handleSearch(const std::string& st, int mx, const sockaddr_in& from);
    void sendResponse(const std::string& st, const std::string& usn, const sockaddr_in& to);
    void announce(bool alive);
    void refreshInterfaces();
    std::vector<net::Interface> interfaces() const;
    std::string location(const std::string& ip) const;

    EventLoop& loop_;
    Config cfg_;
    socket_t rx_ = kInvalidSocket;  ///< Escucha en 1900 (multicast).
    socket_t tx_ = kInvalidSocket;  ///< Envía NOTIFY y respuestas.
    std::set<uint32_t> joined_;
    EventLoop::TimerId aliveTimer_ = 0, ifaceTimer_ = 0;
    std::vector<EventLoop::TimerId> pending_;
};

} // namespace vtv::dlna
