/**
 * @file sender.h
 * @brief Núcleo del transmisor: descubre TV (DLNA Media Renderers), sirve archivos
 * locales con rangos y controla la reproducción con una cola.
 *
 * - Compatible con cualquier TV DLNA (SOAP: AVTransport y RenderingControl).
 * - Con PintaTV usa además el canal WebSocket: estado inmediato, pistas de audio y subtítulos,
 *   velocidad, tamaño y retraso de subtítulos y temporizador de apagado.
 * - Cola compartida: el transmisor que envía es el dueño de la cola y la publica en
 *   ws://<ip>:<puerto>/queue; se lo dice a PintaTV, y cualquier otro PintaCast que controle
 *   ese PintaTV ve la cola y la maneja (modo «controlar»).
 * - Grupo («enviar a varios»): otros dispositivos reproducen lo mismo que el elegido y siguen
 *   sus órdenes. Con PintaTV el desfase se corrige ajustando la velocidad (control
 *   proporcional, ±10 % como máximo) o, si es grande, con un salto; con otros TV, solo con
 *   saltos cuando la diferencia pasa de 2 s (informan de la posición al segundo).
 *
 * Todas las funciones públicas son seguras entre hilos: encolan el trabajo en el hilo
 * del núcleo. Los callbacks se llaman en ese hilo; la interfaz debe pasarlos a su propio hilo.
 */
#pragma once

#include "vtvcore/file_source.h"
#include "vtvcore/player.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vtv::sender {

struct DeviceInfo {
    std::string id;            ///< UDN ("uuid:...").
    std::string name;          ///< Nombre visible (friendlyName).
    std::string manufacturer;
    std::string model;
    std::string address;       ///< IP.
    bool pintaTV = false;    ///< Admite el canal ampliado (pistas, estado inmediato).
};

/// Archivo local: por ruta (PC) o por fuente ya abierta (Android: descriptor de archivo).
struct LocalFile {
    std::string name;                     ///< Nombre del archivo (para la URL y el tipo MIME).
    std::filesystem::path path;
    std::shared_ptr<FileSource> source;
    std::string ref;                      ///< Referencia de la plataforma (Android: content://…), para listas.
    bool valid() const { return !path.empty() || source != nullptr; }
};

struct QueueItem {
    std::string title;
    std::string url;                      ///< Enlace remoto (si no hay archivo local).
    LocalFile file;                       ///< Archivo local.
    std::string mime;                     ///< Opcional: se deduce de la extensión.
    std::vector<LocalFile> subtitles;     ///< Subtítulos locales (.srt, .vtt, .ass).
    std::vector<std::string> subtitleUrls;///< Subtítulos remotos.

    int remoteSubtitles = 0;              ///< Cola de otro transmisor: cuántos subtítulos tiene.

    bool isLocal() const { return url.empty() && file.valid(); }
    int subtitleCount() const
    {
        return static_cast<int>(subtitles.size() + subtitleUrls.size()) + remoteSubtitles;
    }
    /// Elemento a partir de una ruta local; busca subtítulos con el mismo nombre.
    static QueueItem fromPath(const std::filesystem::path& path);
    /// Elemento a partir de un enlace.
    static QueueItem fromUrl(const std::string& url, const std::string& title = {});
    /// Vídeos y audios de una carpeta (y sus subcarpetas) en orden natural
    /// ("Episodio 2" antes que "Episodio 10"), cada uno con sus subtítulos.
    static std::vector<QueueItem> fromFolder(const std::filesystem::path& folder);
};

/// Comparación en orden natural (los números se comparan por valor; sin distinguir mayúsculas).
bool naturalLess(const std::string& a, const std::string& b);
/// ¿Es un vídeo o un audio por su extensión?
bool isMediaFile(const std::string& fileName);

/// Listas .m3u / .m3u8: lee entradas (#EXTINF para el título). Las rutas relativas se
/// resuelven desde @p baseDir. Las rutas locales que no existen se omiten.
std::vector<QueueItem> parseM3u(const std::string& text, const std::filesystem::path& baseDir);
/// Escribe la cola como lista .m3u8 (UTF-8): rutas absolutas para archivos locales, enlaces tal cual.
/// Los elementos de la cola de otro transmisor se escriben como enlaces.
std::string toM3u(const std::vector<QueueItem>& items);

/// Quién tiene la cola que se muestra.
struct QueueInfo {
    bool remote = false;       ///< true: es la cola de otro PintaCast (modo «controlar»).
    std::string ownerName;     ///< Nombre del otro PintaCast.
};

/// Temporizador de apagado.
enum class Sleep { Off, AfterCurrent, Timer };

/// Un dispositivo del grupo (ver Sender::setGroup).
struct GroupMember {
    std::string id;
    std::string name;
    bool pintaTV = false;      ///< Sincronía fina (canal PintaTV abierto).
    bool reachable = false;
    std::string state;         ///< Como Status::state.
    bool offsetKnown = false;  ///< Ambos reproducen el mismo contenido y se pudo medir.
    double offset = 0;         ///< Segundos: positivo = va adelantado respecto al elegido.
    bool synced = false;       ///< Desfase dentro de la tolerancia (0,15 s con PintaTV; 2 s sin él).
};

struct Status {
    std::string deviceId;      ///< Dispositivo elegido (vacío si ninguno).
    bool reachable = false;    ///< Responde a las consultas.
    std::string state;         ///< PLAYING, PAUSED_PLAYBACK, STOPPED, TRANSITIONING, NO_MEDIA_PRESENT o vacío.
    double position = 0;
    double duration = 0;
    int volume = -1;           ///< -1 si no se conoce.
    bool muted = false;
    int current = -1;          ///< Elemento de la cola en reproducción (-1: ninguno o contenido ajeno).
    std::vector<TrackInfo> tracks;   ///< Solo con PintaTV.
    IPlayer::Capabilities caps;      ///< Solo con PintaTV: ajustes que admite.
    double speed = 1.0;
    double subtitleScale = 1.0;
    double subtitleDelay = 0.0;
    Sleep sleep = Sleep::Off;
    int sleepRemaining = 0;          ///< Segundos (Sleep::Timer).
    std::string error;         ///< Último error (clave de traducción "error.*"), vacío si no hay.
    std::string errorDetail;
    std::vector<GroupMember> group;  ///< Dispositivos que reproducen lo mismo (vacío: ninguno).
};

class Sender {
public:
    using DevicesCallback = std::function<void(const std::vector<DeviceInfo>&)>;
    using StatusCallback = std::function<void(const Status&)>;
    using QueueCallback = std::function<void(const std::vector<QueueItem>&, int current, const QueueInfo& info)>;

    Sender();
    ~Sender();
    Sender(const Sender&) = delete;
    Sender& operator=(const Sender&) = delete;

    /// Callbacks (antes de start). Se llaman en el hilo del núcleo.
    void setCallbacks(DevicesCallback devices, StatusCallback status, QueueCallback queue);

    /// Arranca el núcleo. @p httpPort: puerto del servidor de archivos (prueba los siguientes si está ocupado).
    bool start(uint16_t httpPort = 39530);
    /// Nombre con el que otros PintaCast ven la cola de este (por defecto "PintaCast (<equipo>)").
    void setName(const std::string& name);
    void stop();
    bool running() const;

    // --- Dispositivos ---
    void refresh();                                ///< Nueva búsqueda en la red.
    void selectDevice(const std::string& id);      ///< Vacío: ninguno.
    /// Grupo: otros dispositivos que reproducen lo mismo que el elegido y siguen sus órdenes
    /// (reproducir, pausa, parar, buscar, siguiente, velocidad, pistas; el volumen no).
    /// Solo con la cola propia (no en modo «controlar»). Vacío: ninguno.
    void setGroup(const std::vector<std::string>& ids);

    // --- Cola ---
    void addToQueue(std::vector<QueueItem> items, bool playNow);
    void removeFromQueue(int index);
    void moveInQueue(int from, int to);
    void clearQueue();
    void playIndex(int index);

    // --- Reproducción ---
    void play();
    void pause();
    void togglePause();
    void stopPlayback();
    void next();
    void previous();
    void seek(double seconds);
    void seekBy(double delta);
    void setVolume(int volume);
    void setMute(bool muted);
    void selectTrack(TrackInfo::Type type, int id);
    // Solo con PintaTV (ver Status::caps). No se guardan.
    void setSpeed(double speed);
    void setSubtitleScale(double scale);
    void setSubtitleDelay(double seconds);
    /// Temporizador de apagado. Con PintaTV lo lleva el receptor; con otros TV, este transmisor
    /// (mientras esté abierto). @p minutes solo para Sleep::Timer.
    void setSleep(Sleep mode, int minutes = 0);

    /// Subtítulos junto a un vídeo: mismo nombre (pelicula.srt) o con idioma (pelicula.es.srt).
    static std::vector<std::filesystem::path> findSubtitles(const std::filesystem::path& video);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vtv::sender
