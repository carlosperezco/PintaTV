/**
 * @file core.cpp
 * @brief Fachada del núcleo.
 */
#include "vtvcore/core.h"
#include "vtvcore/log.h"
#include "vtvcore/net.h"

#include <algorithm>

namespace vtv {

Core::Core(IPlayer& player) : player_(player) {}

Core::~Core() { stop(); }

static std::string osToken()
{
#if defined(_WIN32)
    return "Windows/10.0";
#elif defined(__ANDROID__)
    return "Android/1.0";
#elif defined(__APPLE__)
    return "macOS/1.0";
#else
    return "Linux/1.0";
#endif
}

bool Core::start(const CoreConfig& config)
{
    if (running_) return true;
    config_ = config;
    lastError_ = Error::None;

    loop_ = std::make_unique<EventLoop>();
    if (!loop_->ok()) {
        lastError_ = Error::Network;
        loop_.reset();
        return false;
    }
    http_ = std::make_unique<HttpServer>(*loop_);
    http_->setServerHeader(osToken() + " UPnP/1.0 " + config_.appName + "/" + config_.appVersion);
    if (!http_->listen(config_.httpPort, 10)) {
        log::error("core", "No se pudo abrir ningún puerto a partir de " + std::to_string(config_.httpPort));
        lastError_ = Error::Port;
        http_.reset();
        loop_.reset();
        return false;
    }
    session_ = std::make_unique<MediaSession>(*loop_, player_);
    ctx_ = std::make_unique<ReceiverContext>(ReceiverContext{*loop_, *http_, *session_, config_, http_->port()});

    for (const auto& info : ReceiverRegistry::list()) {
        const auto& off = config_.disabledReceivers;
        if (std::find(off.begin(), off.end(), info.id) != off.end()) continue;
        auto r = info.factory(*ctx_);
        if (r && r->start()) {
            log::info("core", std::string("Receptor activo: ") + info.id + " (" + info.description + ")");
            receivers_.push_back(std::move(r));
        } else {
            log::warn("core", std::string("No se pudo iniciar el receptor ") + info.id);
        }
    }

    thread_ = std::thread([this] { loop_->run(); });
    running_ = true;
    return true;
}

void Core::stop()
{
    if (!running_) return;
    loop_->stop();
    if (thread_.joinable()) thread_.join();
    // Con el bucle detenido, todo ocurre en este hilo.
    for (auto it = receivers_.rbegin(); it != receivers_.rend(); ++it) (*it)->stop();
    receivers_.clear();
    http_->close();
    ctx_.reset();
    session_.reset();
    http_.reset();
    loop_.reset();
    running_ = false;
    log::info("core", "Núcleo detenido");
}

bool Core::restart(const CoreConfig& config)
{
    stop();
    return start(config);
}

uint16_t Core::httpPort() const { return http_ ? http_->port() : 0; }

std::vector<std::string> Core::remoteUrls() const
{
    std::vector<std::string> out;
    const uint16_t port = httpPort();
    if (!port) return out;
    for (const auto& itf : net::listInterfaces(false)) {
        if (!config_.bindAddress.empty() && itf.address != config_.bindAddress) continue;
        const std::string url = "http://" + itf.address + ":" + std::to_string(port) + "/";
        if (std::find(out.begin(), out.end(), url) == out.end()) out.push_back(url);
    }
    return out;
}

void Core::post(EventLoop::Task task)
{
    if (loop_) loop_->post(std::move(task));
}

} // namespace vtv
