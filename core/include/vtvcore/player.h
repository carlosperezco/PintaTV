/**
 * @file player.h
 * @brief Interfaz del reproductor. El núcleo no sabe quién reproduce:
 * en PC es mpv, en Android será ExoPlayer (a través de JNI).
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace vtv {

enum class PlayState {
    Idle,     ///< Sin contenido.
    Loading,  ///< Abriendo o almacenando en búfer.
    Playing,
    Paused,
    Stopped,  ///< Detenido por orden; el contenido puede volver a reproducirse.
    Ended,    ///< Llegó al final.
    Error
};

enum class MediaKind { Unknown, Video, Audio, Image };

struct MediaInfo {
    std::string uri;
    std::string title;
    std::string mimeType;
    std::string metadata;   ///< DIDL-Lite original (DLNA), si lo hay.
    MediaKind kind = MediaKind::Unknown;
    std::vector<std::string> subtitles; ///< URL de subtítulos externos (.srt, .vtt, .ass).
};

/// Pista de audio o de subtítulos del contenido actual.
struct TrackInfo {
    enum class Type { Audio, Subtitle };
    Type type = Type::Audio;
    int id = 0;              ///< Identificador del reproductor (estable mientras dure el contenido).
    std::string lang;        ///< Código de idioma ("spa", "en"...), si se conoce.
    std::string title;
    std::string codec;
    bool selected = false;
    bool external = false;   ///< Subtítulo añadido desde un archivo aparte.
};

const char* toString(PlayState s);
const char* toString(TrackInfo::Type t);
/// Texto para mostrar una pista: "Español (spa) · AC3".
std::string trackLabel(const TrackInfo& t);
MediaKind kindFromMime(std::string_view mime);
MediaKind kindFromUpnpClass(std::string_view upnpClass);

/**
 * @brief Recibe los cambios del reproductor. Se puede llamar desde cualquier hilo.
 */
class IPlayerListener {
public:
    virtual ~IPlayerListener() = default;
    virtual void onPlayerStateChanged(PlayState state, const std::string& error) = 0;
    virtual void onPlayerVolumeChanged(int volume, bool muted) = 0;
    /// Cambió la lista de pistas o la seleccionada.
    virtual void onPlayerTracksChanged() {}
};

/**
 * @brief Reproductor. Todas las funciones deben ser seguras entre hilos:
 * el núcleo las llama desde su hilo de red.
 */
class IPlayer {
public:
    virtual ~IPlayer() = default;

    /// Un único oyente (la MediaSession). nullptr para quitarlo.
    virtual void setListener(IPlayerListener* listener) = 0;

    virtual void load(const MediaInfo& media, bool autoplay) = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void stop() = 0;
    virtual void seek(double seconds) = 0;
    virtual void setVolume(int volume) = 0;  ///< 0..100
    virtual void setMute(bool muted) = 0;

    virtual double position() const = 0;     ///< Segundos (0 si no se sabe).
    virtual double duration() const = 0;     ///< Segundos (0 si no se sabe).
    virtual int volume() const = 0;
    virtual bool muted() const = 0;
    virtual PlayState state() const = 0;

    // --- Pistas (opcional: por defecto no hay) ---
    virtual std::vector<TrackInfo> tracks() const { return {}; }
    /// Selecciona una pista. Para subtítulos, id = -1 los desactiva.
    virtual void selectTrack(TrackInfo::Type /*type*/, int /*id*/) {}

    // --- Ajustes de la sesión (opcionales; no se guardan) ---
    /// Lo que admite este reproductor; los controles que no admite no se muestran.
    struct Capabilities {
        bool speed = false;          ///< Velocidad de reproducción.
        bool subtitleScale = false;  ///< Tamaño de los subtítulos.
        bool subtitleDelay = false;  ///< Retraso de los subtítulos.
    };
    virtual Capabilities capabilities() const { return {}; }
    virtual void setSpeed(double /*speed*/) {}              ///< 1.0 = normal.
    virtual void setSubtitleScale(double /*scale*/) {}      ///< 1.0 = normal.
    virtual void setSubtitleDelay(double /*seconds*/) {}    ///< Positivo: los subtítulos salen más tarde.
};

} // namespace vtv
