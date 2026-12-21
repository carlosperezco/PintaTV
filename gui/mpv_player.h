/**
 * @file mpv_player.h
 * @brief Implementación de vtv::IPlayer con libmpv, dibujando en un GtkGLArea.
 *
 * - Las órdenes (load, play, seek...) llegan desde el hilo del núcleo: la API de
 *   mpv es segura entre hilos.
 * - Los eventos de mpv se procesan en el hilo de GTK (g_idle_add) y se reenvían
 *   al núcleo (IPlayerListener) y a la ventana (callback de estado).
 * - La imagen se dibuja con la API de render de mpv (OpenGL) en el GtkGLArea.
 *   Si no hay OpenGL, mpv abre su propia ventana como alternativa.
 */
#pragma once

#include "vtvcore/player.h"

#include <gtk/gtk.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace gui {

class MpvPlayer : public vtv::IPlayer {
public:
    MpvPlayer() = default;
    ~MpvPlayer() override;
    MpvPlayer(const MpvPlayer&) = delete;
    MpvPlayer& operator=(const MpvPlayer&) = delete;

    /// Crea e inicia mpv. Debe llamarse con LC_NUMERIC = "C".
    bool init(std::string& error);

    /// Conecta el área OpenGL donde se dibuja el vídeo.
    void attach(GtkWidget* glArea);

    /// Función que se llama (en el hilo de GTK) cuando cambia el estado, el título o si hay vídeo.
    void setStateCallback(std::function<void()> cb) { stateCb_ = std::move(cb); }

    // --- Para la interfaz (hilo de GTK) ---
    bool hasVideo() const { return hasVideo_; }
    std::string mediaTitle() const;
    std::string lastError() const;
    void togglePause();
    void seekRelative(double seconds);
    void changeVolume(int delta);
    void toggleMute();
    void cycleAudio();      ///< Siguiente pista de audio (con mensaje en pantalla).
    void cycleSubtitle();   ///< Siguiente subtítulo, incluido "desactivado".

    // --- vtv::IPlayer (cualquier hilo) ---
    void setListener(vtv::IPlayerListener* listener) override;
    void load(const vtv::MediaInfo& media, bool autoplay) override;
    void play() override;
    void pause() override;
    void stop() override;
    void seek(double seconds) override;
    void setVolume(int volume) override;
    void setMute(bool muted) override;
    double position() const override;
    double duration() const override;
    int volume() const override { return volume_; }
    bool muted() const override { return muted_; }
    vtv::PlayState state() const override { return static_cast<vtv::PlayState>(state_.load()); }
    std::vector<vtv::TrackInfo> tracks() const override;
    void selectTrack(vtv::TrackInfo::Type type, int id) override;
    Capabilities capabilities() const override { return {true, true, true}; }
    void setSpeed(double speed) override;
    void setSubtitleScale(double scale) override;
    void setSubtitleDelay(double seconds) override;

private:
    // Callbacks de mpv (otros hilos)
    static void onWakeup(void* ctx);
    static void onRenderUpdate(void* ctx);
    // Callbacks de GTK
    static gboolean processEventsIdle(gpointer data);
    static gboolean queueRenderIdle(gpointer data);
    static void onRealize(GtkGLArea* area, gpointer data);
    static void onUnrealize(GtkGLArea* area, gpointer data);
    static gboolean onRender(GtkGLArea* area, GdkGLContext* ctx, gpointer data);

    void processEvents();
    void handleEvent(mpv_event* ev);
    void setState(vtv::PlayState s, const std::string& error = {});
    void notifyVolume();
    void updateTracks(const mpv_node* list);
    void useOwnWindow();

    using GetIntegervFn = void (*)(unsigned int, int*);

    mpv_handle* mpv_ = nullptr;
    mpv_render_context* render_ = nullptr;
    GtkWidget* glArea_ = nullptr;
    GetIntegervFn glGetIntegerv_ = nullptr;

    mutable std::mutex mutex_;          ///< Protege listener_, title_, error_ y los id de GSource.
    vtv::IPlayerListener* listener_ = nullptr;
    std::string title_, error_;
    std::vector<vtv::TrackInfo> tracks_;
    std::vector<std::string> pendingSubs_;   ///< Subtítulos externos que se añaden al abrir el contenido.
    guint eventsSource_ = 0, renderSource_ = 0;

    std::atomic<int> state_{static_cast<int>(vtv::PlayState::Idle)};
    std::atomic<bool> hasVideo_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> expectingStart_{false};
    std::atomic<int> volume_{100};
    std::atomic<bool> muted_{false};

    std::function<void()> stateCb_;
};

} // namespace gui
