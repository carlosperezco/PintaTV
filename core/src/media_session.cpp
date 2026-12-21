/**
 * @file media_session.cpp
 * @brief Estado común de la reproducción.
 */
#include "vtvcore/media_session.h"
#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <algorithm>

namespace vtv {

MediaSession::MediaSession(EventLoop& loop, IPlayer& player) : loop_(loop), player_(player)
{
    state_.state = player_.state();
    state_.volume = player_.volume();
    state_.muted = player_.muted();
    state_.caps = player_.capabilities();
    player_.setListener(this);
}

MediaSession::~MediaSession()
{
    cancelSleepTimer();
    player_.setListener(nullptr);
}

const char* toString(SleepMode m)
{
    switch (m) {
    case SleepMode::AfterCurrent: return "after_current";
    case SleepMode::Timer: return "timer";
    default: return "off";
    }
}

void MediaSession::load(const MediaInfo& media, bool autoplay, const std::string& source)
{
    state_.media = media;
    state_.next = MediaInfo();
    state_.tracks.clear();
    state_.owner = QueueOwner();   // el transmisor que envía lo vuelve a anunciar después de cargar
    state_.source = source;
    state_.error.clear();
    state_.startedSinceLoad = autoplay;
    // Estado provisional hasta que el reproductor avise: si llega un Play antes,
    // no debe interpretarse como "no hay nada abierto" (provocaría una segunda carga).
    state_.state = PlayState::Loading;
    if (state_.subtitleDelay != 0.0) {
        state_.subtitleDelay = 0.0;
        player_.setSubtitleDelay(0.0);
    }
    log::info("session", "[" + source + "] " + (media.title.empty() ? media.uri : media.title + " <" + media.uri + ">"));
    player_.load(media, autoplay);
    notify();
}

void MediaSession::setNext(const MediaInfo& media)
{
    state_.next = media;
    notify();
}

void MediaSession::clear()
{
    player_.stop();
    state_.media = MediaInfo();
    state_.next = MediaInfo();
    state_.startedSinceLoad = false;
    state_.error.clear();
    notify();
}

void MediaSession::play()
{
    state_.startedSinceLoad = true;
    switch (state_.state) {
    case PlayState::Idle:
    case PlayState::Stopped:
    case PlayState::Error:
        // El contenido ya no está abierto: se vuelve a cargar.
        if (!state_.media.uri.empty()) {
            state_.error.clear();
            player_.load(state_.media, true);
        }
        break;
    case PlayState::Ended:
        player_.seek(0);
        player_.play();
        break;
    default:
        player_.play();
        break;
    }
    notify();
}

void MediaSession::pause() { player_.pause(); }

void MediaSession::stop() { player_.stop(); }

void MediaSession::seek(double seconds) { player_.seek(seconds < 0 ? 0 : seconds); }

void MediaSession::setVolume(int volume) { player_.setVolume(std::clamp(volume, 0, 100)); }

void MediaSession::setMute(bool muted) { player_.setMute(muted); }

void MediaSession::selectTrack(TrackInfo::Type type, int id) { player_.selectTrack(type, id); }

void MediaSession::setSpeed(double speed)
{
    if (!state_.caps.speed) return;
    state_.speed = std::clamp(speed, 0.25, 4.0);
    player_.setSpeed(state_.speed);
    notify();
}

void MediaSession::setSubtitleScale(double scale)
{
    if (!state_.caps.subtitleScale) return;
    state_.subtitleScale = std::clamp(scale, 0.3, 4.0);
    player_.setSubtitleScale(state_.subtitleScale);
    notify();
}

void MediaSession::setSubtitleDelay(double seconds)
{
    if (!state_.caps.subtitleDelay) return;
    state_.subtitleDelay = std::clamp(seconds, -600.0, 600.0);
    player_.setSubtitleDelay(state_.subtitleDelay);
    notify();
}

void MediaSession::cancelSleepTimer()
{
    if (sleepTimer_) loop_.cancel(sleepTimer_);
    sleepTimer_ = 0;
}

void MediaSession::setSleep(SleepMode mode, double seconds)
{
    cancelSleepTimer();
    state_.sleep = mode;
    state_.sleepDeadline = 0;
    if (mode == SleepMode::Timer) {
        if (seconds < 1) {
            state_.sleep = SleepMode::Off;
        } else {
            const uint32_t ms = static_cast<uint32_t>(std::min(seconds, 24.0 * 3600) * 1000);
            state_.sleepDeadline = util::nowMs() + ms;
            sleepTimer_ = loop_.setTimeout(ms, [this] {
                sleepTimer_ = 0;
                log::info("session", "Temporizador de apagado: parar");
                state_.sleep = SleepMode::Off;
                state_.sleepDeadline = 0;
                player_.stop();
                notify();
            });
        }
    }
    log::info("session", std::string("Temporizador de apagado: ") + toString(state_.sleep));
    notify();
}

void MediaSession::setQueueOwner(const QueueOwner& owner)
{
    state_.owner = owner;
    notify();
}

QueueOwner MediaSession::currentOwner() const
{
    if (state_.owner.url.empty() || state_.media.uri.empty() || state_.owner.uri != state_.media.uri) return {};
    return state_.owner;
}

int MediaSession::addListener(Listener listener)
{
    const int id = nextListenerId_++;
    listeners_.emplace_back(id, std::move(listener));
    return id;
}

void MediaSession::removeListener(int id)
{
    listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(),
                                    [id](const auto& p) { return p.first == id; }),
                     listeners_.end());
}

void MediaSession::notify()
{
    const auto copy = listeners_; // un oyente puede quitarse dentro de la llamada
    for (const auto& l : copy) l.second(state_);
}

void MediaSession::onPlayerStateChanged(PlayState s, const std::string& error)
{
    loop_.post([this, s, error] {
        if (s == PlayState::Ended && state_.state != PlayState::Ended) {
            if (state_.sleep == SleepMode::AfterCurrent) {
                // Temporizador "al terminar este": se trata como un Stop (la cola no avanza).
                log::info("session", "Temporizador de apagado: fin del contenido, parar");
                state_.sleep = SleepMode::Off;
                state_.state = PlayState::Stopped;
                state_.next = MediaInfo();
                notify();
                return;
            }
            ++state_.endedCount;
        }
        state_.state = s;
        if (s == PlayState::Error) state_.error = error;
        if (s == PlayState::Ended && !state_.next.uri.empty()) {
            const MediaInfo next = state_.next;
            load(next, true, state_.source);
            return;
        }
        notify();
    });
}

void MediaSession::onPlayerTracksChanged()
{
    loop_.post([this] {
        state_.tracks = player_.tracks();
        notify();
    });
}

void MediaSession::onPlayerVolumeChanged(int volume, bool muted)
{
    loop_.post([this, volume, muted] {
        if (state_.volume == volume && state_.muted == muted) return;
        state_.volume = volume;
        state_.muted = muted;
        notify();
    });
}

} // namespace vtv
