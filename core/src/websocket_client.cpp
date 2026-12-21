/**
 * @file websocket_client.cpp
 * @brief Cliente WebSocket mínimo.
 */
#include "vtvcore/websocket_client.h"
#include "vtvcore/log.h"

#include <cstring>

namespace vtv {

namespace {
constexpr size_t kMaxMessage = 4 * 1024 * 1024;
const char* const kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
} // namespace

std::shared_ptr<WebSocketConnection> WebSocketConnection::connect(EventLoop& loop, const util::Url& url, Handlers h)
{
    auto c = std::make_shared<WebSocketConnection>(loop, std::move(h));
    c->start(url);
    return c;
}

WebSocketConnection::WebSocketConnection(EventLoop& loop, Handlers handlers) : loop_(loop), h_(std::move(handlers)) {}

WebSocketConnection::~WebSocketConnection() { net::closeSocket(sock_); }

void WebSocketConnection::start(const util::Url& url)
{
    uint32_t ip = 0;
    if (!net::parseIp(url.host, ip)) {
        auto self = shared_from_this();
        loop_.post([self] { self->shutdown(true); });
        return;
    }
    uint8_t rnd[16];
    for (auto& b : rnd) b = static_cast<uint8_t>(util::randomInt(0, 255));
    key_ = util::base64Encode(rnd, sizeof rnd);
    out_ = "GET " + url.path + " HTTP/1.1\r\nHost: " + url.host + ":" + std::to_string(url.port) +
           "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key_ +
           "\r\nSec-WebSocket-Version: 13\r\n\r\n";

    sock_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    auto self = shared_from_this();
    if (sock_ == kInvalidSocket || !net::setNonBlocking(sock_)) {
        loop_.post([self] { self->shutdown(true); });
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ip;
    addr.sin_port = htons(url.port);
    if (::connect(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 &&
        !net::connectInProgress(net::lastError())) {
        loop_.post([self] { self->shutdown(true); });
        return;
    }
    std::weak_ptr<WebSocketConnection> weak = self;
    loop_.watch(sock_, POLLOUT, [weak](short re) {
        if (auto s = weak.lock()) s->onEvent(re);
    });
    timer_ = loop_.setTimeout(5000, [weak] {
        if (auto s = weak.lock())
            if (!s->open_) s->shutdown(true);
    });
}

void WebSocketConnection::onEvent(short re)
{
    auto self = shared_from_this();
    if (closed_) return;
    if (!connected_) {
        int err = 0;
        socklen_t len = sizeof err;
        getsockopt(sock_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
        if (err != 0 || (re & (POLLERR | POLLNVAL))) {
            shutdown(true);
            return;
        }
        connected_ = true;
    }
    if (re & (POLLERR | POLLNVAL)) {
        shutdown(true);
        return;
    }
    if (re & POLLOUT) flush();
    if (closed_) return;
    if (re & (POLLIN | POLLHUP)) {
        char buf[16384];
        for (;;) {
            const auto n = ::recv(sock_, buf, sizeof buf, 0);
            if (n > 0) {
                in_.append(buf, static_cast<size_t>(n));
                if (in_.size() > kMaxMessage + 16) {
                    shutdown(true);
                    return;
                }
                continue;
            }
            if (n < 0 && net::wouldBlock(net::lastError())) break;
            processInput();
            shutdown(true);
            return;
        }
        processInput();
    }
}

void WebSocketConnection::processInput()
{
    if (!open_) {
        const size_t end = in_.find("\r\n\r\n");
        if (end == std::string::npos) return;
        const std::string head = in_.substr(0, end);
        in_.erase(0, end + 4);
        const std::string accept = key_ + kGuid;
        const auto digest = util::sha1(accept.data(), accept.size());
        const std::string expected = util::base64Encode(digest.data(), digest.size());
        if (head.find(" 101 ") == std::string::npos || head.find(expected) == std::string::npos) {
            log::warn("ws-client", "Respuesta de WebSocket no válida");
            shutdown(true);
            return;
        }
        open_ = true;
        if (timer_) loop_.cancel(timer_);
        timer_ = 0;
        std::weak_ptr<WebSocketConnection> weak = shared_from_this();
        pingTimer_ = loop_.setInterval(30000, [weak] {
            if (auto s = weak.lock()) s->sendFrame(0x9, nullptr, 0);
        });
        if (h_.onOpen) h_.onOpen();
        if (closed_) return;
    }
    // Tramas del servidor (sin máscara)
    while (!closed_ && in_.size() >= 2) {
        const auto* p = reinterpret_cast<const uint8_t*>(in_.data());
        const bool fin = (p[0] & 0x80) != 0;
        const uint8_t op = p[0] & 0x0F;
        uint64_t len = p[1] & 0x7F;
        size_t pos = 2;
        if (len == 126) {
            if (in_.size() < 4) return;
            len = (uint64_t(p[2]) << 8) | p[3];
            pos = 4;
        } else if (len == 127) {
            if (in_.size() < 10) return;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | p[2 + i];
            pos = 10;
        }
        if ((p[1] & 0x80) != 0) pos += 4; // un servidor no debe enmascarar; se tolera
        if (len > kMaxMessage) {
            shutdown(true);
            return;
        }
        if (in_.size() < pos + len) return;
        std::string payload = in_.substr(pos, static_cast<size_t>(len));
        if ((p[1] & 0x80) != 0) {
            const uint8_t* m = p + pos - 4;
            for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(payload[i] ^ m[i & 3]);
        }
        in_.erase(0, pos + static_cast<size_t>(len));
        switch (op) {
        case 0x1:
        case 0x2:
            message_ = std::move(payload);
            break;
        case 0x0:
            message_ += payload;
            break;
        case 0x8:
            shutdown(true);
            return;
        case 0x9:
            sendFrame(0xA, payload.data(), payload.size());
            continue;
        default:
            continue;
        }
        if (fin && (op == 0x1 || op == 0x0)) {
            std::string msg;
            msg.swap(message_);
            if (h_.onMessage) h_.onMessage(msg);
        }
    }
}

void WebSocketConnection::sendText(const std::string& text)
{
    if (!open_ || closed_) return;
    sendFrame(0x1, text.data(), text.size());
}

void WebSocketConnection::sendFrame(uint8_t opcode, const char* data, size_t len)
{
    if (closed_) return;
    std::string f;
    f.reserve(len + 14);
    f += static_cast<char>(0x80 | opcode);
    if (len < 126) {
        f += static_cast<char>(0x80 | len);
    } else if (len < 65536) {
        f += static_cast<char>(0x80 | 126);
        f += static_cast<char>((len >> 8) & 0xFF);
        f += static_cast<char>(len & 0xFF);
    } else {
        f += static_cast<char>(0x80 | 127);
        for (int i = 7; i >= 0; --i) f += static_cast<char>((static_cast<uint64_t>(len) >> (8 * i)) & 0xFF);
    }
    uint8_t mask[4];
    for (auto& b : mask) b = static_cast<uint8_t>(util::randomInt(0, 255));
    f.append(reinterpret_cast<const char*>(mask), 4);
    for (size_t i = 0; i < len; ++i) f += static_cast<char>(data[i] ^ mask[i & 3]);
    if (outPos_ >= out_.size()) {
        out_ = std::move(f);
        outPos_ = 0;
    } else {
        out_ += f;
    }
    flush();
}

void WebSocketConnection::flush()
{
    if (closed_ || !connected_) return;
    while (outPos_ < out_.size()) {
        const auto n = ::send(sock_, out_.data() + outPos_, static_cast<int>(out_.size() - outPos_), net::sendFlags());
        if (n > 0) {
            outPos_ += static_cast<size_t>(n);
            continue;
        }
        if (net::wouldBlock(net::lastError())) break;
        shutdown(true);
        return;
    }
    if (outPos_ >= out_.size()) {
        out_.clear();
        outPos_ = 0;
        loop_.setEvents(sock_, POLLIN);
    } else {
        loop_.setEvents(sock_, POLLIN | POLLOUT);
    }
}

void WebSocketConnection::close() { shutdown(false); }

void WebSocketConnection::shutdown(bool notify)
{
    if (closed_) return;
    closed_ = true;
    open_ = false;
    if (timer_) loop_.cancel(timer_);
    if (pingTimer_) loop_.cancel(pingTimer_);
    timer_ = pingTimer_ = 0;
    if (sock_ != kInvalidSocket) {
        loop_.unwatch(sock_);
        net::closeSocket(sock_);
        sock_ = kInvalidSocket;
    }
    if (notify && h_.onClose) h_.onClose();
}

} // namespace vtv
