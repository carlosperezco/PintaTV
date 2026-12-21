/**
 * @file event_loop.cpp
 * @brief Implementación del bucle de eventos.
 */
#include "vtvcore/event_loop.h"
#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <chrono>
#include <climits>

namespace vtv {

EventLoop::EventLoop()
{
    // Socket UDP conectado a sí mismo en 127.0.0.1: sirve para despertar a poll()
    // desde otro hilo, igual en Windows y en POSIX.
    socket_t s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kInvalidSocket) {
        log::error("loop", "No se pudo crear el socket de aviso: " + net::errorString(net::lastError()));
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t len = sizeof addr;
    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 ||
        getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0 ||
        ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || !net::setNonBlocking(s)) {
        log::error("loop", "No se pudo preparar el socket de aviso: " + net::errorString(net::lastError()));
        net::closeSocket(s);
        return;
    }
    wake_ = s;
}

EventLoop::~EventLoop() { net::closeSocket(wake_); }

void EventLoop::watch(socket_t s, short events, IoCallback cb)
{
    Watch& w = watches_[s];
    w.events = events;
    w.cb = std::make_shared<IoCallback>(std::move(cb));
}

void EventLoop::setEvents(socket_t s, short events)
{
    auto it = watches_.find(s);
    if (it != watches_.end()) it->second.events = events;
}

void EventLoop::unwatch(socket_t s) { watches_.erase(s); }

EventLoop::TimerId EventLoop::addTimer(uint32_t ms, uint32_t period, Task task)
{
    const TimerId id = nextTimerId_++;
    Timer t;
    t.due = util::nowMs() + ms;
    t.period = period;
    t.task = std::make_shared<Task>(std::move(task));
    timers_.emplace(id, std::move(t));
    return id;
}

EventLoop::TimerId EventLoop::setTimeout(uint32_t ms, Task task) { return addTimer(ms, 0, std::move(task)); }

EventLoop::TimerId EventLoop::setInterval(uint32_t ms, Task task)
{
    return addTimer(ms, ms == 0 ? 1 : ms, std::move(task));
}

void EventLoop::cancel(TimerId id) { timers_.erase(id); }

void EventLoop::post(Task task)
{
    {
        std::lock_guard<std::mutex> lock(postMutex_);
        posted_.push_back(std::move(task));
    }
    wakeup();
}

void EventLoop::stop()
{
    stopRequested_ = true;
    wakeup();
}

bool EventLoop::isLoopThread() const { return std::this_thread::get_id() == loopThread_; }

void EventLoop::wakeup()
{
    if (wake_ == kInvalidSocket) return;
    // Basta con un aviso pendiente: evita llenar el socket si hay muchos post().
    if (wakePending_.exchange(true)) return;
    const char b = 1;
    ::send(wake_, &b, 1, 0);
}

void EventLoop::drainWakeup()
{
    wakePending_ = false;
    char buf[64];
    while (::recv(wake_, buf, sizeof buf, 0) > 0) {
    }
}

int EventLoop::nextTimeout() const
{
    if (timers_.empty()) return -1;
    uint64_t due = UINT64_MAX;
    for (const auto& kv : timers_)
        if (kv.second.due < due) due = kv.second.due;
    const uint64_t now = util::nowMs();
    if (due <= now) return 0;
    const uint64_t d = due - now;
    return d > 60000 ? 60000 : static_cast<int>(d);
}

void EventLoop::runTimers()
{
    if (timers_.empty()) return;
    const uint64_t now = util::nowMs();
    std::vector<TimerId> due;
    for (const auto& kv : timers_)
        if (kv.second.due <= now) due.push_back(kv.first);
    for (TimerId id : due) {
        auto it = timers_.find(id); // pudo cancelarse en una tarea anterior
        if (it == timers_.end()) continue;
        std::shared_ptr<Task> task = it->second.task;
        if (it->second.period) {
            it->second.due = now + it->second.period;
        } else {
            timers_.erase(it);
        }
        (*task)();
    }
}

void EventLoop::runPosted()
{
    std::vector<Task> tasks;
    {
        std::lock_guard<std::mutex> lock(postMutex_);
        tasks.swap(posted_);
    }
    for (auto& t : tasks) t();
}

void EventLoop::run()
{
    loopThread_ = std::this_thread::get_id();
    while (!stopRequested_) {
        pfds_.clear();
        pfds_.push_back(pollfd{wake_, POLLIN, 0});
        for (const auto& kv : watches_)
            if (kv.second.events) pfds_.push_back(pollfd{kv.first, kv.second.events, 0});

        const int n = net::poll(pfds_.data(), pfds_.size(), nextTimeout());
        if (n < 0) {
            const int err = net::lastError();
            if (!net::wouldBlock(err)) {
                log::error("loop", "poll() falló: " + net::errorString(err));
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            continue;
        }
        if (pfds_[0].revents) drainWakeup();
        for (size_t i = 1; i < pfds_.size() && !stopRequested_; ++i) {
            const short re = pfds_[i].revents;
            if (!re) continue;
            auto it = watches_.find(pfds_[i].fd);
            if (it == watches_.end()) continue; // se dejó de vigilar en esta misma vuelta
            std::shared_ptr<IoCallback> cb = it->second.cb;
            (*cb)(re);
        }
        runTimers();
        runPosted();
    }
}

} // namespace vtv
