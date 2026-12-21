/**
 * @file media_session.h
 * @brief Estado común de la reproducción, compartido por todos los receptores.
 *
 * Vive en el hilo del EventLoop. Los receptores (DLNA, control web...) le dan
 * órdenes y se suscriben a sus cambios; ella habla con el IPlayer.
 */
#pragma once

#include "vtvcore/event_loop.h"
#include "vtvcore/player.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace vtv {

/// Temporizador de apagado (solo en memoria).
enum class SleepMode {
    Off,
    AfterCurrent,  ///< Parar al terminar el contenido actual (la cola no avanza).
    Timer          ///< Parar a una hora (SessionState::sleepDeadline).
};

/// Transmisor (PintaCast) que tiene la cola del contenido actual.
struct QueueOwner {
    std::string id;    ///< Identificador aleatorio de la instancia del transmisor.
    std::string name;  ///< Nombre para mostrar.
    std::string url;   ///< ws://ip:puerto/queue
    std::string uri;   ///< Contenido al que se refiere; solo vale mientras se reproduce ese.
};

struct SessionState {
    PlayState state = PlayState::Idle;
    MediaInfo media;            ///< Contenido actual (se conserva tras Stop).
    MediaInfo next;             ///< Siguiente contenido (DLNA SetNextAVTransportURI).
    bool startedSinceLoad = false; ///< Se pidió reproducir desde la última carga.
    std::string source;         ///< Receptor que cargó el contenido ("dlna", "web").
    std::string error;
    int volume = 100;
    bool muted = false;
    std::vector<TrackInfo> tracks;  ///< Pistas de audio y subtítulos del contenido actual.

    // Ajustes de la sesión: no se guardan.
    IPlayer::Capabilities caps;
    double speed = 1.0;
    double subtitleScale = 1.0;
    double subtitleDelay = 0.0;   ///< Vuelve a 0 con cada contenido nuevo.
    SleepMode sleep = SleepMode::Off;
    uint64_t sleepDeadline = 0;   ///< util::nowMs() en que se para (SleepMode::Timer).

    /// Cuántas veces ha terminado un contenido de forma natural. Los transmisores lo usan
    /// para avanzar la cola: un Stop (de quien sea) no lo incrementa.
    uint64_t endedCount = 0;
    QueueOwner owner;
};

class MediaSession : public IPlayerListener {
public:
    using Listener = std::function<void(const SessionState&)>;

    MediaSession(EventLoop& loop, IPlayer& player);
    ~MediaSession() override;
    MediaSession(const MediaSession&) = delete;
    MediaSession& operator=(const MediaSession&) = delete;

    // Órdenes (desde el hilo del bucle).
    void load(const MediaInfo& media, bool autoplay, const std::string& source);
    void setNext(const MediaInfo& media);
    void clear();
    void play();
    void pause();
    void stop();
    void seek(double seconds);
    void setVolume(int volume);
    void setMute(bool muted);
    void selectTrack(TrackInfo::Type type, int id);
    void setSpeed(double speed);            ///< Se limita a 0.25..4.
    void setSubtitleScale(double scale);    ///< Se limita a 0.3..4.
    void setSubtitleDelay(double seconds);  ///< Se limita a ±600 s.
    /// Temporizador de apagado. @p seconds solo para SleepMode::Timer.
    void setSleep(SleepMode mode, double seconds = 0);
    void setQueueOwner(const QueueOwner& owner);
    /// Dueño de la cola del contenido actual (vacío si no hay o es de otro contenido).
    QueueOwner currentOwner() const;

    double position() const { return player_.position(); }
    double duration() const { return player_.duration(); }
    const SessionState& state() const { return state_; }

    int addListener(Listener listener);
    void removeListener(int id);

    // IPlayerListener (cualquier hilo; se reenvía al bucle).
    void onPlayerStateChanged(PlayState state, const std::string& error) override;
    void onPlayerVolumeChanged(int volume, bool muted) override;
    void onPlayerTracksChanged() override;

private:
    void notify();
    void cancelSleepTimer();

    EventLoop& loop_;
    IPlayer& player_;
    SessionState state_;
    std::vector<std::pair<int, Listener>> listeners_;
    int nextListenerId_ = 1;
    EventLoop::TimerId sleepTimer_ = 0;
};

const char* toString(SleepMode m);

} // namespace vtv
