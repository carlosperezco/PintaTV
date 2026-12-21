/**
 * @file event_loop.h
 * @brief Bucle de eventos de un solo hilo basado en poll().
 *
 * Toda la red del núcleo corre en un único hilo: no hay un hilo por conexión
 * ni cerrojos en el camino de los datos. Otros hilos se comunican con el bucle
 * mediante post(), que es seguro entre hilos.
 */
#pragma once

#include "vtvcore/net.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace vtv {

class EventLoop {
public:
    using IoCallback = std::function<void(short revents)>;
    using Task = std::function<void()>;
    using TimerId = uint64_t;

    EventLoop();
    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    /// false si no se pudo crear el socket interno de aviso.
    bool ok() const { return wake_ != kInvalidSocket; }

    /// Vigila un socket (POLLIN/POLLOUT). Sustituye una vigilancia anterior.
    void watch(socket_t s, short events, IoCallback cb);
    /// Cambia los eventos vigilados de un socket.
    void setEvents(socket_t s, short events);
    /// Deja de vigilar un socket (no lo cierra).
    void unwatch(socket_t s);

    /// Ejecuta @p task una vez tras @p ms milisegundos.
    TimerId setTimeout(uint32_t ms, Task task);
    /// Ejecuta @p task cada @p ms milisegundos.
    TimerId setInterval(uint32_t ms, Task task);
    void cancel(TimerId id);

    /// Encola una tarea para el hilo del bucle. Seguro entre hilos.
    void post(Task task);

    /// Ejecuta el bucle hasta stop().
    void run();
    /// Pide la parada. Seguro entre hilos.
    void stop();

    bool isLoopThread() const;

private:
    struct Watch {
        short events = 0;
        std::shared_ptr<IoCallback> cb;
    };
    struct Timer {
        uint64_t due = 0;
        uint32_t period = 0;
        std::shared_ptr<Task> task;
    };

    void wakeup();
    void drainWakeup();
    int nextTimeout() const;
    void runTimers();
    void runPosted();
    TimerId addTimer(uint32_t ms, uint32_t period, Task task);

    std::unordered_map<socket_t, Watch> watches_;
    std::map<TimerId, Timer> timers_;
    TimerId nextTimerId_ = 1;

    std::mutex postMutex_;
    std::vector<Task> posted_;

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> wakePending_{false};
    std::thread::id loopThread_;
    socket_t wake_ = kInvalidSocket;
    std::vector<pollfd> pfds_;
};

} // namespace vtv
