/**
 * @file null_player.h
 * @brief Reproductor simulado (sin imagen ni sonido) para pruebas y el modo --headless.
 */
#pragma once

#include "vtvcore/player.h"

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace vtv {

class NullPlayer : public IPlayer {
public:
    NullPlayer() = default;
    ~NullPlayer() override;
    void setListener(IPlayerListener* listener) override;
    void load(const MediaInfo& media, bool autoplay) override;
    void play() override;
    void pause() override;
    void stop() override;
    void seek(double seconds) override;
    void setVolume(int volume) override;
    void setMute(bool muted) override;
    double position() const override;
    double duration() const override;
    int volume() const override;
    bool muted() const override;
    PlayState state() const override;
    std::vector<TrackInfo> tracks() const override;
    void selectTrack(TrackInfo::Type type, int id) override;
    Capabilities capabilities() const override { return {true, true, true}; }
    void setSpeed(double speed) override;
    void setSubtitleScale(double scale) override;
    void setSubtitleDelay(double seconds) override;

    /// Duración simulada por defecto. Para pruebas, un enlace con "durN" (p. ej. clip_dur6.mp4
    /// o ?dur=6) dura N segundos y al llegar al final pasa a Ended.
    static constexpr double kFakeDuration = 300.0;

private:
    void setStateLocked(PlayState s, std::unique_lock<std::mutex>& lock);
    double positionLocked() const;
    void watchEnd();   ///< Hilo que detecta el final del contenido simulado.

    mutable std::mutex mutex_;
    IPlayerListener* listener_ = nullptr;
    PlayState state_ = PlayState::Idle;
    bool loaded_ = false;
    double basePos_ = 0.0;      ///< Posición al último cambio.
    uint64_t baseTime_ = 0;     ///< Momento del último cambio (ms).
    int volume_ = 100;
    bool muted_ = false;
    std::vector<TrackInfo> tracks_;   ///< Simuladas: 2 audios, 2 subtítulos y los externos.
    double duration_ = kFakeDuration;
    double speed_ = 1.0;
    std::thread watcher_;
    std::condition_variable wake_;
    bool quit_ = false;
};

} // namespace vtv
