/**
 * @file http_server.cpp
 * @brief Servidor HTTP/1.1 y WebSocket (RFC 6455) sobre el EventLoop.
 */
#include "vtvcore/http.h"
#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <algorithm>
#include <cstring>

namespace vtv {

namespace {
constexpr size_t kMaxHeader = 16 * 1024;
constexpr size_t kMaxBody = 1024 * 1024;
constexpr size_t kMaxWsMessage = 1024 * 1024;
constexpr uint64_t kHttpIdleMs = 30000;
constexpr uint64_t kStreamIdleMs = 3600000;   ///< Envío de archivo detenido (receptor en pausa): 1 h.
constexpr size_t kFileChunk = 256 * 1024;
constexpr uint64_t kWsPingMs = 30000;
constexpr uint64_t kWsDeadMs = 90000;
const char* const kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
} // namespace

// =============================================================================
// Cabeceras y respuestas
// =============================================================================
const std::string* HttpHeaders::get(std::string_view name) const
{
    for (const auto& kv : items_)
        if (util::iequals(kv.first, name)) return &kv.second;
    return nullptr;
}

std::string HttpHeaders::value(std::string_view name) const
{
    const std::string* v = get(name);
    return v ? *v : std::string();
}

void HttpHeaders::set(std::string name, std::string value)
{
    for (auto& kv : items_)
        if (util::iequals(kv.first, name)) {
            kv.second = std::move(value);
            return;
        }
    items_.emplace_back(std::move(name), std::move(value));
}

void HttpHeaders::add(std::string name, std::string value) { items_.emplace_back(std::move(name), std::move(value)); }

HttpResponse HttpResponse::make(int status, std::string body, std::string contentType)
{
    HttpResponse r;
    r.status = status;
    r.body = std::move(body);
    if (!contentType.empty()) r.headers.set("Content-Type", std::move(contentType));
    return r;
}

HttpResponse HttpResponse::serveFile(const HttpRequest& req, std::shared_ptr<FileSource> file, const std::string& mime)
{
    HttpResponse r;
    const uint64_t size = file->size();
    r.headers.set("Content-Type", mime.empty() ? "application/octet-stream" : mime);
    r.headers.set("Accept-Ranges", "bytes");
    // Cabeceras DLNA: muchos TV las piden para aceptar el contenido y para permitir buscar.
    if (!req.headers.value("transferMode.dlna.org").empty() || !req.headers.value("getcontentFeatures.dlna.org").empty())
        r.headers.set("transferMode.dlna.org", "Streaming");
    if (req.headers.value("getcontentFeatures.dlna.org") == "1")
        r.headers.set("contentFeatures.dlna.org", "DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000");

    uint64_t start = 0, end = size == 0 ? 0 : size - 1;
    bool partial = false;
    const std::string range = req.headers.value("Range");
    if (util::istartsWith(range, "bytes=") && range.find(',') == std::string::npos) {
        const std::string spec(util::trim(std::string_view(range).substr(6)));
        const size_t dash = spec.find('-');
        long long a = -1, b = -1;
        bool ok = dash != std::string::npos;
        if (ok) {
            const std::string_view sa = std::string_view(spec).substr(0, dash);
            const std::string_view sb = std::string_view(spec).substr(dash + 1);
            if (!sa.empty() && !util::parseInt(sa, a)) ok = false;
            if (!sb.empty() && !util::parseInt(sb, b)) ok = false;
            if (sa.empty() && sb.empty()) ok = false;
        }
        if (ok) {
            if (a < 0) { // "bytes=-N": los últimos N bytes
                const uint64_t n = static_cast<uint64_t>(b);
                start = n >= size ? 0 : size - n;
            } else {
                start = static_cast<uint64_t>(a);
                if (b >= 0 && static_cast<uint64_t>(b) < end) end = static_cast<uint64_t>(b);
            }
            if (size == 0 || start >= size || start > end) {
                HttpResponse e = make(416, {}, {});
                e.headers.set("Content-Range", "bytes */" + std::to_string(size));
                return e;
            }
            partial = true;
        }
    }
    r.status = partial ? 206 : 200;
    if (partial)
        r.headers.set("Content-Range",
                      "bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" + std::to_string(size));
    r.file = std::move(file);
    r.fileOffset = start;
    r.fileLength = size == 0 ? 0 : end - start + 1;
    return r;
}

const char* httpReason(int status)
{
    switch (status) {
    case 101: return "Switching Protocols";
    case 200: return "OK";
    case 204: return "No Content";
    case 206: return "Partial Content";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 411: return "Length Required";
    case 412: return "Precondition Failed";
    case 413: return "Payload Too Large";
    case 416: return "Range Not Satisfiable";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default: return "Unknown";
    }
}

// =============================================================================
// Conexión
// =============================================================================
class HttpServer::Connection : public WebSocketClient, public std::enable_shared_from_this<Connection> {
public:
    Connection(HttpServer& srv, socket_t s, const sockaddr_in& peer, uint64_t id)
        : srv_(srv), sock_(s), id_(id)
    {
        peerAddr_ = net::ipToString(peer.sin_addr.s_addr);
        peerPort_ = ntohs(peer.sin_port);
        sockaddr_in local{};
        socklen_t len = sizeof local;
        if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
            localAddr_ = net::ipToString(local.sin_addr.s_addr);
            localPort_ = ntohs(local.sin_port);
        }
        lastActivity = util::nowMs();
    }

    ~Connection() override
    {
        if (!closed_) net::closeSocket(sock_);
    }

    void start()
    {
        std::weak_ptr<Connection> weak = shared_from_this();
        srv_.loop_.watch(sock_, POLLIN, [weak](short re) {
            if (auto self = weak.lock()) self->onEvent(re);
        });
    }

    // --- WebSocketClient ---
    uint64_t id() const override { return id_; }
    const std::string& peerAddress() const override { return peerAddr_; }

    void sendText(const std::string& text) override
    {
        if (closed_ || closing_ || !ws_) return;
        sendFrame(0x1, text.data(), text.size());
        flush();
    }

    void close() override
    {
        if (closed_ || closing_) return;
        if (ws_) {
            const char code[2] = {static_cast<char>(0x03), static_cast<char>(0xE8)}; // 1000
            sendFrame(0x8, code, 2);
        }
        closing_ = true;
        flush();
    }

    bool isWebSocket() const { return ws_; }

    /// Cierra ya. @p notify indica si se avisa al manejador WebSocket.
    void closeNow(bool notify = true)
    {
        if (closed_) return;
        closed_ = true;
        auto self = shared_from_this(); // vive hasta el final de esta función
        srv_.loop_.unwatch(sock_);
        net::closeSocket(sock_);
        sock_ = kInvalidSocket;
        if (ws_ && notify && wsHandlers_ && wsHandlers_->onClose) wsHandlers_->onClose(self);
        srv_.removeConnection(id_);
    }

    /// Mantenimiento periódico: cierra inactivas y envía ping en WebSocket.
    void checkIdle(uint64_t now)
    {
        const uint64_t idle = now - lastActivity;
        if (!ws_) {
            // Un envío de archivo detenido suele ser un receptor en pausa: no se corta pronto,
            // porque algunos reproductores lo interpretarían como el final del vídeo.
            if (idle > (fileSrc_ ? kStreamIdleMs : kHttpIdleMs)) closeNow();
            return;
        }
        if (idle > kWsDeadMs) {
            closeNow();
        } else if (idle > kWsPingMs && now - lastPing_ > kWsPingMs) {
            lastPing_ = now;
            sendFrame(0x9, nullptr, 0);
            flush();
        }
    }

    uint64_t lastActivity = 0;

private:
    void onEvent(short re)
    {
        auto self = shared_from_this();
        if (re & (POLLERR | POLLNVAL)) {
            closeNow();
            return;
        }
        if (re & POLLOUT) flush();
        if (closed_) return;
        if (re & (POLLIN | POLLHUP)) handleRead();
    }

    void handleRead()
    {
        char buf[16384];
        for (;;) {
            const auto n = ::recv(sock_, buf, sizeof buf, 0);
            if (n > 0) {
                in_.append(buf, static_cast<size_t>(n));
                lastActivity = util::nowMs();
                if (in_.size() > kMaxHeader + kMaxBody + 64) {
                    closeNow();
                    return;
                }
                continue;
            }
            if (n == 0) { // el otro extremo cerró
                closeNow();
                return;
            }
            const int err = net::lastError();
            if (net::wouldBlock(err)) break;
            closeNow();
            return;
        }
        processInput();
    }

    void processInput()
    {
        // Mientras se envía un archivo no se atienden más peticiones de esta conexión.
        while (!closed_ && !closing_ && !fileSrc_ && !in_.empty()) {
            const bool progressed = ws_ ? processWs() : processHttp();
            if (!progressed) break;
        }
    }

    // --- HTTP ---------------------------------------------------------------
    void respondError(int status)
    {
        HttpResponse r = HttpResponse::make(status, httpReason(status));
        r.closeConnection = true;
        queueResponse(r, false);
        closing_ = true;
        flush();
    }

    bool processHttp()
    {
        const size_t hdrEnd = in_.find("\r\n\r\n");
        if (hdrEnd == std::string::npos) {
            if (in_.size() > kMaxHeader) respondError(431);
            return false;
        }
        HttpRequest req;
        std::string_view head(in_.data(), hdrEnd);
        size_t lineEnd = head.find("\r\n");
        std::string_view first = head.substr(0, lineEnd);
        {
            const auto parts = util::split(first, ' ');
            if (parts.size() < 3) {
                respondError(400);
                return false;
            }
            req.method = std::string(parts[0]);
            req.target = std::string(parts[1]);
            req.version = std::string(parts[2]);
        }
        size_t pos = lineEnd == std::string_view::npos ? head.size() : lineEnd + 2;
        while (pos < head.size()) {
            size_t e = head.find("\r\n", pos);
            if (e == std::string_view::npos) e = head.size();
            std::string_view line = head.substr(pos, e - pos);
            const size_t colon = line.find(':');
            if (colon != std::string_view::npos)
                req.headers.add(std::string(util::trim(line.substr(0, colon))), std::string(util::trim(line.substr(colon + 1))));
            pos = e + 2;
        }

        if (const std::string* te = req.headers.get("Transfer-Encoding")) {
            if (!util::iequals(*te, "identity")) {
                respondError(411); // no se admiten cuerpos "chunked" (no los usa ningún controlador conocido)
                return false;
            }
        }
        long long length = 0;
        if (const std::string* cl = req.headers.get("Content-Length")) {
            if (!util::parseInt(*cl, length) || length < 0) {
                respondError(400);
                return false;
            }
            if (static_cast<size_t>(length) > kMaxBody) {
                respondError(413);
                return false;
            }
        }
        const size_t total = hdrEnd + 4 + static_cast<size_t>(length);
        if (in_.size() < total) return false;
        req.body = in_.substr(hdrEnd + 4, static_cast<size_t>(length));
        in_.erase(0, total);

        const size_t q = req.target.find('?');
        req.path = req.target.substr(0, q);
        if (q != std::string::npos) req.query = req.target.substr(q + 1);
        req.peerAddress = peerAddr_;
        req.peerPort = peerPort_;
        req.localAddress = localAddr_;
        req.localPort = localPort_;

        // ¿Petición de WebSocket?
        if (util::iequals(req.method, "GET") && util::iequals(req.headers.value("Upgrade"), "websocket")) {
            const WebSocketHandlers* h = srv_.findWebSocket(req.path);
            const std::string key = req.headers.value("Sec-WebSocket-Key");
            if (!h || key.empty()) {
                respondError(h ? 400 : 404);
                return false;
            }
            const std::string accept = key + kWsGuid;
            const auto digest = util::sha1(accept.data(), accept.size());
            std::string resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                               "Sec-WebSocket-Accept: " + util::base64Encode(digest.data(), digest.size()) + "\r\n\r\n";
            queue(resp);
            ws_ = true;
            wsHandlers_ = h;
            flush();
            if (closed_) return false;
            if (h->onOpen) h->onOpen(shared_from_this());
            return true;
        }

        HttpResponse res = srv_.dispatch(req);
        bool keepAlive = util::iequals(req.version, "HTTP/1.1");
        const std::string conn = req.headers.value("Connection");
        if (util::iequals(conn, "close")) keepAlive = false;
        if (util::iequals(conn, "keep-alive")) keepAlive = true;
        if (res.closeConnection) keepAlive = false;
        res.closeConnection = !keepAlive;
        queueResponse(res, util::iequals(req.method, "HEAD"));
        if (!keepAlive) closing_ = true;
        flush();
        if (log::enabled(log::Level::Debug))
            log::debug("http", peerAddr_ + " " + req.method + " " + req.target + " -> " + std::to_string(res.status));
        return !closing_ && !fileSrc_;
    }

    void queueResponse(const HttpResponse& res, bool headOnly)
    {
        std::string out;
        out.reserve(256 + res.body.size());
        out += "HTTP/1.1 ";
        out += std::to_string(res.status);
        out += ' ';
        out += httpReason(res.status);
        out += "\r\nServer: ";
        out += srv_.serverHeader_;
        out += "\r\nDate: ";
        out += util::httpDate();
        out += "\r\nContent-Length: ";
        out += std::to_string(res.file ? res.fileLength : res.body.size());
        if (res.closeConnection) out += "\r\nConnection: close";
        for (const auto& kv : res.headers.items()) {
            out += "\r\n";
            out += kv.first;
            out += ": ";
            out += kv.second;
        }
        out += "\r\n\r\n";
        if (!headOnly && !res.file) out += res.body;
        queue(std::move(out));
        if (res.file && !headOnly && res.fileLength > 0) {
            fileSrc_ = res.file;
            filePos_ = res.fileOffset;
            fileEnd_ = res.fileOffset + res.fileLength;
        }
    }

    // --- WebSocket ----------------------------------------------------------
    bool processWs()
    {
        if (in_.size() < 2) return false;
        const auto* p = reinterpret_cast<const uint8_t*>(in_.data());
        const bool fin = (p[0] & 0x80) != 0;
        const uint8_t op = p[0] & 0x0F;
        const bool masked = (p[1] & 0x80) != 0;
        uint64_t len = p[1] & 0x7F;
        size_t pos = 2;
        if (len == 126) {
            if (in_.size() < 4) return false;
            len = (uint64_t(p[2]) << 8) | p[3];
            pos = 4;
        } else if (len == 127) {
            if (in_.size() < 10) return false;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | p[2 + i];
            pos = 10;
        }
        if (!masked) { // el cliente siempre debe enmascarar
            wsFail(1002);
            return false;
        }
        if (len > kMaxWsMessage) {
            wsFail(1009);
            return false;
        }
        if (in_.size() < pos + 4 + len) return false;
        uint8_t mask[4];
        std::memcpy(mask, p + pos, 4);
        pos += 4;
        std::string payload = in_.substr(pos, static_cast<size_t>(len));
        for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(payload[i] ^ mask[i & 3]);
        in_.erase(0, pos + static_cast<size_t>(len));

        switch (op) {
        case 0x8: // cierre
            sendFrame(0x8, payload.data(), payload.size() >= 2 ? 2 : 0);
            closing_ = true;
            flush();
            return false;
        case 0x9: // ping
            sendFrame(0xA, payload.data(), payload.size());
            flush();
            return true;
        case 0xA: // pong
            return true;
        case 0x1:
        case 0x2:
            wsMessage_ = std::move(payload);
            wsOpcode_ = op;
            break;
        case 0x0:
            if (wsMessage_.size() + payload.size() > kMaxWsMessage) {
                wsFail(1009);
                return false;
            }
            wsMessage_ += payload;
            break;
        default:
            wsFail(1002);
            return false;
        }
        if (fin) {
            std::string msg;
            msg.swap(wsMessage_);
            if (wsOpcode_ == 0x1 && wsHandlers_ && wsHandlers_->onMessage) wsHandlers_->onMessage(shared_from_this(), msg);
        }
        return true;
    }

    void wsFail(uint16_t code)
    {
        const char c[2] = {static_cast<char>(code >> 8), static_cast<char>(code & 0xFF)};
        sendFrame(0x8, c, 2);
        closing_ = true;
        flush();
    }

    void sendFrame(uint8_t opcode, const char* data, size_t len)
    {
        std::string f;
        f.reserve(len + 10);
        f += static_cast<char>(0x80 | opcode);
        if (len < 126) {
            f += static_cast<char>(len);
        } else if (len < 65536) {
            f += static_cast<char>(126);
            f += static_cast<char>((len >> 8) & 0xFF);
            f += static_cast<char>(len & 0xFF);
        } else {
            f += static_cast<char>(127);
            for (int i = 7; i >= 0; --i) f += static_cast<char>((static_cast<uint64_t>(len) >> (8 * i)) & 0xFF);
        }
        if (len) f.append(data, len);
        queue(std::move(f));
    }

    // --- Escritura ----------------------------------------------------------
    void queue(std::string data)
    {
        if (out_.empty()) {
            out_ = std::move(data);
            outPos_ = 0;
        } else {
            out_ += data;
        }
    }

    /// Lee el siguiente trozo del archivo en curso. false si no queda nada (o falló).
    bool refillFromFile()
    {
        if (!fileSrc_) return false;
        if (filePos_ >= fileEnd_) {
            fileSrc_.reset();
            return false;
        }
        const size_t want = static_cast<size_t>(std::min<uint64_t>(kFileChunk, fileEnd_ - filePos_));
        out_.resize(want);
        outPos_ = 0;
        const long long n = fileSrc_->readAt(filePos_, &out_[0], want);
        if (n <= 0) { // error de lectura o archivo truncado: se corta la conexión
            out_.clear();
            fileSrc_.reset();
            closing_ = true;
            return false;
        }
        out_.resize(static_cast<size_t>(n));
        filePos_ += static_cast<uint64_t>(n);
        return true;
    }

    void flush()
    {
        if (closed_) return;
        for (;;) {
            if (outPos_ >= out_.size()) {
                out_.clear();
                outPos_ = 0;
                if (!refillFromFile()) break;
            }
            const auto n = ::send(sock_, out_.data() + outPos_, static_cast<int>(out_.size() - outPos_), net::sendFlags());
            if (n > 0) {
                outPos_ += static_cast<size_t>(n);
                lastActivity = util::nowMs();
                continue;
            }
            const int err = net::lastError();
            if (net::wouldBlock(err)) break;
            closeNow();
            return;
        }
        if (outPos_ >= out_.size() && !fileSrc_) {
            out_.clear();
            outPos_ = 0;
            if (closing_) {
                closeNow();
                return;
            }
            srv_.loop_.setEvents(sock_, POLLIN);
            processInput(); // peticiones que llegaron mientras se enviaba el archivo
        } else {
            srv_.loop_.setEvents(sock_, POLLIN | POLLOUT);
        }
    }

    HttpServer& srv_;
    socket_t sock_;
    uint64_t id_;
    std::string peerAddr_, localAddr_;
    uint16_t peerPort_ = 0, localPort_ = 0;
    std::string in_, out_;
    size_t outPos_ = 0;
    bool closing_ = false, closed_ = false;
    bool ws_ = false;
    const WebSocketHandlers* wsHandlers_ = nullptr;
    std::string wsMessage_;
    uint8_t wsOpcode_ = 0;
    uint64_t lastPing_ = 0;
    std::shared_ptr<FileSource> fileSrc_;
    uint64_t filePos_ = 0, fileEnd_ = 0;
};

// =============================================================================
// Servidor
// =============================================================================
HttpServer::HttpServer(EventLoop& loop) : loop_(loop) {}

HttpServer::~HttpServer() { close(); }

bool HttpServer::listen(uint16_t port, int tries)
{
    close();
    uint16_t p = port;
    listener_ = net::createTcpListener(p, tries);
    if (listener_ == kInvalidSocket) return false;
    port_ = p;
    loop_.watch(listener_, POLLIN, [this](short) { onAccept(); });
    idleTimer_ = loop_.setInterval(5000, [this] { checkIdle(); });
    log::info("http", "Servidor HTTP en el puerto " + std::to_string(port_));
    return true;
}

void HttpServer::close()
{
    if (idleTimer_) {
        loop_.cancel(idleTimer_);
        idleTimer_ = 0;
    }
    if (listener_ != kInvalidSocket) {
        loop_.unwatch(listener_);
        net::closeSocket(listener_);
        listener_ = kInvalidSocket;
    }
    auto conns = conns_; // copia: closeNow() borra del mapa
    for (auto& kv : conns) kv.second->closeNow(false);
    conns_.clear();
}

void HttpServer::route(std::string method, std::string path, HttpHandler handler)
{
    routes_.push_back(Route{std::move(method), std::move(path), false, std::move(handler)});
}

void HttpServer::routePrefix(std::string method, std::string prefix, HttpHandler handler)
{
    routes_.push_back(Route{std::move(method), std::move(prefix), true, std::move(handler)});
}

void HttpServer::websocket(std::string path, WebSocketHandlers handlers)
{
    wsRoutes_.emplace_back(std::move(path), std::move(handlers));
}

const WebSocketHandlers* HttpServer::findWebSocket(const std::string& path) const
{
    for (const auto& r : wsRoutes_)
        if (r.first == path) return &r.second;
    return nullptr;
}

void HttpServer::onAccept()
{
    for (int i = 0; i < 32; ++i) {
        sockaddr_in peer{};
        socklen_t len = sizeof peer;
        socket_t s = ::accept(listener_, reinterpret_cast<sockaddr*>(&peer), &len);
        if (s == kInvalidSocket) return;
        if (!net::setNonBlocking(s)) {
            net::closeSocket(s);
            continue;
        }
        int one = 1;
        setsockopt(s, IPPROTO_TCP, 1 /* TCP_NODELAY */, reinterpret_cast<const char*>(&one), sizeof one);
        const uint64_t id = nextId_++;
        auto conn = std::make_shared<Connection>(*this, s, peer, id);
        conns_[id] = conn;
        conn->start();
    }
}

void HttpServer::checkIdle()
{
    const uint64_t now = util::nowMs();
    auto conns = conns_;
    for (auto& kv : conns) kv.second->checkIdle(now);
}

void HttpServer::removeConnection(uint64_t id) { conns_.erase(id); }

HttpResponse HttpServer::dispatch(const HttpRequest& req)
{
    bool pathFound = false;
    for (const auto& r : routes_) {
        const bool match = r.prefix ? util::startsWith(req.path, r.path) : req.path == r.path;
        if (!match) continue;
        pathFound = true;
        if (r.method == "*" || util::iequals(r.method, req.method) ||
            (util::iequals(req.method, "HEAD") && util::iequals(r.method, "GET"))) {
            try {
                return r.handler(req);
            } catch (const std::exception& e) {
                log::error("http", std::string("Error en el manejador: ") + e.what());
                return HttpResponse::make(500, "Internal Server Error");
            }
        }
    }
    return HttpResponse::make(pathFound ? 405 : 404, pathFound ? "Method Not Allowed" : "Not Found");
}

} // namespace vtv
