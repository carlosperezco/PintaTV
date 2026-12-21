/**
 * @file mpv_player.cpp
 * @brief Reproductor basado en libmpv.
 *
 * Referencia: documentación de la API de libmpv (client.h y render_gl.h).
 */
#include "gui/mpv_player.h"
#include "version.h"

#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <dlfcn.h>
#  include <gdk/gdk.h>
#  ifdef GDK_WINDOWING_WAYLAND
#    include <gdk/gdkwayland.h>
#  endif
#endif

namespace gui {

namespace {

constexpr const char* kTag = "mpv";

enum PropId : uint64_t { kPause = 1, kEof, kVolume, kMute, kVoConfigured, kTitle, kTracks };

const mpv_node* mapGet(const mpv_node* map, const char* key)
{
    if (!map || map->format != MPV_FORMAT_NODE_MAP) return nullptr;
    const mpv_node_list* l = map->u.list;
    for (int i = 0; i < l->num; ++i)
        if (std::strcmp(l->keys[i], key) == 0) return &l->values[i];
    return nullptr;
}

std::string nodeString(const mpv_node* n) { return (n && n->format == MPV_FORMAT_STRING && n->u.string) ? n->u.string : ""; }
long long nodeInt(const mpv_node* n) { return (n && n->format == MPV_FORMAT_INT64) ? n->u.int64 : -1; }
bool nodeFlag(const mpv_node* n) { return n && n->format == MPV_FORMAT_FLAG && n->u.flag != 0; }

/// Devuelve funciones OpenGL para mpv (WGL en Windows; EGL o GLX en Linux).
void* getProcAddress(void*, const char* name)
{
#ifdef _WIN32
    void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
    const auto v = reinterpret_cast<intptr_t>(p);
    if (v == 0 || v == 1 || v == 2 || v == 3 || v == -1) {
        static HMODULE gl = LoadLibraryW(L"opengl32.dll");
        p = gl ? reinterpret_cast<void*>(GetProcAddress(gl, name)) : nullptr;
    }
    return p;
#else
    using EglFn = void* (*)(const char*);
    using GlxFn = void* (*)(const unsigned char*);
    static EglFn egl = nullptr;
    static GlxFn glx = nullptr;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        if (void* h = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_GLOBAL))
            egl = reinterpret_cast<EglFn>(dlsym(h, "eglGetProcAddress"));
        if (void* h = dlopen("libGL.so.1", RTLD_LAZY | RTLD_GLOBAL))
            glx = reinterpret_cast<GlxFn>(dlsym(h, "glXGetProcAddressARB"));
    }
    bool wayland = false;
#  ifdef GDK_WINDOWING_WAYLAND
    wayland = GDK_IS_WAYLAND_DISPLAY(gdk_display_get_default());
#  endif
    if (wayland && egl) return egl(name);
    if (glx) return glx(reinterpret_cast<const unsigned char*>(name));
    return egl ? egl(name) : nullptr;
#endif
}

} // namespace

// =============================================================================
// Inicio y fin
// =============================================================================
MpvPlayer::~MpvPlayer()
{
    if (!mpv_) return;
    mpv_set_wakeup_callback(mpv_, nullptr, nullptr);
    if (render_) {
        mpv_render_context_set_update_callback(render_, nullptr, nullptr);
        mpv_render_context_free(render_);
        render_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (eventsSource_) g_source_remove(eventsSource_);
        if (renderSource_) g_source_remove(renderSource_);
        eventsSource_ = renderSource_ = 0;
        listener_ = nullptr;
    }
    mpv_terminate_destroy(mpv_);
    mpv_ = nullptr;
}

bool MpvPlayer::init(std::string& error)
{
    mpv_ = mpv_create();
    if (!mpv_) {
        error = "mpv_create()";
        return false;
    }
    auto opt = [this](const char* k, const char* v) {
        const int rc = mpv_set_option_string(mpv_, k, v);
        if (rc < 0) vtv::log::debug(kTag, std::string("opción ") + k + "=" + v + ": " + mpv_error_string(rc));
    };
    opt("vo", "libmpv");
    opt("hwdec", "auto-safe");        // decodificación por hardware cuando es fiable
    opt("keep-open", "yes");          // al terminar se queda en el último fotograma
    opt("idle", "yes");
    opt("image-display-duration", "inf");
    opt("input-default-bindings", "no");
    opt("input-vo-keyboard", "no");
    opt("osc", "no");
    opt("load-scripts", "no");
    opt("ytdl", "no");                // sin youtube-dl: solo enlaces directos
    opt("network-timeout", "30");
    opt("volume-max", "100");
    opt("audio-client-name", APP_NAME);

    mpv_request_log_messages(mpv_, "warn");
    const int rc = mpv_initialize(mpv_);
    if (rc < 0) {
        error = std::string("mpv_initialize(): ") + mpv_error_string(rc);
        mpv_destroy(mpv_);
        mpv_ = nullptr;
        return false;
    }
    mpv_observe_property(mpv_, kPause, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, kEof, "eof-reached", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, kVolume, "volume", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, kMute, "mute", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, kVoConfigured, "vo-configured", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, kTitle, "media-title", MPV_FORMAT_STRING);
    mpv_observe_property(mpv_, kTracks, "track-list", MPV_FORMAT_NODE);
    mpv_set_wakeup_callback(mpv_, &MpvPlayer::onWakeup, this);
    vtv::log::info(kTag, std::string("libmpv ") + std::to_string(mpv_client_api_version() >> 16) + "." +
                             std::to_string(mpv_client_api_version() & 0xFFFF));
    return true;
}

void MpvPlayer::attach(GtkWidget* glArea)
{
    glArea_ = glArea;
    g_signal_connect(glArea, "realize", G_CALLBACK(&MpvPlayer::onRealize), this);
    g_signal_connect(glArea, "unrealize", G_CALLBACK(&MpvPlayer::onUnrealize), this);
    g_signal_connect(glArea, "render", G_CALLBACK(&MpvPlayer::onRender), this);
}

// =============================================================================
// OpenGL
// =============================================================================
void MpvPlayer::onRealize(GtkGLArea* area, gpointer data)
{
    auto* self = static_cast<MpvPlayer*>(data);
    gtk_gl_area_make_current(area);
    if (GError* err = gtk_gl_area_get_error(area)) {
        vtv::log::error(kTag, std::string("OpenGL no disponible: ") + err->message);
        self->useOwnWindow();
        return;
    }
    mpv_opengl_init_params glInit{};
    glInit.get_proc_address = &getProcAddress;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    const int rc = mpv_render_context_create(&self->render_, self->mpv_, params);
    if (rc < 0) {
        vtv::log::error(kTag, std::string("mpv_render_context_create(): ") + mpv_error_string(rc));
        self->render_ = nullptr;
        self->useOwnWindow();
        return;
    }
    self->glGetIntegerv_ = reinterpret_cast<GetIntegervFn>(getProcAddress(nullptr, "glGetIntegerv"));
    mpv_render_context_set_update_callback(self->render_, &MpvPlayer::onRenderUpdate, self);
}

void MpvPlayer::onUnrealize(GtkGLArea* area, gpointer data)
{
    auto* self = static_cast<MpvPlayer*>(data);
    if (!self->render_) return;
    gtk_gl_area_make_current(area);
    mpv_render_context_set_update_callback(self->render_, nullptr, nullptr);
    mpv_render_context_free(self->render_);
    self->render_ = nullptr;
}

gboolean MpvPlayer::onRender(GtkGLArea* area, GdkGLContext*, gpointer data)
{
    auto* self = static_cast<MpvPlayer*>(data);
    if (!self->render_) return TRUE;
    int fbo = 0;
    if (self->glGetIntegerv_) self->glGetIntegerv_(0x8CA6 /* GL_FRAMEBUFFER_BINDING */, &fbo);
    const int scale = gtk_widget_get_scale_factor(GTK_WIDGET(area));
    mpv_opengl_fbo target{fbo, gtk_widget_get_allocated_width(GTK_WIDGET(area)) * scale,
                          gtk_widget_get_allocated_height(GTK_WIDGET(area)) * scale, 0};
    int flipY = 1;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &target},
        {MPV_RENDER_PARAM_FLIP_Y, &flipY},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    mpv_render_context_render(self->render_, params);
    return TRUE;
}

void MpvPlayer::useOwnWindow()
{
    // Alternativa sin OpenGL en GTK: mpv dibuja en su propia ventana.
    vtv::log::warn(kTag, "Se usará una ventana propia de mpv para el vídeo");
    mpv_set_property_string(mpv_, "force-window", "no");
    mpv_set_property_string(mpv_, "vo", "gpu,direct3d,x11,");
}

void MpvPlayer::onRenderUpdate(void* ctx)
{
    auto* self = static_cast<MpvPlayer*>(ctx);
    std::lock_guard<std::mutex> lock(self->mutex_);
    if (!self->renderSource_) self->renderSource_ = g_idle_add(&MpvPlayer::queueRenderIdle, self);
}

gboolean MpvPlayer::queueRenderIdle(gpointer data)
{
    auto* self = static_cast<MpvPlayer*>(data);
    {
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->renderSource_ = 0;
    }
    if (self->glArea_) gtk_gl_area_queue_render(GTK_GL_AREA(self->glArea_));
    return G_SOURCE_REMOVE;
}

// =============================================================================
// Eventos de mpv
// =============================================================================
void MpvPlayer::onWakeup(void* ctx)
{
    auto* self = static_cast<MpvPlayer*>(ctx);
    std::lock_guard<std::mutex> lock(self->mutex_);
    if (!self->eventsSource_) self->eventsSource_ = g_idle_add(&MpvPlayer::processEventsIdle, self);
}

gboolean MpvPlayer::processEventsIdle(gpointer data)
{
    auto* self = static_cast<MpvPlayer*>(data);
    {
        std::lock_guard<std::mutex> lock(self->mutex_);
        self->eventsSource_ = 0;
    }
    self->processEvents();
    return G_SOURCE_REMOVE;
}

void MpvPlayer::processEvents()
{
    while (mpv_) {
        mpv_event* ev = mpv_wait_event(mpv_, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        handleEvent(ev);
    }
}

void MpvPlayer::handleEvent(mpv_event* ev)
{
    using vtv::PlayState;
    switch (ev->event_id) {
    case MPV_EVENT_LOG_MESSAGE: {
        auto* m = static_cast<mpv_event_log_message*>(ev->data);
        vtv::log::warn(kTag, std::string(m->prefix) + ": " + std::string(vtv::util::trim(m->text)));
        break;
    }
    case MPV_EVENT_START_FILE:
        expectingStart_ = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            error_.clear();
        }
        setState(PlayState::Loading);
        break;
    case MPV_EVENT_FILE_LOADED: {
        // Subtítulos externos: el primero se selecciona (si se envían, es para verlos).
        std::vector<std::string> subs;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            subs.swap(pendingSubs_);
        }
        for (size_t i = 0; i < subs.size(); ++i) {
            const char* cmd[] = {"sub-add", subs[i].c_str(), i == 0 ? "select" : "auto", nullptr};
            mpv_command_async(mpv_, 0, cmd);
        }
        setState(paused_ ? PlayState::Paused : PlayState::Playing);
        break;
    }
    case MPV_EVENT_END_FILE: {
        auto* e = static_cast<mpv_event_end_file*>(ev->data);
        if (e->reason == MPV_END_FILE_REASON_ERROR) {
            setState(PlayState::Error, mpv_error_string(e->error));
        } else if (e->reason == MPV_END_FILE_REASON_EOF) {
            setState(PlayState::Ended);
        } else if (!expectingStart_) { // si se está cargando otro contenido, no es una parada
            setState(PlayState::Stopped);
        }
        break;
    }
    case MPV_EVENT_PROPERTY_CHANGE: {
        auto* p = static_cast<mpv_event_property*>(ev->data);
        if (!p->data) break;
        const PlayState st = state();
        switch (ev->reply_userdata) {
        case kPause:
            paused_ = *static_cast<int*>(p->data) != 0;
            if (st == PlayState::Playing || st == PlayState::Paused || st == PlayState::Ended) {
                if (!paused_) setState(PlayState::Playing);
                else if (st != PlayState::Ended) setState(PlayState::Paused);
            }
            break;
        case kEof:
            if (*static_cast<int*>(p->data) && (st == PlayState::Playing || st == PlayState::Paused))
                setState(PlayState::Ended);
            break;
        case kVolume:
            volume_ = std::clamp(static_cast<int>(*static_cast<double*>(p->data) + 0.5), 0, 100);
            notifyVolume();
            break;
        case kMute:
            muted_ = *static_cast<int*>(p->data) != 0;
            notifyVolume();
            break;
        case kVoConfigured:
            hasVideo_ = *static_cast<int*>(p->data) != 0;
            if (stateCb_) stateCb_();
            break;
        case kTracks:
            if (p->format == MPV_FORMAT_NODE) updateTracks(static_cast<const mpv_node*>(p->data));
            break;
        case kTitle: {
            const char* t = *static_cast<char**>(p->data);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                title_ = t ? t : "";
            }
            if (stateCb_) stateCb_();
            break;
        }
        default: break;
        }
        break;
    }
    default: break;
    }
}

void MpvPlayer::setState(vtv::PlayState s, const std::string& error)
{
    if (state() == s && error.empty()) return;
    state_ = static_cast<int>(s);
    if (s == vtv::PlayState::Error) vtv::log::warn(kTag, "Error de reproducción: " + error);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!error.empty()) error_ = error;
        if (listener_) listener_->onPlayerStateChanged(s, error);
    }
    if (stateCb_) stateCb_();
}

void MpvPlayer::updateTracks(const mpv_node* list)
{
    std::vector<vtv::TrackInfo> out;
    if (list && list->format == MPV_FORMAT_NODE_ARRAY) {
        for (int i = 0; i < list->u.list->num; ++i) {
            const mpv_node* t = &list->u.list->values[i];
            const std::string type = nodeString(mapGet(t, "type"));
            if (type != "audio" && type != "sub") continue;
            vtv::TrackInfo ti;
            ti.type = type == "audio" ? vtv::TrackInfo::Type::Audio : vtv::TrackInfo::Type::Subtitle;
            ti.id = static_cast<int>(nodeInt(mapGet(t, "id")));
            ti.lang = nodeString(mapGet(t, "lang"));
            ti.title = nodeString(mapGet(t, "title"));
            ti.codec = nodeString(mapGet(t, "codec"));
            ti.selected = nodeFlag(mapGet(t, "selected"));
            ti.external = nodeFlag(mapGet(t, "external"));
            out.push_back(std::move(ti));
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    tracks_ = std::move(out);
    if (listener_) listener_->onPlayerTracksChanged();
}

std::vector<vtv::TrackInfo> MpvPlayer::tracks() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return tracks_;
}

void MpvPlayer::selectTrack(vtv::TrackInfo::Type type, int id)
{
    if (!mpv_) return;
    const char* prop = type == vtv::TrackInfo::Type::Audio ? "aid" : "sid";
    const std::string value = id < 0 ? "no" : std::to_string(id);
    mpv_set_property_string(mpv_, prop, value.c_str());
}

void MpvPlayer::cycleAudio()
{
    if (mpv_) mpv_command_string(mpv_, "cycle audio");
}

void MpvPlayer::cycleSubtitle()
{
    if (mpv_) mpv_command_string(mpv_, "cycle sub");
}

void MpvPlayer::notifyVolume()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (listener_) listener_->onPlayerVolumeChanged(volume_, muted_);
}

// =============================================================================
// Órdenes
// =============================================================================
void MpvPlayer::setListener(vtv::IPlayerListener* listener)
{
    std::lock_guard<std::mutex> lock(mutex_);
    listener_ = listener;
}

std::string MpvPlayer::mediaTitle() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return title_;
}

std::string MpvPlayer::lastError() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

void MpvPlayer::load(const vtv::MediaInfo& media, bool autoplay)
{
    if (!mpv_) return;
    expectingStart_ = state() != vtv::PlayState::Idle && state() != vtv::PlayState::Stopped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pendingSubs_ = media.subtitles;
        tracks_.clear();
    }
    mpv_set_property_string(mpv_, "force-media-title", media.title.c_str());
    int pause = autoplay ? 0 : 1;
    mpv_set_property(mpv_, "pause", MPV_FORMAT_FLAG, &pause);
    const char* cmd[] = {"loadfile", media.uri.c_str(), "replace", nullptr};
    mpv_command_async(mpv_, 0, cmd);
}

void MpvPlayer::play()
{
    if (!mpv_) return;
    int v = 0;
    mpv_set_property(mpv_, "pause", MPV_FORMAT_FLAG, &v);
}

void MpvPlayer::pause()
{
    if (!mpv_) return;
    int v = 1;
    mpv_set_property(mpv_, "pause", MPV_FORMAT_FLAG, &v);
}

void MpvPlayer::stop()
{
    if (!mpv_) return;
    const char* cmd[] = {"stop", nullptr};
    mpv_command_async(mpv_, 0, cmd);
}

void MpvPlayer::seek(double seconds)
{
    if (!mpv_) return;
    const std::string t = vtv::util::formatDouble(seconds < 0 ? 0 : seconds, 3);
    const char* cmd[] = {"seek", t.c_str(), "absolute", nullptr};
    mpv_command_async(mpv_, 0, cmd);
}

void MpvPlayer::setVolume(int volume)
{
    if (!mpv_) return;
    double v = std::clamp(volume, 0, 100);
    mpv_set_property(mpv_, "volume", MPV_FORMAT_DOUBLE, &v);
}

void MpvPlayer::setMute(bool muted)
{
    if (!mpv_) return;
    int v = muted ? 1 : 0;
    mpv_set_property(mpv_, "mute", MPV_FORMAT_FLAG, &v);
}

double MpvPlayer::position() const
{
    double v = 0;
    if (!mpv_ || mpv_get_property(mpv_, "time-pos", MPV_FORMAT_DOUBLE, &v) < 0) return 0;
    return v < 0 ? 0 : v;
}

double MpvPlayer::duration() const
{
    double v = 0;
    if (!mpv_ || mpv_get_property(mpv_, "duration", MPV_FORMAT_DOUBLE, &v) < 0) return 0;
    return v < 0 ? 0 : v;
}

void MpvPlayer::togglePause()
{
    if (mpv_) mpv_command_string(mpv_, "cycle pause");
}

void MpvPlayer::seekRelative(double seconds)
{
    if (!mpv_) return;
    const std::string t = vtv::util::formatDouble(seconds, 3);
    const char* cmd[] = {"seek", t.c_str(), "relative", nullptr};
    mpv_command_async(mpv_, 0, cmd);
}

void MpvPlayer::setSpeed(double speed)
{
    if (!mpv_) return;
    mpv_set_property(mpv_, "speed", MPV_FORMAT_DOUBLE, &speed);
}

void MpvPlayer::setSubtitleScale(double scale)
{
    if (!mpv_) return;
    mpv_set_property(mpv_, "sub-scale", MPV_FORMAT_DOUBLE, &scale);
}

void MpvPlayer::setSubtitleDelay(double seconds)
{
    if (!mpv_) return;
    mpv_set_property(mpv_, "sub-delay", MPV_FORMAT_DOUBLE, &seconds);
}

void MpvPlayer::changeVolume(int delta) { setVolume(volume_ + delta); }

void MpvPlayer::toggleMute()
{
    if (mpv_) mpv_command_string(mpv_, "cycle mute");
}

} // namespace gui
