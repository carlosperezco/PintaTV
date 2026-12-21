/**
 * @file web_remote.cpp
 * @brief Control remoto desde el navegador: página HTML + WebSocket.
 *
 * Cualquier móvil o PC de la red abre http://<ip>:<puerto>/, pega un enlace
 * directo (mp4, m3u8...) y controla la reproducción.
 *
 * Mensajes del navegador (JSON):
 *   {"cmd":"load","url":"...","title":"..."}   {"cmd":"play"}  {"cmd":"pause"}
 *   {"cmd":"toggle"}  {"cmd":"stop"}  {"cmd":"seek","position":12.5}
 *   {"cmd":"seekBy","delta":-10}  {"cmd":"volume","value":50}  {"cmd":"mute","value":true}
 *   {"cmd":"audio","id":1}  {"cmd":"subtitle","id":-1}
 *   {"cmd":"speed","value":1.25}  {"cmd":"subScale","value":1.2}  {"cmd":"subDelay","value":-0.5}
 *   {"cmd":"sleep","mode":"off|after_current|timer","minutes":30}
 *   {"cmd":"owner","id":"...","name":"...","url":"ws://ip:puerto/queue","uri":"<contenido>"}
 *     (lo envía PintaCast: dónde está la cola del contenido que acaba de enviar)
 *   {"cmd":"owner","clear":true,"id":"..."}   (PintaCast se cierra: retira su anuncio)
 * Mensajes al navegador:
 *   {"type":"status", ...}   {"type":"error","code":"..."}
 */
#include "vtvcore/json.h"
#include "vtvcore/log.h"
#include "vtvcore/receiver.h"
#include "vtvcore/util.h"

#include <algorithm>
#include <vector>

namespace vtv::web {

namespace {
constexpr const char* kTag = "web";

const char* const kFallbackPage =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Remote</title></head>"
    "<body><p>remote.html not found.</p></body></html>";

bool allowedScheme(const std::string& uri)
{
    const std::string s = util::urlScheme(uri);
    return s == "http" || s == "https" || s == "rtsp" || s == "rtmp" || s == "mms";
}

/// Tipo aproximado según la extensión del enlace (solo para mostrarlo bien).
MediaKind guessKind(const std::string& uri)
{
    std::string path = util::toLower(uri);
    const size_t q = path.find_first_of("?#");
    if (q != std::string::npos) path.resize(q);
    const size_t dot = path.rfind('.');
    if (dot == std::string::npos) return MediaKind::Unknown;
    const std::string ext = path.substr(dot + 1);
    static const char* const audio[] = {"mp3", "m4a", "aac", "flac", "wav", "ogg", "opus", "wma"};
    static const char* const image[] = {"jpg", "jpeg", "png", "gif", "bmp", "webp"};
    for (const char* e : audio)
        if (ext == e) return MediaKind::Audio;
    for (const char* e : image)
        if (ext == e) return MediaKind::Image;
    return MediaKind::Video;
}
} // namespace

class WebRemote : public IReceiver {
public:
    explicit WebRemote(ReceiverContext& ctx) : ctx_(ctx) {}

    bool start() override
    {
        const auto file = util::u8path(ctx_.config.webRoot) / "remote.html";
        if (!util::readFile(file, page_)) {
            log::warn(kTag, "No se encontró " + util::pathToUtf8(file));
            page_ = kFallbackPage;
        }
        auto& http = ctx_.http;
        auto pageHandler = [this](const HttpRequest&) {
            HttpResponse r = HttpResponse::make(200, page_, "text/html; charset=utf-8");
            r.headers.set("Cache-Control", "no-cache");
            return r;
        };
        http.route("GET", "/", pageHandler);
        http.route("GET", "/index.html", pageHandler);
        http.route("GET", "/api/status", [this](const HttpRequest&) {
            return HttpResponse::make(200, statusJson(), "application/json");
        });

        WebSocketHandlers h;
        h.onOpen = [this](const WebSocketPtr& c) {
            clients_.push_back(c);
            log::info(kTag, "Control web conectado: " + c->peerAddress());
            c->sendText(statusJson());
        };
        h.onMessage = [this](const WebSocketPtr& c, const std::string& msg) { onMessage(c, msg); };
        h.onClose = [this](const WebSocketPtr& c) {
            clients_.erase(std::remove(clients_.begin(), clients_.end(), c), clients_.end());
        };
        http.websocket("/ws", std::move(h));

        listenerId_ = ctx_.session.addListener([this](const SessionState&) { broadcast(); });
        tick_ = ctx_.loop.setInterval(1000, [this] {
            if (!clients_.empty() && ctx_.session.state().state == PlayState::Playing) broadcast();
        });
        return true;
    }

    void stop() override
    {
        if (listenerId_) ctx_.session.removeListener(listenerId_);
        listenerId_ = 0;
        if (tick_) ctx_.loop.cancel(tick_);
        tick_ = 0;
        clients_.clear();
    }

private:
    std::string statusJson() const
    {
        const SessionState& s = ctx_.session.state();
        const bool has = !s.media.uri.empty();
        JsonWriter w;
        w.beginObject();
        w.key("type").value("status");
        w.key("protocol").value(1);
        w.key("name").value(ctx_.config.friendlyName);
        w.key("state").value(toString(s.state));
        w.key("title").value(s.media.title);
        w.key("uri").value(s.media.uri);
        w.key("source").value(s.source);
        w.key("position").value(has ? ctx_.session.position() : 0.0, 2);
        w.key("duration").value(has ? ctx_.session.duration() : 0.0, 2);
        w.key("volume").value(s.volume);
        w.key("muted").value(s.muted);
        w.key("error").value(s.error);
        w.key("ended").value(static_cast<long long>(s.endedCount));
        w.key("speed").value(s.speed, 2);
        w.key("subScale").value(s.subtitleScale, 2);
        w.key("subDelay").value(s.subtitleDelay, 2);
        w.key("caps").beginObject();
        w.key("speed").value(s.caps.speed);
        w.key("subScale").value(s.caps.subtitleScale);
        w.key("subDelay").value(s.caps.subtitleDelay);
        w.endObject();
        w.key("sleep").beginObject();
        w.key("mode").value(toString(s.sleep));
        long long remaining = 0;
        if (s.sleep == SleepMode::Timer && s.sleepDeadline > util::nowMs())
            remaining = static_cast<long long>((s.sleepDeadline - util::nowMs() + 999) / 1000);
        w.key("remaining").value(remaining);
        w.endObject();
        const QueueOwner owner = ctx_.session.currentOwner();
        if (!owner.url.empty()) {
            w.key("queue").beginObject();
            w.key("id").value(owner.id);
            w.key("name").value(owner.name);
            w.key("url").value(owner.url);
            w.endObject();
        }
        w.key("tracks").beginArray();
        for (const auto& t : s.tracks) {
            w.beginObject();
            w.key("type").value(toString(t.type));
            w.key("id").value(t.id);
            w.key("lang").value(t.lang);
            w.key("title").value(t.title);
            w.key("codec").value(t.codec);
            w.key("label").value(trackLabel(t));
            w.key("selected").value(t.selected);
            w.key("external").value(t.external);
            w.endObject();
        }
        w.endArray();
        w.endObject();
        return w.str();
    }

    void broadcast()
    {
        if (clients_.empty()) return;
        const std::string j = statusJson();
        const auto copy = clients_;
        for (const auto& c : copy) c->sendText(j);
    }

    static void sendError(const WebSocketPtr& c, const char* code)
    {
        c->sendText(std::string("{\"type\":\"error\",\"code\":\"") + code + "\"}");
    }

    void onMessage(const WebSocketPtr& c, const std::string& msg)
    {
        JsonObject o;
        if (!parseJsonObject(msg, o)) {
            sendError(c, "bad_message");
            return;
        }
        const std::string cmd = jsonString(o, "cmd");
        auto& session = ctx_.session;
        const SessionState& st = session.state();

        if (cmd == "load") {
            const std::string url(util::trim(jsonString(o, "url")));
            if (url.empty() || !allowedScheme(url)) {
                sendError(c, "invalid_url");
                return;
            }
            MediaInfo m;
            m.uri = url;
            m.title = jsonString(o, "title");
            m.kind = guessKind(url);
            auto it = o.find("subtitles"); // lista opcional de URL de subtítulos externos
            if (it != o.end() && it->second.isArray())
                for (const auto& v : it->second.items)
                    if (v.type == JsonValue::Type::String && allowedScheme(v.string)) m.subtitles.push_back(v.string);
            session.load(m, true, "web");
        } else if (cmd == "play") {
            session.play();
        } else if (cmd == "pause") {
            session.pause();
        } else if (cmd == "toggle") {
            // Mientras carga después de pedir reproducir, el botón debe pausar (no volver a reproducir).
            const bool playing = st.state == PlayState::Playing || (st.state == PlayState::Loading && st.startedSinceLoad);
            if (playing) session.pause();
            else session.play();
        } else if (cmd == "stop") {
            session.stop();
        } else if (cmd == "seek") {
            session.seek(jsonNumber(o, "position", 0));
        } else if (cmd == "seekBy") {
            const double p = session.position() + jsonNumber(o, "delta", 0);
            session.seek(p < 0 ? 0 : p);
        } else if (cmd == "volume") {
            session.setVolume(static_cast<int>(jsonNumber(o, "value", st.volume)));
        } else if (cmd == "mute") {
            session.setMute(jsonBool(o, "value", !st.muted));
        } else if (cmd == "audio") {
            session.selectTrack(TrackInfo::Type::Audio, static_cast<int>(jsonNumber(o, "id", 0)));
        } else if (cmd == "subtitle") {
            session.selectTrack(TrackInfo::Type::Subtitle, static_cast<int>(jsonNumber(o, "id", -1)));
        } else if (cmd == "speed") {
            session.setSpeed(jsonNumber(o, "value", 1.0));
        } else if (cmd == "subScale") {
            session.setSubtitleScale(jsonNumber(o, "value", 1.0));
        } else if (cmd == "subDelay") {
            session.setSubtitleDelay(jsonNumber(o, "value", 0.0));
        } else if (cmd == "sleep") {
            const std::string mode = jsonString(o, "mode");
            if (mode == "after_current") session.setSleep(SleepMode::AfterCurrent);
            else if (mode == "timer") session.setSleep(SleepMode::Timer, jsonNumber(o, "minutes", 0) * 60.0);
            else session.setSleep(SleepMode::Off);
        } else if (cmd == "owner" && jsonBool(o, "clear", false)) {
            // El transmisor se cierra: retira su anuncio (solo si sigue siendo suyo).
            if (st.owner.id == jsonString(o, "id")) session.setQueueOwner(QueueOwner());
        } else if (cmd == "owner") {
            QueueOwner q;
            q.id = jsonString(o, "id");
            q.name = jsonString(o, "name");
            q.url = jsonString(o, "url");
            q.uri = jsonString(o, "uri");
            const std::string scheme = util::urlScheme(q.url);
            if ((scheme != "ws" && scheme != "wss") || q.uri.empty() || q.name.size() > 200) {
                sendError(c, "bad_message");
                return;
            }
            session.setQueueOwner(q);
        } else if (cmd == "status") {
            c->sendText(statusJson());
        } else {
            sendError(c, "unknown_command");
        }
    }

    ReceiverContext& ctx_;
    std::string page_;
    std::vector<WebSocketPtr> clients_;
    int listenerId_ = 0;
    EventLoop::TimerId tick_ = 0;
};

VTV_REGISTER_RECEIVER(WebRemote, "web", "Control remoto web (HTTP + WebSocket)");

} // namespace vtv::web
