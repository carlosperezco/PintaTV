/**
 * @file http.h
 * @brief Servidor HTTP/1.1 mínimo con WebSocket, y cliente asíncrono para avisos GENA.
 *
 * Diseñado para la red local: mensajes pequeños, conexiones persistentes y
 * todo en el hilo del EventLoop.
 */
#pragma once

#include "vtvcore/event_loop.h"
#include "vtvcore/file_source.h"
#include "vtvcore/util.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vtv {

/// Cabeceras HTTP; la búsqueda no distingue mayúsculas.
class HttpHeaders {
public:
    const std::string* get(std::string_view name) const;
    std::string value(std::string_view name) const;
    void set(std::string name, std::string value);
    void add(std::string name, std::string value);
    const std::vector<std::pair<std::string, std::string>>& items() const { return items_; }

private:
    std::vector<std::pair<std::string, std::string>> items_;
};

struct HttpRequest {
    std::string method;
    std::string target;   ///< Tal como llega ("/ruta?x=1").
    std::string path;     ///< Sin la consulta.
    std::string query;
    std::string version;  ///< "HTTP/1.1"
    HttpHeaders headers;
    std::string body;
    std::string peerAddress;
    uint16_t peerPort = 0;
    std::string localAddress; ///< Dirección local por la que llegó (útil para URLs absolutas).
    uint16_t localPort = 0;
};

struct HttpResponse {
    int status = 200;
    HttpHeaders headers;
    std::string body;
    bool closeConnection = false;

    /// Si hay archivo, se envía [fileOffset, fileOffset + fileLength) en lugar de body,
    /// por partes y sin cargarlo en memoria.
    std::shared_ptr<FileSource> file;
    uint64_t fileOffset = 0;
    uint64_t fileLength = 0;

    static HttpResponse make(int status, std::string body = {},
                             std::string contentType = "text/plain; charset=utf-8");

    /**
     * @brief Respuesta para un archivo, con soporte de "Range: bytes=a-b" (206/416),
     * Accept-Ranges y las cabeceras DLNA de transferencia.
     */
    static HttpResponse serveFile(const HttpRequest& req, std::shared_ptr<FileSource> file, const std::string& mime);
};

const char* httpReason(int status);

using HttpHandler = std::function<HttpResponse(const HttpRequest&)>;

/// Cliente WebSocket conectado al servidor.
class WebSocketClient {
public:
    virtual ~WebSocketClient() = default;
    virtual uint64_t id() const = 0;
    virtual void sendText(const std::string& text) = 0;
    virtual void close() = 0;
    virtual const std::string& peerAddress() const = 0;
};
using WebSocketPtr = std::shared_ptr<WebSocketClient>;

struct WebSocketHandlers {
    std::function<void(const WebSocketPtr&)> onOpen;
    std::function<void(const WebSocketPtr&, const std::string&)> onMessage;
    std::function<void(const WebSocketPtr&)> onClose;
};

class HttpServer {
public:
    explicit HttpServer(EventLoop& loop);
    ~HttpServer();
    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    /// Escucha en 0.0.0.0. Si el puerto está ocupado prueba los siguientes.
    bool listen(uint16_t port, int tries = 10);
    /// Cierra el socket de escucha y todas las conexiones (sin avisar a los manejadores).
    void close();
    uint16_t port() const { return port_; }

    /// Ruta exacta. @p method puede ser "*".
    void route(std::string method, std::string path, HttpHandler handler);
    /// Ruta por prefijo.
    void routePrefix(std::string method, std::string prefix, HttpHandler handler);
    /// Ruta WebSocket.
    void websocket(std::string path, WebSocketHandlers handlers);

    /// Valor de la cabecera Server.
    void setServerHeader(std::string value) { serverHeader_ = std::move(value); }
    const std::string& serverHeader() const { return serverHeader_; }

private:
    class Connection;
    friend class Connection;

    struct Route {
        std::string method;
        std::string path;
        bool prefix = false;
        HttpHandler handler;
    };

    void onAccept();
    void checkIdle();
    HttpResponse dispatch(const HttpRequest& req);
    const WebSocketHandlers* findWebSocket(const std::string& path) const;
    void removeConnection(uint64_t id);

    EventLoop& loop_;
    socket_t listener_ = kInvalidSocket;
    uint16_t port_ = 0;
    std::string serverHeader_ = "vtv/0";
    std::vector<Route> routes_;
    std::vector<std::pair<std::string, WebSocketHandlers>> wsRoutes_;
    std::unordered_map<uint64_t, std::shared_ptr<Connection>> conns_;
    uint64_t nextId_ = 1;
    EventLoop::TimerId idleTimer_ = 0;
};

/// Respuesta recibida por el cliente HTTP.
struct HttpClientResponse {
    int status = -1;          ///< -1: error de red o plazo vencido.
    HttpHeaders headers;
    std::string body;
};

/**
 * @brief Petición HTTP sin bloquear (una conexión por petición, máx. 4 MB de respuesta).
 * @param done Se llama en el hilo del bucle, siempre una vez.
 */
void httpRequestAsync(EventLoop& loop, const util::Url& url, const std::string& method,
                      const HttpHeaders& headers, const std::string& body,
                      std::function<void(const HttpClientResponse&)> done, uint32_t timeoutMs = 8000);

/// Igual que httpRequestAsync, pero solo interesa el código (avisos GENA NOTIFY).
void httpSendAsync(EventLoop& loop, const util::Url& url, const std::string& method,
                   const HttpHeaders& headers, const std::string& body,
                   std::function<void(int status)> done, uint32_t timeoutMs = 5000);

} // namespace vtv
