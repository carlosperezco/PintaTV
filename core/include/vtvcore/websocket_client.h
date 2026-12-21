/**
 * @file websocket_client.h
 * @brief Cliente WebSocket (RFC 6455, solo texto, sin TLS) sobre el EventLoop.
 *
 * El transmisor lo usa para el canal ampliado con PintaTV: estado inmediato,
 * lista de pistas de audio y subtítulos, y su selección.
 */
#pragma once

#include "vtvcore/event_loop.h"
#include "vtvcore/util.h"

#include <functional>
#include <memory>
#include <string>

namespace vtv {

class WebSocketConnection : public std::enable_shared_from_this<WebSocketConnection> {
public:
    struct Handlers {
        std::function<void()> onOpen;
        std::function<void(const std::string&)> onMessage;
        std::function<void()> onClose;   ///< También si no llegó a conectarse.
    };

    /// Conecta a ws://host:puerto/ruta. Todo ocurre en el hilo del bucle.
    static std::shared_ptr<WebSocketConnection> connect(EventLoop& loop, const util::Url& url, Handlers handlers);

    WebSocketConnection(EventLoop& loop, Handlers handlers);
    ~WebSocketConnection();

    void sendText(const std::string& text);
    /// Cierra sin avisar a onClose.
    void close();
    bool isOpen() const { return open_; }

private:
    void start(const util::Url& url);
    void onEvent(short re);
    void processInput();
    void sendFrame(uint8_t opcode, const char* data, size_t len);
    void flush();
    void shutdown(bool notify);

    EventLoop& loop_;
    Handlers h_;
    socket_t sock_ = kInvalidSocket;
    std::string key_, in_, out_, message_;
    size_t outPos_ = 0;
    bool connected_ = false, open_ = false, closed_ = false;
    EventLoop::TimerId timer_ = 0, pingTimer_ = 0;
};

} // namespace vtv
