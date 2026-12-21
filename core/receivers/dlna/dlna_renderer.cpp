/**
 * @file dlna_renderer.cpp
 * @brief Receptor UPnP AV / DLNA Media Renderer (DMR).
 *
 * - Descripción del dispositivo y de sus servicios (HTTP GET).
 * - Control SOAP de AVTransport, RenderingControl y ConnectionManager (HTTP POST).
 * - Eventos GENA (SUBSCRIBE/UNSUBSCRIBE y NOTIFY con LastChange).
 * - Anuncio SSDP.
 *
 * Referencias: UPnP Device Architecture 1.0; UPnP AV Architecture y plantillas de
 * servicio AVTransport:1, RenderingControl:1 y ConnectionManager:1.
 */
#include "dlna/scpd.h"
#include "dlna/ssdp.h"

#include "vtvcore/log.h"
#include "vtvcore/receiver.h"
#include "vtvcore/util.h"
#include "vtvcore/xml.h"

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace vtv::dlna {

namespace {

constexpr const char* kTag = "dlna";

// Códigos de error UPnP.
constexpr int kInvalidAction = 401;
constexpr int kInvalidArgs = 402;
constexpr int kActionFailed = 501;
constexpr int kTransitionNotAvailable = 701;
constexpr int kSeekModeNotSupported = 710;
constexpr int kIllegalSeekTarget = 711;
constexpr int kResourceNotFound = 716;
constexpr int kInvalidInstanceId = 718;
constexpr int kInvalidConnectionRef = 706;

const char* errorText(int code)
{
    switch (code) {
    case kInvalidAction: return "Invalid Action";
    case kInvalidArgs: return "Invalid Args";
    case kActionFailed: return "Action Failed";
    case kTransitionNotAvailable: return "Transition not available";
    case kSeekModeNotSupported: return "Seek mode not supported";
    case kIllegalSeekTarget: return "Illegal seek target";
    case kResourceNotFound: return "Resource not found";
    case kInvalidInstanceId: return "Invalid InstanceID";
    case kInvalidConnectionRef: return "Invalid connection reference";
    default: return "Error";
    }
}

using Args = std::map<std::string, std::string>;
using Out = std::vector<std::pair<std::string, std::string>>;

/// Esquemas que se aceptan como contenido (nunca archivos locales).
bool allowedScheme(const std::string& uri)
{
    const std::string s = util::urlScheme(uri);
    return s == "http" || s == "https" || s == "rtsp" || s == "rtmp" || s == "mms";
}

/// Datos útiles de un DIDL-Lite.
void parseDidl(const std::string& didl, MediaInfo& m)
{
    if (didl.empty()) return;
    XmlNode root;
    if (!parseXml(didl, root)) return;
    const XmlNode* item = root.find("item");
    if (!item) return;
    m.title = item->childText("title");
    const std::string upnpClass = item->childText("class");
    m.kind = kindFromUpnpClass(upnpClass);
    // El primer <res> es el contenido; otros <res> de tipo subtítulo y los elementos
    // sec:CaptionInfo / sec:CaptionInfoEx (extensión de Samsung) son subtítulos externos.
    bool first = true;
    auto addSub = [&m](const std::string& url) {
        const std::string u(util::trim(url));
        const std::string sch = util::urlScheme(u);
        if ((sch == "http" || sch == "https") &&
            std::find(m.subtitles.begin(), m.subtitles.end(), u) == m.subtitles.end())
            m.subtitles.push_back(u);
    };
    for (const auto& c : item->children) {
        if (c.name == "res") {
            std::string mime;
            if (const std::string* pi = c.attribute("protocolInfo")) {
                const auto parts = util::split(*pi, ':');
                if (parts.size() >= 3) mime = util::toLower(std::string(parts[2]));
            }
            const bool isSub = mime == "text/srt" || mime == "application/x-subrip" || mime == "text/vtt" ||
                               mime == "text/x-ssa" || mime == "text/x-ass" || mime == "smi/caption" ||
                               mime == "text/plain";
            if (first && !isSub) {
                m.mimeType = mime;
                first = false;
            } else if (isSub) {
                addSub(c.text);
            }
        } else if (c.name == "CaptionInfoEx" || c.name == "CaptionInfo") {
            addSub(c.text);
        }
    }
    if (m.kind == MediaKind::Unknown) m.kind = kindFromMime(m.mimeType);
}

/// DIDL-Lite mínimo para contenido que no lo trae (por ejemplo, cargado desde el control web).
std::string buildDidl(const MediaInfo& m)
{
    if (m.uri.empty()) return {};
    const char* cls = "object.item.videoItem";
    if (m.kind == MediaKind::Audio) cls = "object.item.audioItem.musicTrack";
    else if (m.kind == MediaKind::Image) cls = "object.item.imageItem.photo";
    const std::string mime = m.mimeType.empty() ? "*" : m.mimeType;
    return "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
           "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">"
           "<item id=\"0\" parentID=\"-1\" restricted=\"1\"><dc:title>" +
           util::xmlEscape(m.title.empty() ? m.uri : m.title) + "</dc:title><upnp:class>" + cls +
           "</upnp:class><res protocolInfo=\"http-get:*:" + util::xmlEscape(mime) + ":*\">" + util::xmlEscape(m.uri) +
           "</res></item></DIDL-Lite>";
}

} // namespace

// =============================================================================
class DlnaRenderer : public IReceiver {
public:
    explicit DlnaRenderer(ReceiverContext& ctx) : ctx_(ctx) {}

    bool start() override;
    void stop() override;

private:
    enum class Service { AVT, RC, CM };

    struct Subscription {
        std::string sid;
        Service service = Service::AVT;
        util::Url callback;
        uint32_t seq = 0;
        uint64_t expiresMs = 0;
        std::deque<std::string> queue;
        bool sending = false;
    };

    // --- HTTP ---
    HttpResponse deviceDescription(const HttpRequest& req) const;
    HttpResponse control(Service svc, const HttpRequest& req);
    HttpResponse subscribe(Service svc, const HttpRequest& req);
    HttpResponse unsubscribe(const HttpRequest& req);

    // --- SOAP ---
    int actAVT(const std::string& action, const Args& in, Out& out);
    int actRC(const std::string& action, const Args& in, Out& out);
    int actCM(const std::string& action, const Args& in, Out& out);
    static HttpResponse soapOk(const char* serviceType, const std::string& action, const Out& out);
    static HttpResponse soapError(int code);

    // --- Estado ---
    std::string transportState() const;
    std::string transportActions() const;
    std::map<std::string, std::string> avtVars() const;
    std::map<std::string, std::string> rcVars() const;

    // --- GENA ---
    void onSessionChanged();
    void flushEvents();
    std::string lastChangeBody(Service svc, const std::map<std::string, std::string>& vars) const;
    static std::string propertySet(const std::vector<std::pair<std::string, std::string>>& props);
    void sendInitialEvent(const std::string& sid);
    void enqueue(Subscription& s, std::string body);
    void sendNext(const std::string& sid);
    void expireSubscriptions();

    static const char* serviceType(Service s)
    {
        return s == Service::AVT ? kAVTransport : (s == Service::RC ? kRenderingControl : kConnectionManager);
    }

    ReceiverContext& ctx_;
    std::unique_ptr<SsdpServer> ssdp_;
    std::string scpdAvt_, scpdRc_, scpdCm_, sinkInfo_;
    int listenerId_ = 0;
    std::map<std::string, Subscription> subs_;
    std::map<std::string, std::string> lastAvt_, lastRc_;
    EventLoop::TimerId flushTimer_ = 0, expireTimer_ = 0;
};

// =============================================================================
// Arranque y parada
// =============================================================================
bool DlnaRenderer::start()
{
    if (ctx_.config.uuid.empty()) {
        log::error(kTag, "Falta el UUID del dispositivo");
        return false;
    }
    scpdAvt_ = scpdAVTransport();
    scpdRc_ = scpdRenderingControl();
    scpdCm_ = scpdConnectionManager();
    sinkInfo_ = sinkProtocolInfo();

    auto& http = ctx_.http;
    http.route("GET", "/dlna/device.xml", [this](const HttpRequest& r) { return deviceDescription(r); });
    auto xml = [](const std::string& body) {
        return HttpResponse::make(200, body, "text/xml; charset=\"utf-8\"");
    };
    http.route("GET", "/dlna/AVTransport.xml", [this, xml](const HttpRequest&) { return xml(scpdAvt_); });
    http.route("GET", "/dlna/RenderingControl.xml", [this, xml](const HttpRequest&) { return xml(scpdRc_); });
    http.route("GET", "/dlna/ConnectionManager.xml", [this, xml](const HttpRequest&) { return xml(scpdCm_); });

    const std::pair<Service, const char*> services[] = {
        {Service::AVT, "AVTransport"}, {Service::RC, "RenderingControl"}, {Service::CM, "ConnectionManager"}};
    for (const auto& s : services) {
        const Service svc = s.first;
        const std::string base = std::string("/dlna/") + s.second;
        http.route("POST", base + "/control", [this, svc](const HttpRequest& r) { return control(svc, r); });
        http.route("SUBSCRIBE", base + "/event", [this, svc](const HttpRequest& r) { return subscribe(svc, r); });
        http.route("UNSUBSCRIBE", base + "/event", [this](const HttpRequest& r) { return unsubscribe(r); });
    }

    listenerId_ = ctx_.session.addListener([this](const SessionState&) { onSessionChanged(); });
    lastAvt_ = avtVars();
    lastRc_ = rcVars();
    expireTimer_ = ctx_.loop.setInterval(30000, [this] { expireSubscriptions(); });

    SsdpServer::Config sc;
    sc.uuid = ctx_.config.uuid;
    sc.deviceType = kDeviceType;
    sc.serviceTypes = {kAVTransport, kRenderingControl, kConnectionManager};
    sc.locationPath = "/dlna/device.xml";
    sc.httpPort = ctx_.httpPort;
    sc.server = ctx_.http.serverHeader();
    sc.bindAddress = ctx_.config.bindAddress;
    ssdp_ = std::make_unique<SsdpServer>(ctx_.loop, sc);
    if (!ssdp_->start()) {
        // Sin SSDP nadie descubre el dispositivo, pero quien conozca la URL puede usarlo.
        log::error(kTag, "SSDP no disponible: el dispositivo no será visible en la red");
        ssdp_.reset();
    }
    return true;
}

void DlnaRenderer::stop()
{
    if (ssdp_) ssdp_->stop();
    ssdp_.reset();
    if (listenerId_) ctx_.session.removeListener(listenerId_);
    listenerId_ = 0;
    if (flushTimer_) ctx_.loop.cancel(flushTimer_);
    if (expireTimer_) ctx_.loop.cancel(expireTimer_);
    flushTimer_ = expireTimer_ = 0;
    subs_.clear();
}

// =============================================================================
// Descripción del dispositivo
// =============================================================================
HttpResponse DlnaRenderer::deviceDescription(const HttpRequest& req) const
{
    const auto& c = ctx_.config;
    const std::string base = "http://" + req.localAddress + ":" + std::to_string(ctx_.httpPort);
    std::string x;
    x.reserve(2048);
    x += "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
         "<root xmlns=\"urn:schemas-upnp-org:device-1-0\" xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">\n"
         "<specVersion><major>1</major><minor>0</minor></specVersion>\n<device>\n";
    x += "<deviceType>" + std::string(kDeviceType) + "</deviceType>\n";
    x += "<friendlyName>" + util::xmlEscape(c.friendlyName) + "</friendlyName>\n";
    x += "<manufacturer>" + util::xmlEscape(c.manufacturer) + "</manufacturer>\n";
    x += "<manufacturerURL>" + util::xmlEscape(c.manufacturerUrl) + "</manufacturerURL>\n";
    x += "<modelDescription>" + util::xmlEscape(c.appName) + " media renderer</modelDescription>\n";
    x += "<modelName>" + util::xmlEscape(c.appName) + "</modelName>\n";
    x += "<modelNumber>" + util::xmlEscape(c.appVersion) + "</modelNumber>\n";
    x += "<modelURL>" + util::xmlEscape(c.manufacturerUrl) + "</modelURL>\n";
    x += "<serialNumber>" + c.uuid.substr(0, 8) + "</serialNumber>\n";
    x += "<UDN>uuid:" + c.uuid + "</UDN>\n";
    x += "<dlna:X_DLNADOC>DMR-1.50</dlna:X_DLNADOC>\n";
    // Extensión propia: el transmisor de PintaTV reconoce así el receptor y usa el
    // canal WebSocket (pistas de audio y subtítulos). Los demás controladores la ignoran.
    x += "<vtv:X_RemoteControl xmlns:vtv=\"urn:schemas-donatellatech-com:device-1-0\" "
         "vtv:version=\"1\">/ws</vtv:X_RemoteControl>\n";
    x += "<presentationURL>" + base + "/</presentationURL>\n";
    x += "<serviceList>\n";
    const std::pair<const char*, const char*> svcs[] = {{kAVTransport, "AVTransport"},
                                                        {kRenderingControl, "RenderingControl"},
                                                        {kConnectionManager, "ConnectionManager"}};
    for (const auto& s : svcs) {
        const std::string n = s.second;
        x += "<service><serviceType>" + std::string(s.first) + "</serviceType><serviceId>urn:upnp-org:serviceId:" + n +
             "</serviceId><SCPDURL>/dlna/" + n + ".xml</SCPDURL><controlURL>/dlna/" + n +
             "/control</controlURL><eventSubURL>/dlna/" + n + "/event</eventSubURL></service>\n";
    }
    x += "</serviceList>\n</device>\n</root>\n";
    return HttpResponse::make(200, std::move(x), "text/xml; charset=\"utf-8\"");
}

// =============================================================================
// SOAP
// =============================================================================
HttpResponse DlnaRenderer::soapOk(const char* svcType, const std::string& action, const Out& out)
{
    std::string x = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                    "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                    "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:";
    x += action;
    x += "Response xmlns:u=\"";
    x += svcType;
    x += "\">";
    for (const auto& kv : out) {
        x += '<';
        x += kv.first;
        x += '>';
        x += util::xmlEscape(kv.second);
        x += "</";
        x += kv.first;
        x += '>';
    }
    x += "</u:";
    x += action;
    x += "Response></s:Body></s:Envelope>";
    HttpResponse r = HttpResponse::make(200, std::move(x), "text/xml; charset=\"utf-8\"");
    r.headers.set("EXT", "");
    return r;
}

HttpResponse DlnaRenderer::soapError(int code)
{
    std::string x = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                    "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                    "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><s:Fault>"
                    "<faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>"
                    "<UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\"><errorCode>" +
                    std::to_string(code) + "</errorCode><errorDescription>" + errorText(code) +
                    "</errorDescription></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
    HttpResponse r = HttpResponse::make(500, std::move(x), "text/xml; charset=\"utf-8\"");
    r.headers.set("EXT", "");
    return r;
}

HttpResponse DlnaRenderer::control(Service svc, const HttpRequest& req)
{
    XmlNode root;
    std::string err;
    if (!parseXml(req.body, root, &err)) {
        log::warn(kTag, "SOAP no válido de " + req.peerAddress + ": " + err);
        return soapError(kInvalidAction);
    }
    const XmlNode* body = root.find("Body");
    const XmlNode* act = body ? body->firstChild() : nullptr;
    if (!act) return soapError(kInvalidAction);

    Args in;
    for (const auto& c : act->children) in[c.name] = c.text; // el texto se conserva tal cual (URI, DIDL)
    if (log::enabled(log::Level::Debug)) log::debug(kTag, req.peerAddress + " -> " + act->name);

    Out out;
    int code = 0;
    switch (svc) {
    case Service::AVT: code = actAVT(act->name, in, out); break;
    case Service::RC: code = actRC(act->name, in, out); break;
    case Service::CM: code = actCM(act->name, in, out); break;
    }
    if (code) {
        log::info(kTag, act->name + " -> error " + std::to_string(code));
        return soapError(code);
    }
    return soapOk(serviceType(svc), act->name, out);
}

static bool instanceOk(const Args& in)
{
    auto it = in.find("InstanceID");
    if (it == in.end()) return true; // algunos controladores lo omiten
    long long v = -1;
    return util::parseInt(it->second, v) && v == 0;
}

static std::string arg(const Args& in, const char* name)
{
    auto it = in.find(name);
    return it == in.end() ? std::string() : it->second;
}

int DlnaRenderer::actAVT(const std::string& a, const Args& in, Out& out)
{
    if (!instanceOk(in)) return kInvalidInstanceId;
    auto& session = ctx_.session;
    const SessionState& st = session.state();

    if (a == "SetAVTransportURI") {
        const std::string uri(util::trim(arg(in, "CurrentURI")));
        if (uri.empty()) {
            session.clear();
            return 0;
        }
        if (!allowedScheme(uri)) return kResourceNotFound;
        MediaInfo m;
        m.uri = uri;
        m.metadata = arg(in, "CurrentURIMetaData");
        parseDidl(m.metadata, m);
        // Si ya se estaba reproduciendo, se sigue reproduciendo lo nuevo (comportamiento habitual de los TV).
        const bool autoplay = st.state == PlayState::Playing || st.state == PlayState::Loading;
        session.load(m, autoplay, "dlna");
        return 0;
    }
    if (a == "SetNextAVTransportURI") {
        const std::string uri(util::trim(arg(in, "NextURI")));
        MediaInfo m;
        if (!uri.empty()) {
            if (!allowedScheme(uri)) return kResourceNotFound;
            m.uri = uri;
            m.metadata = arg(in, "NextURIMetaData");
            parseDidl(m.metadata, m);
        }
        session.setNext(m);
        return 0;
    }
    if (a == "Play") {
        if (st.media.uri.empty()) return kTransitionNotAvailable;
        session.play();
        return 0;
    }
    if (a == "Pause") {
        if (st.media.uri.empty()) return kTransitionNotAvailable;
        session.pause();
        return 0;
    }
    if (a == "Stop") {
        session.stop();
        return 0;
    }
    if (a == "Seek") {
        const std::string unit = arg(in, "Unit");
        const std::string target = arg(in, "Target");
        if (st.media.uri.empty()) return kTransitionNotAvailable;
        if (unit == "REL_TIME" || unit == "ABS_TIME") {
            const double t = util::parseTime(target);
            if (t < 0) return kIllegalSeekTarget;
            session.seek(t);
            return 0;
        }
        if (unit == "TRACK_NR") {
            long long n = 0;
            if (!util::parseInt(target, n) || n != 1) return kIllegalSeekTarget;
            session.seek(0);
            return 0;
        }
        return kSeekModeNotSupported;
    }
    if (a == "Next") {
        if (st.next.uri.empty()) return kTransitionNotAvailable;
        const MediaInfo next = st.next;
        session.load(next, true, "dlna");
        return 0;
    }
    if (a == "Previous") {
        if (st.media.uri.empty()) return kTransitionNotAvailable;
        session.seek(0);
        return 0;
    }
    if (a == "GetTransportInfo") {
        out = {{"CurrentTransportState", transportState()},
               {"CurrentTransportStatus", st.state == PlayState::Error ? "ERROR_OCCURRED" : "OK"},
               {"CurrentSpeed", "1"}};
        return 0;
    }
    if (a == "GetPositionInfo") {
        const bool has = !st.media.uri.empty();
        const std::string pos = util::formatTime(has ? session.position() : 0);
        out = {{"Track", has ? "1" : "0"},
               {"TrackDuration", util::formatTime(has ? session.duration() : 0)},
               {"TrackMetaData", has ? (st.media.metadata.empty() ? buildDidl(st.media) : st.media.metadata) : ""},
               {"TrackURI", st.media.uri},
               {"RelTime", pos},
               {"AbsTime", pos},
               {"RelCount", "2147483647"},
               {"AbsCount", "2147483647"}};
        return 0;
    }
    if (a == "GetMediaInfo") {
        const bool has = !st.media.uri.empty();
        out = {{"NrTracks", has ? "1" : "0"},
               {"MediaDuration", util::formatTime(has ? session.duration() : 0)},
               {"CurrentURI", st.media.uri},
               {"CurrentURIMetaData", has ? (st.media.metadata.empty() ? buildDidl(st.media) : st.media.metadata) : ""},
               {"NextURI", st.next.uri},
               {"NextURIMetaData", st.next.metadata},
               {"PlayMedium", has ? "NETWORK" : "NONE"},
               {"RecordMedium", "NOT_IMPLEMENTED"},
               {"WriteStatus", "NOT_IMPLEMENTED"}};
        return 0;
    }
    if (a == "GetDeviceCapabilities") {
        out = {{"PlayMedia", "NETWORK"}, {"RecMedia", "NOT_IMPLEMENTED"}, {"RecQualityModes", "NOT_IMPLEMENTED"}};
        return 0;
    }
    if (a == "GetTransportSettings") {
        out = {{"PlayMode", "NORMAL"}, {"RecQualityMode", "NOT_IMPLEMENTED"}};
        return 0;
    }
    if (a == "GetCurrentTransportActions") {
        out = {{"Actions", transportActions()}};
        return 0;
    }
    return kInvalidAction;
}

int DlnaRenderer::actRC(const std::string& a, const Args& in, Out& out)
{
    if (!instanceOk(in)) return kInvalidInstanceId;
    auto& session = ctx_.session;
    const SessionState& st = session.state();

    if (a == "GetVolume") {
        out = {{"CurrentVolume", std::to_string(st.volume)}};
        return 0;
    }
    if (a == "SetVolume") {
        long long v = -1;
        if (!util::parseInt(arg(in, "DesiredVolume"), v) || v < 0 || v > 100) return kInvalidArgs;
        session.setVolume(static_cast<int>(v));
        return 0;
    }
    if (a == "GetMute") {
        out = {{"CurrentMute", st.muted ? "1" : "0"}};
        return 0;
    }
    if (a == "SetMute") {
        const std::string v = util::toLower(std::string(util::trim(arg(in, "DesiredMute"))));
        if (v == "1" || v == "true" || v == "yes") session.setMute(true);
        else if (v == "0" || v == "false" || v == "no") session.setMute(false);
        else return kInvalidArgs;
        return 0;
    }
    if (a == "ListPresets") {
        out = {{"CurrentPresetNameList", "FactoryDefaults"}};
        return 0;
    }
    if (a == "SelectPreset") {
        return arg(in, "PresetName") == "FactoryDefaults" ? 0 : kInvalidArgs;
    }
    return kInvalidAction;
}

int DlnaRenderer::actCM(const std::string& a, const Args& in, Out& out)
{
    if (a == "GetProtocolInfo") {
        out = {{"Source", ""}, {"Sink", sinkInfo_}};
        return 0;
    }
    if (a == "GetCurrentConnectionIDs") {
        out = {{"ConnectionIDs", "0"}};
        return 0;
    }
    if (a == "GetCurrentConnectionInfo") {
        long long id = -1;
        if (!util::parseInt(arg(in, "ConnectionID"), id) || id != 0) return kInvalidConnectionRef;
        out = {{"RcsID", "0"}, {"AVTransportID", "0"}, {"ProtocolInfo", ""}, {"PeerConnectionManager", ""},
               {"PeerConnectionID", "-1"}, {"Direction", "Input"}, {"Status", "OK"}};
        return 0;
    }
    return kInvalidAction;
}

// =============================================================================
// Estado
// =============================================================================
std::string DlnaRenderer::transportState() const
{
    const SessionState& s = ctx_.session.state();
    const bool has = !s.media.uri.empty();
    switch (s.state) {
    case PlayState::Loading: return "TRANSITIONING";
    case PlayState::Playing: return "PLAYING";
    case PlayState::Paused: return s.startedSinceLoad ? "PAUSED_PLAYBACK" : "STOPPED";
    case PlayState::Idle:
    case PlayState::Stopped:
    case PlayState::Ended:
    case PlayState::Error: return has ? "STOPPED" : "NO_MEDIA_PRESENT";
    }
    return "NO_MEDIA_PRESENT";
}

std::string DlnaRenderer::transportActions() const
{
    const SessionState& s = ctx_.session.state();
    const std::string ts = transportState();
    std::string r;
    if (ts == "PLAYING") r = "Pause,Stop,Seek";
    else if (ts == "PAUSED_PLAYBACK") r = "Play,Stop,Seek";
    else if (ts == "STOPPED") r = "Play,Seek";
    else if (ts == "TRANSITIONING") r = "Stop";
    if (!s.next.uri.empty()) r += r.empty() ? "Next" : ",Next";
    return r;
}

std::map<std::string, std::string> DlnaRenderer::avtVars() const
{
    const SessionState& s = ctx_.session.state();
    const bool has = !s.media.uri.empty();
    const std::string dur = util::formatTime(has ? ctx_.session.duration() : 0);
    const std::string meta = has ? (s.media.metadata.empty() ? buildDidl(s.media) : s.media.metadata) : "";
    return {
        {"TransportState", transportState()},
        {"TransportStatus", s.state == PlayState::Error ? "ERROR_OCCURRED" : "OK"},
        {"TransportPlaySpeed", "1"},
        {"CurrentPlayMode", "NORMAL"},
        {"PlaybackStorageMedium", has ? "NETWORK" : "NONE"},
        {"NumberOfTracks", has ? "1" : "0"},
        {"CurrentTrack", has ? "1" : "0"},
        {"CurrentTrackDuration", dur},
        {"CurrentMediaDuration", dur},
        {"CurrentTrackURI", s.media.uri},
        {"CurrentTrackMetaData", meta},
        {"AVTransportURI", s.media.uri},
        {"AVTransportURIMetaData", meta},
        {"NextAVTransportURI", s.next.uri},
        {"NextAVTransportURIMetaData", s.next.metadata},
        {"CurrentTransportActions", transportActions()},
    };
}

std::map<std::string, std::string> DlnaRenderer::rcVars() const
{
    const SessionState& s = ctx_.session.state();
    return {{"Volume", std::to_string(s.volume)}, {"Mute", s.muted ? "1" : "0"}, {"PresetNameList", "FactoryDefaults"}};
}

// =============================================================================
// GENA
// =============================================================================
HttpResponse DlnaRenderer::subscribe(Service svc, const HttpRequest& req)
{
    uint32_t timeout = 1800;
    const std::string to = req.headers.value("TIMEOUT");
    if (util::istartsWith(to, "Second-")) {
        long long v = 0;
        if (util::parseInt(to.substr(7), v) && v > 0) timeout = static_cast<uint32_t>(v < 60 ? 60 : (v > 7200 ? 7200 : v));
    }

    const std::string sid = req.headers.value("SID");
    if (!sid.empty()) { // renovación
        auto it = subs_.find(sid);
        if (it == subs_.end()) return HttpResponse::make(412, "Precondition Failed");
        it->second.expiresMs = util::nowMs() + uint64_t(timeout) * 1000;
        HttpResponse r = HttpResponse::make(200, {}, {});
        r.headers.set("SID", sid);
        r.headers.set("TIMEOUT", "Second-" + std::to_string(timeout));
        return r;
    }

    if (req.headers.value("NT") != "upnp:event") return HttpResponse::make(412, "Precondition Failed");
    // CALLBACK: <http://ip:puerto/ruta> (puede haber varias; se usa la primera http válida).
    const std::string cb = req.headers.value("CALLBACK");
    util::Url url;
    bool ok = false;
    size_t p = 0;
    while (!ok && (p = cb.find('<', p)) != std::string::npos) {
        const size_t e = cb.find('>', p);
        if (e == std::string::npos) break;
        ok = util::parseUrl(cb.substr(p + 1, e - p - 1), url) && url.scheme == "http";
        p = e + 1;
    }
    if (!ok) return HttpResponse::make(412, "Precondition Failed");

    if (subs_.size() >= 64) expireSubscriptions();
    if (subs_.size() >= 64) return HttpResponse::make(503, "Service Unavailable");

    Subscription s;
    s.sid = "uuid:" + util::makeUuid();
    s.service = svc;
    s.callback = url;
    s.expiresMs = util::nowMs() + uint64_t(timeout) * 1000;
    const std::string newSid = s.sid;
    subs_.emplace(newSid, std::move(s));
    log::info(kTag, std::string("Suscripción ") + serviceType(svc) + " de " + req.peerAddress);

    // El primer evento debe llegar después de la respuesta al SUBSCRIBE.
    ctx_.loop.setTimeout(100, [this, newSid] { sendInitialEvent(newSid); });

    HttpResponse r = HttpResponse::make(200, {}, {});
    r.headers.set("SID", newSid);
    r.headers.set("TIMEOUT", "Second-" + std::to_string(timeout));
    return r;
}

HttpResponse DlnaRenderer::unsubscribe(const HttpRequest& req)
{
    const std::string sid = req.headers.value("SID");
    if (sid.empty() || subs_.erase(sid) == 0) return HttpResponse::make(412, "Precondition Failed");
    return HttpResponse::make(200, {}, {});
}

void DlnaRenderer::expireSubscriptions()
{
    const uint64_t now = util::nowMs();
    for (auto it = subs_.begin(); it != subs_.end();) {
        if (it->second.expiresMs < now) it = subs_.erase(it);
        else ++it;
    }
}

std::string DlnaRenderer::propertySet(const std::vector<std::pair<std::string, std::string>>& props)
{
    std::string x = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                    "<e:propertyset xmlns:e=\"urn:schemas-upnp-org:event-1-0\">";
    for (const auto& p : props) {
        x += "<e:property><" + p.first + ">" + util::xmlEscape(p.second) + "</" + p.first + "></e:property>";
    }
    x += "</e:propertyset>";
    return x;
}

std::string DlnaRenderer::lastChangeBody(Service svc, const std::map<std::string, std::string>& vars) const
{
    std::string ev = svc == Service::AVT ? "<Event xmlns=\"urn:schemas-upnp-org:metadata-1-0/AVT/\">"
                                         : "<Event xmlns=\"urn:schemas-upnp-org:metadata-1-0/RCS/\">";
    ev += "<InstanceID val=\"0\">";
    for (const auto& kv : vars) {
        ev += "<" + kv.first;
        if (svc == Service::RC && (kv.first == "Volume" || kv.first == "Mute")) ev += " channel=\"Master\"";
        ev += " val=\"" + util::xmlEscape(kv.second) + "\"/>";
    }
    ev += "</InstanceID></Event>";
    return propertySet({{"LastChange", ev}});
}

void DlnaRenderer::sendInitialEvent(const std::string& sid)
{
    auto it = subs_.find(sid);
    if (it == subs_.end()) return;
    Subscription& s = it->second;
    switch (s.service) {
    case Service::AVT: enqueue(s, lastChangeBody(Service::AVT, avtVars())); break;
    case Service::RC: enqueue(s, lastChangeBody(Service::RC, rcVars())); break;
    case Service::CM:
        enqueue(s, propertySet({{"SourceProtocolInfo", ""}, {"SinkProtocolInfo", sinkInfo_}, {"CurrentConnectionIDs", "0"}}));
        break;
    }
}

void DlnaRenderer::onSessionChanged()
{
    // Moderación de eventos: se agrupan los cambios en ventanas de 200 ms.
    if (flushTimer_) return;
    flushTimer_ = ctx_.loop.setTimeout(200, [this] {
        flushTimer_ = 0;
        flushEvents();
    });
}

void DlnaRenderer::flushEvents()
{
    auto diff = [](const std::map<std::string, std::string>& now, std::map<std::string, std::string>& last) {
        std::map<std::string, std::string> d;
        for (const auto& kv : now) {
            auto it = last.find(kv.first);
            if (it == last.end() || it->second != kv.second) d.insert(kv);
        }
        last = now;
        return d;
    };
    const auto avt = diff(avtVars(), lastAvt_);
    const auto rc = diff(rcVars(), lastRc_);
    if (avt.count("TransportState"))
        log::info(kTag, "Estado: " + avt.at("TransportState"));
    if (avt.empty() && rc.empty()) return;
    const std::string avtBody = avt.empty() ? std::string() : lastChangeBody(Service::AVT, avt);
    const std::string rcBody = rc.empty() ? std::string() : lastChangeBody(Service::RC, rc);
    for (auto& kv : subs_) {
        Subscription& s = kv.second;
        if (s.service == Service::AVT && !avtBody.empty()) enqueue(s, avtBody);
        else if (s.service == Service::RC && !rcBody.empty()) enqueue(s, rcBody);
    }
}

void DlnaRenderer::enqueue(Subscription& s, std::string body)
{
    if (s.queue.size() >= 16) s.queue.pop_front(); // controlador que no responde: se descartan los antiguos
    s.queue.push_back(std::move(body));
    if (!s.sending) sendNext(s.sid);
}

void DlnaRenderer::sendNext(const std::string& sid)
{
    auto it = subs_.find(sid);
    if (it == subs_.end()) return;
    Subscription& s = it->second;
    if (s.queue.empty()) {
        s.sending = false;
        return;
    }
    s.sending = true;
    const std::string body = std::move(s.queue.front());
    s.queue.pop_front();
    HttpHeaders h;
    h.set("CONTENT-TYPE", "text/xml; charset=\"utf-8\"");
    h.set("NT", "upnp:event");
    h.set("NTS", "upnp:propchange");
    h.set("SID", s.sid);
    h.set("SEQ", std::to_string(s.seq++));
    httpSendAsync(ctx_.loop, s.callback, "NOTIFY", h, body, [this, sid](int status) {
        if (status != 200 && log::enabled(log::Level::Debug))
            log::debug(kTag, "NOTIFY a " + sid + " -> " + std::to_string(status));
        auto it2 = subs_.find(sid);
        if (it2 == subs_.end()) return;
        it2->second.sending = false;
        sendNext(sid);
    });
}

VTV_REGISTER_RECEIVER(DlnaRenderer, "dlna", "UPnP AV / DLNA Media Renderer");

} // namespace vtv::dlna
