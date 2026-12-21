/**
 * @file core.h
 * @brief Fachada del núcleo: arranca la red, la sesión y los receptores en un hilo.
 *
 * La aplicación de PC y la de Android solo necesitan esta clase y un IPlayer.
 */
#pragma once

#include "vtvcore/event_loop.h"
#include "vtvcore/http.h"
#include "vtvcore/media_session.h"
#include "vtvcore/player.h"
#include "vtvcore/receiver.h"

#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace vtv {

class Core {
public:
    /// Códigos de error (claves de traducción "error.*").
    enum class Error { None, Network, Port };

    explicit Core(IPlayer& player);
    ~Core();
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;

    bool start(const CoreConfig& config);
    void stop();
    /// stop() + start() con otra configuración (por ejemplo, otro nombre).
    bool restart(const CoreConfig& config);

    bool running() const { return running_; }
    Error lastError() const { return lastError_; }
    uint16_t httpPort() const;
    const CoreConfig& config() const { return config_; }

    /// Direcciones del control web ("http://192.168.1.10:39520/").
    std::vector<std::string> remoteUrls() const;

    /// Ejecuta una tarea en el hilo del núcleo.
    void post(EventLoop::Task task);

private:
    IPlayer& player_;
    CoreConfig config_;
    std::unique_ptr<EventLoop> loop_;
    std::unique_ptr<HttpServer> http_;
    std::unique_ptr<MediaSession> session_;
    std::unique_ptr<ReceiverContext> ctx_;
    std::vector<std::unique_ptr<IReceiver>> receivers_;
    std::thread thread_;
    bool running_ = false;
    Error lastError_ = Error::None;
};

} // namespace vtv
