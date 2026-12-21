/**
 * @file net.h
 * @brief Capa fina sobre los sockets de Windows (Winsock) y POSIX.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <poll.h>
#  include <sys/socket.h>
#  include <sys/types.h>
#endif

namespace vtv {

#ifdef _WIN32
using socket_t = SOCKET;
constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#else
using socket_t = int;
constexpr socket_t kInvalidSocket = -1;
#endif

namespace net {

/// Inicializa la red (WSAStartup en Windows). Se puede llamar varias veces.
bool init();
/// Libera la red (WSACleanup en Windows).
void cleanup();

void closeSocket(socket_t s);
bool setNonBlocking(socket_t s);
bool setReuseAddress(socket_t s);

/// Último error de socket del hilo actual.
int lastError();
/// true si el error significa "inténtelo más tarde".
bool wouldBlock(int err);
/// true si el error de connect() significa "conexión en curso".
bool connectInProgress(int err);
std::string errorString(int err);

/// poll()/WSAPoll(). Devuelve lo mismo que poll().
int poll(pollfd* fds, size_t count, int timeoutMs);

/// Banderas para send(): evita SIGPIPE en Linux.
int sendFlags();

/// Interfaz de red IPv4.
struct Interface {
    std::string name;     ///< Nombre legible (UTF-8).
    std::string address;  ///< "192.168.1.10".
    uint32_t addr = 0;    ///< Dirección en orden de red.
    uint32_t mask = 0;    ///< Máscara en orden de red.
    bool loopback = false;
};

/// Interfaces IPv4 activas.
std::vector<Interface> listInterfaces(bool includeLoopback = false);

/// Dirección local que el sistema usaría para llegar a @p peer (vacía si falla).
std::string localAddressFor(const sockaddr_in& peer);

/// Dirección IPv4 (orden de red) como texto.
std::string ipToString(uint32_t addrNetworkOrder);
/// Texto a IPv4 (orden de red). false si no es una IPv4 válida.
bool parseIp(const std::string& text, uint32_t& addrNetworkOrder);

/// Nombre del equipo (vacío si no se puede obtener).
std::string hostName();

/**
 * @brief Crea un socket TCP de escucha en 0.0.0.0.
 * Si el puerto está ocupado prueba los siguientes (hasta @p tries).
 * @param[in,out] port Puerto deseado; al volver, el puerto obtenido.
 */
socket_t createTcpListener(uint16_t& port, int tries);

} // namespace net
} // namespace vtv
