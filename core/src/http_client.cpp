/**
 * @file http_client.cpp
 * @brief Cliente HTTP asíncrono mínimo (una petición por conexión).
 *
 * Lo usan los avisos GENA (receptor) y el control DLNA del transmisor (SOAP,
 * descripciones de dispositivos). Entiende Content-Length, "chunked" y cierre de conexión.
 */
#include "vtvcore/http.h"
#include "vtvcore/log.h"

#ifndef _WIN32
#  include <netdb.h>
#endif

namespace vtv {

namespace {

constexpr size_t kMaxResponse = 4 * 1024 * 1024;

/// Decodifica un cuerpo "chunked". false si está incompleto o mal formado.
bool decodeChunked(const std::string& in, std::string& out, bool& complete)
{
    complete = false;
    size_t p = 0;
    out.clear();
    for (;;) {
        const size_t eol = in.find("\r\n", p);
        if (eol == std::string::npos) return true; // incompleto
        std::string_view sizeText = std::string_view(in).substr(p, eol - p);
        const size_t semi = sizeText.find(';');
        if (semi != std::string_view::npos) sizeText = sizeText.substr(0, semi);
        sizeText = util::trim(sizeText);
        unsigned long long n = 0;
        if (sizeText.empty()) return false;
        for (char c : sizeText) {
            n <<= 4;
            if (c >= '0' && c <= '9') n |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') n |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') n |= static_cast<unsigned>(c - 'A' + 10);
            else return false;
            if (n > kMaxResponse) return false;
        }
        p = eol + 2;
        if (n == 0) {
            complete = true;
            return true;
        }
        if (in.size() < p + n + 2) return true; // incompleto
        out.append(in, p, static_cast<size_t>(n));
        p += static_cast<size_t>(n) + 2;
    }
}

class AsyncRequest : public std::enable_shared_from_this<AsyncRequest> {
public:
    AsyncRequest(EventLoop& loop, std::function<void(const HttpClientResponse&)> done)
        : loop_(loop), done_(std::move(done))
    {
    }

    ~AsyncRequest() { net::closeSocket(sock_); }

    void start(const util::Url& url, const std::string& method, const HttpHeaders& headers,
               const std::string& body, uint32_t timeoutMs)
    {
        if (url.scheme != "http") { // sin TLS: solo red local
            fail();
            return;
        }
        uint32_t ip = 0;
        if (!net::parseIp(url.host, ip)) {
            // Casi siempre es una IP; si no, se resuelve (bloqueante, poco frecuente).
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo* res = nullptr;
            if (getaddrinfo(url.host.c_str(), nullptr, &hints, &res) != 0 || !res) {
                fail();
                return;
            }
            ip = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr.s_addr;
            freeaddrinfo(res);
        }
        headOnly_ = method == "HEAD";

        request_ = method + " " + url.path + " HTTP/1.1\r\nHOST: " + url.host + ":" + std::to_string(url.port) +
                   "\r\nCONTENT-LENGTH: " + std::to_string(body.size()) + "\r\nCONNECTION: close";
        for (const auto& kv : headers.items()) request_ += "\r\n" + kv.first + ": " + kv.second;
        request_ += "\r\n\r\n";
        request_ += body;

        sock_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock_ == kInvalidSocket || !net::setNonBlocking(sock_)) {
            fail();
            return;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ip;
        addr.sin_port = htons(url.port);
        if (::connect(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 &&
            !net::connectInProgress(net::lastError())) {
            fail();
            return;
        }
        auto self = shared_from_this();
        loop_.watch(sock_, POLLOUT, [self](short re) { self->onEvent(re); });
        timer_ = loop_.setTimeout(timeoutMs, [self] { self->fail(); });
    }

private:
    void onEvent(short re)
    {
        if (finished_) return;
        if (!connected_) {
            int err = 0;
            socklen_t len = sizeof err;
            getsockopt(sock_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
            if (err != 0 || (re & (POLLERR | POLLNVAL))) {
                fail();
                return;
            }
            connected_ = true;
        }
        if (sent_ < request_.size()) {
            const auto n = ::send(sock_, request_.data() + sent_, static_cast<int>(request_.size() - sent_), net::sendFlags());
            if (n > 0) sent_ += static_cast<size_t>(n);
            else if (!net::wouldBlock(net::lastError())) {
                fail();
                return;
            }
            if (sent_ >= request_.size()) loop_.setEvents(sock_, POLLIN);
            return;
        }
        bool closed = false;
        char buf[16384];
        for (;;) {
            const auto n = ::recv(sock_, buf, sizeof buf, 0);
            if (n > 0) {
                raw_.append(buf, static_cast<size_t>(n));
                if (raw_.size() > kMaxResponse) {
                    fail();
                    return;
                }
                continue;
            }
            if (n < 0 && net::wouldBlock(net::lastError())) break;
            closed = true; // cerrado o error
            break;
        }
        tryComplete(closed);
    }

    void tryComplete(bool closed)
    {
        const size_t hdrEnd = raw_.find("\r\n\r\n");
        if (hdrEnd == std::string::npos) {
            if (closed) fail();
            return;
        }
        if (!headersParsed_) {
            headersParsed_ = true;
            std::string_view head(raw_.data(), hdrEnd);
            const size_t eol = head.find("\r\n");
            const auto parts = util::split(head.substr(0, eol), ' ');
            long long st = -1;
            if (parts.size() < 2 || !util::parseInt(parts[1], st)) {
                fail();
                return;
            }
            res_.status = static_cast<int>(st);
            size_t pos = eol == std::string_view::npos ? head.size() : eol + 2;
            while (pos < head.size()) {
                size_t e = head.find("\r\n", pos);
                if (e == std::string_view::npos) e = head.size();
                const std::string_view line = head.substr(pos, e - pos);
                const size_t c = line.find(':');
                if (c != std::string_view::npos)
                    res_.headers.add(std::string(util::trim(line.substr(0, c))), std::string(util::trim(line.substr(c + 1))));
                pos = e + 2;
            }
            bodyStart_ = hdrEnd + 4;
            chunked_ = util::iequals(res_.headers.value("Transfer-Encoding"), "chunked");
            long long cl = -1;
            if (const std::string* v = res_.headers.get("Content-Length")) util::parseInt(*v, cl);
            contentLength_ = cl;
            if (headOnly_ || res_.status == 204 || res_.status == 304 || (res_.status >= 100 && res_.status < 200)) {
                finish();
                return;
            }
        }
        const std::string body = raw_.substr(bodyStart_);
        if (chunked_) {
            bool complete = false;
            if (!decodeChunked(body, res_.body, complete)) {
                fail();
                return;
            }
            if (complete || closed) finish();
            return;
        }
        if (contentLength_ >= 0) {
            if (body.size() >= static_cast<size_t>(contentLength_)) {
                res_.body = body.substr(0, static_cast<size_t>(contentLength_));
                finish();
            } else if (closed) {
                fail();
            }
            return;
        }
        if (closed) { // sin longitud: el cuerpo termina al cerrar
            res_.body = body;
            finish();
        }
    }

    void fail()
    {
        res_ = HttpClientResponse();
        finish();
    }

    void finish()
    {
        if (finished_) return;
        finished_ = true;
        if (timer_) loop_.cancel(timer_);
        if (sock_ != kInvalidSocket) {
            loop_.unwatch(sock_); // suelta la referencia que guarda el bucle
            net::closeSocket(sock_);
            sock_ = kInvalidSocket;
        }
        // Se avisa en la siguiente vuelta, nunca dentro de start().
        auto done = std::move(done_);
        if (done) {
            auto res = std::make_shared<HttpClientResponse>(std::move(res_));
            loop_.post([done, res] { done(*res); });
        }
    }

    EventLoop& loop_;
    std::function<void(const HttpClientResponse&)> done_;
    socket_t sock_ = kInvalidSocket;
    std::string request_, raw_;
    size_t sent_ = 0, bodyStart_ = 0;
    bool connected_ = false, finished_ = false, headersParsed_ = false, chunked_ = false, headOnly_ = false;
    long long contentLength_ = -1;
    HttpClientResponse res_;
    EventLoop::TimerId timer_ = 0;
};

} // namespace

void httpRequestAsync(EventLoop& loop, const util::Url& url, const std::string& method, const HttpHeaders& headers,
                      const std::string& body, std::function<void(const HttpClientResponse&)> done, uint32_t timeoutMs)
{
    auto req = std::make_shared<AsyncRequest>(loop, std::move(done));
    req->start(url, method, headers, body, timeoutMs);
}

void httpSendAsync(EventLoop& loop, const util::Url& url, const std::string& method, const HttpHeaders& headers,
                   const std::string& body, std::function<void(int status)> done, uint32_t timeoutMs)
{
    httpRequestAsync(
        loop, url, method, headers, body,
        [done](const HttpClientResponse& r) {
            if (done) done(r.status);
        },
        timeoutMs);
}

} // namespace vtv
