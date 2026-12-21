/**
 * @file null_player.cpp
 * @brief Reproductor simulado.
 */
#include "vtvcore/null_player.h"
#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <cctype>

namespace vtv {

namespace {
/// Duración de prueba indicada en el enlace ("dur6", "dur=6"); 0 si no hay.
double testDuration(const std::string& uri)
{
    for (size_t p = uri.find("dur"); p != std::string::npos; p = uri.find("dur", p + 3)) {
        size_t i = p + 3;
        if (i < uri.size() && uri[i] == '=') ++i;
        double v = 0;
        bool any = false;
        while (i < uri.size() && std::isdigit(static_cast<unsigned char>(uri[i]))) {
            v = v * 10 + (uri[i++] - '0');
            any = true;
        }
        if (any && v > 0) return v;
    }
    return 0;
}
} // namespace

NullPlayer::~NullPlayer()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (watcher_.joinable()) watcher_.join();
}

void NullPlayer::watchEnd()
{
    std::unique_lock<std::mutex> lock(mutex_);
    while (!quit_) {
        wake_.wait_for(lock, std::chrono::milliseconds(200));
        if (quit_) break;
        if (loaded_ && state_ == PlayState::Playing && positionLocked() >= duration_) {
            setStateLocked(PlayState::Ended, lock);
            lock.lock();
        }
    }
}

void NullPlayer::setListener(IPlayerListener* listener)
{
    std::lock_guard<std::mutex> lock(mutex_);
    listener_ = listener;
}

double NullPlayer::positionLocked() const
{
    double p = basePos_;
    if (state_ == PlayState::Playing) p += static_cast<double>(util::nowMs() - baseTime_) / 1000.0 * speed_;
    return p > duration_ ? duration_ : p;
}

void NullPlayer::setStateLocked(PlayState s, std::unique_lock<std::mutex>& lock)
{
    basePos_ = positionLocked();
    baseTime_ = util::nowMs();
    state_ = s;
    IPlayerListener* l = listener_;
    lock.unlock();
    log::info("null-player", std::string("estado: ") + toString(s));
    if (l) l->onPlayerStateChanged(s, {});
}

void NullPlayer::load(const MediaInfo& media, bool autoplay)
{
    log::info("null-player", "cargar: " + media.uri + (autoplay ? " (reproducir)" : ""));
    std::unique_lock<std::mutex> lock(mutex_);
    loaded_ = true;
    const double d = testDuration(media.uri);
    duration_ = d > 0 ? d : kFakeDuration;
    if (!watcher_.joinable()) watcher_ = std::thread([this] { watchEnd(); });
    basePos_ = 0;
    baseTime_ = util::nowMs();
    state_ = PlayState::Loading;
    tracks_.clear();
    auto add = [this](TrackInfo::Type t, int id, const char* lang, const char* title, bool sel, bool ext) {
        TrackInfo ti;
        ti.type = t;
        ti.id = id;
        ti.lang = lang;
        ti.title = title;
        ti.selected = sel;
        ti.external = ext;
        tracks_.push_back(ti);
    };
    add(TrackInfo::Type::Audio, 1, "spa", "Castellano", true, false);
    add(TrackInfo::Type::Audio, 2, "eng", "English", false, false);
    add(TrackInfo::Type::Subtitle, 1, "spa", "Forzados", false, false);
    add(TrackInfo::Type::Subtitle, 2, "eng", "English", false, false);
    int sid = 3;
    for (const auto& u : media.subtitles) {
        log::info("null-player", "subtítulo externo: " + u);
        add(TrackInfo::Type::Subtitle, sid, "", "Externo", sid == 3, true);
        ++sid;
    }
    IPlayerListener* l = listener_;
    lock.unlock();
    if (l) {
        l->onPlayerStateChanged(PlayState::Loading, {});
        l->onPlayerTracksChanged();
    }
    lock.lock();
    setStateLocked(autoplay ? PlayState::Playing : PlayState::Paused, lock);
}

void NullPlayer::play()
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (loaded_) setStateLocked(PlayState::Playing, lock);
}

void NullPlayer::pause()
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (loaded_) setStateLocked(PlayState::Paused, lock);
}

void NullPlayer::stop()
{
    std::unique_lock<std::mutex> lock(mutex_);
    loaded_ = false;
    basePos_ = 0;
    setStateLocked(PlayState::Stopped, lock);
}

void NullPlayer::seek(double seconds)
{
    std::lock_guard<std::mutex> lock(mutex_);
    basePos_ = seconds < 0 ? 0 : (seconds > duration_ ? duration_ : seconds);
    baseTime_ = util::nowMs();
    log::info("null-player", "buscar: " + util::formatTime(basePos_));
}

void NullPlayer::setVolume(int volume)
{
    std::unique_lock<std::mutex> lock(mutex_);
    volume_ = volume < 0 ? 0 : (volume > 100 ? 100 : volume);
    const int v = volume_;
    const bool m = muted_;
    IPlayerListener* l = listener_;
    lock.unlock();
    if (l) l->onPlayerVolumeChanged(v, m);
}

void NullPlayer::setMute(bool muted)
{
    std::unique_lock<std::mutex> lock(mutex_);
    muted_ = muted;
    const int v = volume_;
    IPlayerListener* l = listener_;
    lock.unlock();
    if (l) l->onPlayerVolumeChanged(v, muted);
}

double NullPlayer::position() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return loaded_ ? positionLocked() : 0.0;
}

double NullPlayer::duration() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return loaded_ ? duration_ : 0.0;
}

int NullPlayer::volume() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return volume_;
}

bool NullPlayer::muted() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return muted_;
}

std::vector<TrackInfo> NullPlayer::tracks() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return tracks_;
}

void NullPlayer::selectTrack(TrackInfo::Type type, int id)
{
    std::unique_lock<std::mutex> lock(mutex_);
    for (auto& t : tracks_)
        if (t.type == type) t.selected = t.id == id;
    log::info("null-player", std::string("pista ") + toString(type) + " = " + std::to_string(id));
    IPlayerListener* l = listener_;
    lock.unlock();
    if (l) l->onPlayerTracksChanged();
}

void NullPlayer::setSpeed(double speed)
{
    std::lock_guard<std::mutex> lock(mutex_);
    basePos_ = positionLocked();
    baseTime_ = util::nowMs();
    speed_ = speed;
    log::info("null-player", "velocidad: " + util::formatDouble(speed, 2));
}

void NullPlayer::setSubtitleScale(double scale)
{
    log::info("null-player", "tamaño de subtítulos: " + util::formatDouble(scale, 2));
}

void NullPlayer::setSubtitleDelay(double seconds)
{
    log::info("null-player", "retraso de subtítulos: " + util::formatDouble(seconds, 2));
}

PlayState NullPlayer::state() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

} // namespace vtv
