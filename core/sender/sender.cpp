/**
 * @file sender.cpp
 * @brief Núcleo del transmisor (punto de control DLNA + servidor de archivos + cola).
 *
 * Partes:
 *  1. Descubrimiento SSDP (M-SEARCH periódico y avisos NOTIFY alive/byebye).
 *  2. Descripción de cada dispositivo (HTTP GET de LOCATION): nombre, URLs de control y,
 *     si es PintaTV, la ruta de su canal WebSocket (vtv:X_RemoteControl).
 *  3. Control SOAP (AVTransport, RenderingControl) y consulta del estado cada segundo.
 *     Con PintaTV el estado llega al instante por WebSocket, con la lista de pistas.
 *  4. Servidor HTTP de archivos locales con rangos: /media/<token>/<nombre>.
 *     El token es aleatorio: solo se sirven archivos añadidos a la cola.
 *  5. Cola: al terminar un elemento pasa al siguiente. Con PintaTV se usa su contador de
 *     finales naturales ("ended"): un Stop, venga de quien venga, no avanza la cola. Con otros
 *     TV se deduce (PLAYING → STOPPED sin Stop de este transmisor).
 *  6. Cola compartida: WebSocket /queue en el mismo puerto. El dueño (quien envió) avisa a
 *     PintaTV con {"cmd":"owner"}; los demás PintaCast lo leen del estado del TV, se conectan
 *     y muestran y manejan esa cola (modo «controlar»).
 *
 * Protocolo /queue (JSON):
 *   Al cliente:  {"type":"queue","id":"<instancia>","name":"...","current":2,
 *                 "items":[{"title":"...","kind":"file|url","subtitles":1}]}
 *   Del cliente: {"cmd":"play","index":i} {"cmd":"next"} {"cmd":"previous"} {"cmd":"remove","index":i}
 *                {"cmd":"move","from":i,"to":j} {"cmd":"clear"}
 *                {"cmd":"add","playNow":false,"items":[{"url":"...","title":"...","subtitles":["..."]}]}
 *   Los archivos locales de un controlador los sirve el propio controlador: llegan como enlaces.
 */
#include "vtvcore/sender.h"

#include "vtvcore/event_loop.h"
#include "vtvcore/http.h"
#include "vtvcore/json.h"
#include "vtvcore/log.h"
#include "vtvcore/net.h"
#include "vtvcore/util.h"
#include "vtvcore/websocket_client.h"
#include "vtvcore/xml.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <climits>
#include <cmath>
#include <map>
#include <set>
#include <system_error>
#include <thread>

namespace vtv::sender {

namespace {

constexpr const char* kTag = "sender";
constexpr const char* kAVT = "urn:schemas-upnp-org:service:AVTransport:1";
constexpr const char* kRC = "urn:schemas-upnp-org:service:RenderingControl:1";
constexpr const char* kMulticastIp = "239.255.255.250";
constexpr uint64_t kDeviceTtlMs = 100000;   ///< Sin respuesta durante este tiempo: se quita de la lista.

using Args = std::vector<std::pair<std::string, std::string>>;
using Out = std::map<std::string, std::string>;

// Sincronía del grupo («enviar a varios»).
constexpr double kSyncGain = 0.25;        ///< Control proporcional: corrección de velocidad por segundo de desfase.
constexpr double kSyncMaxAdjust = 0.10;   ///< Ajuste máximo de velocidad (±10 %).
constexpr double kSyncDeadband = 0.04;    ///< Por debajo de este desfase (s) no se corrige.
constexpr double kSyncSpeedRange = 3.0;   ///< Hasta aquí se corrige con la velocidad; más allá, con un salto.
constexpr double kSyncCoarse = 2.0;       ///< Sin canal PintaTV (posición al segundo): solo saltos por encima de esto.
constexpr double kSyncSeekLeadFine = 0.3; ///< Adelanto al saltar (lo que tarda en volver a reproducir).
constexpr double kSyncSeekLeadCoarse = 1.0;
constexpr double kSyncFineTolerance = 0.15; ///< Desfase que se considera «sincronizado» con PintaTV.

std::string replaceAll(std::string s, const std::string& from, const std::string& to)
{
    if (from.empty()) return s;
    for (size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
        s.replace(pos, from.size(), to);
    return s;
}

/// Posición estimada ahora a partir de la última medida.
double estimatePosition(double pos, uint64_t at, const std::string& state, double speed, uint64_t now)
{
    if (state != "PLAYING" || !at || now <= at) return pos;
    return pos + static_cast<double>(now - at) / 1000.0 * (speed > 0 ? speed : 1.0);
}

std::string urlEncodePath(const std::string& s)
{
    static const char hex[] = "0123456789ABCDEF";
    std::string r;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
            c == '_' || c == '~') {
            r += static_cast<char>(c);
        } else {
            r += '%';
            r += hex[c >> 4];
            r += hex[c & 15];
        }
    }
    return r;
}

std::string resolveUrl(const util::Url& base, const std::string& ref)
{
    if (ref.find("://") != std::string::npos) return ref;
    const std::string root = "http://" + base.host + ":" + std::to_string(base.port);
    if (!ref.empty() && ref[0] == '/') return root + ref;
    const std::string dir = base.path.substr(0, base.path.rfind('/') + 1);
    return root + dir + ref;
}

std::string extensionOf(const std::string& name)
{
    const size_t dot = name.rfind('.');
    return dot == std::string::npos ? std::string() : util::toLower(name.substr(dot + 1));
}

bool isSubtitleExt(const std::string& ext) { return ext == "srt" || ext == "vtt" || ext == "ass" || ext == "ssa"; }

std::string subtitleMime(const std::string& name)
{
    const std::string e = extensionOf(name);
    if (e == "vtt") return "text/vtt";
    if (e == "ass" || e == "ssa") return "text/x-ssa";
    return "text/srt";
}

std::string upnpClass(const std::string& mime)
{
    switch (kindFromMime(mime)) {
    case MediaKind::Audio: return "object.item.audioItem.musicTrack";
    case MediaKind::Image: return "object.item.imageItem.photo";
    default: return "object.item.videoItem";
    }
}

/// Último segmento de una URL, sin consulta (para usarlo como título).
std::string lastSegment(const std::string& url)
{
    std::string p = url.substr(0, url.find_first_of("?#"));
    while (!p.empty() && p.back() == '/') p.pop_back();
    const size_t s = p.rfind('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

/// Busca (en profundidad) el <device> que es un MediaRenderer.
const XmlNode* findRenderer(const XmlNode& n)
{
    if (n.name == "device" && n.childText("deviceType").find(":MediaRenderer:") != std::string::npos) return &n;
    for (const auto& c : n.children)
        if (const XmlNode* r = findRenderer(c)) return r;
    return nullptr;
}

bool allowedUrl(const std::string& u)
{
    const std::string s = util::urlScheme(u);
    return s == "http" || s == "https" || s == "rtsp" || s == "rtmp" || s == "mms";
}

std::string randomHex(int n)
{
    static const char hex[] = "0123456789abcdef";
    std::string r;
    for (int i = 0; i < n; ++i) r += hex[util::randomInt(0, 15)];
    return r;
}

const char* sleepName(Sleep m)
{
    switch (m) {
    case Sleep::AfterCurrent: return "after_current";
    case Sleep::Timer: return "timer";
    default: return "off";
    }
}

Sleep sleepFromName(const std::string& s)
{
    if (s == "after_current") return Sleep::AfterCurrent;
    if (s == "timer") return Sleep::Timer;
    return Sleep::Off;
}

/// Estado del canal PintaTV → estado DLNA.
std::string transportFromVtv(const std::string& s, bool hasMedia)
{
    if (s == "playing") return "PLAYING";
    if (s == "paused") return "PAUSED_PLAYBACK";
    if (s == "loading") return "TRANSITIONING";
    if (s == "idle") return hasMedia ? "STOPPED" : "NO_MEDIA_PRESENT";
    return hasMedia ? "STOPPED" : "NO_MEDIA_PRESENT";
}

} // namespace

// =============================================================================
// QueueItem y subtítulos
// =============================================================================
std::vector<std::filesystem::path> Sender::findSubtitles(const std::filesystem::path& video)
{
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    const auto dir = video.parent_path().empty() ? std::filesystem::path(".") : video.parent_path();
    const std::string stem = util::toLower(util::pathToUtf8(video.stem()));
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!e.is_regular_file(ec)) continue;
        const auto& p = e.path();
        if (!isSubtitleExt(extensionOf(util::pathToUtf8(p.filename())))) continue;
        const std::string s = util::toLower(util::pathToUtf8(p.stem()));
        // pelicula.srt o pelicula.es.srt / pelicula.forced.srt
        if (s == stem || util::startsWith(s, stem + ".")) out.push_back(p);
    }
    std::sort(out.begin(), out.end());
    return out;
}

QueueItem QueueItem::fromPath(const std::filesystem::path& path)
{
    QueueItem it;
    it.title = util::pathToUtf8(path.stem());
    it.file.name = util::pathToUtf8(path.filename());
    it.file.path = path;
    it.mime = mimeFromExtension(it.file.name);
    for (const auto& s : Sender::findSubtitles(path)) {
        LocalFile f;
        f.name = util::pathToUtf8(s.filename());
        f.path = s;
        it.subtitles.push_back(std::move(f));
    }
    return it;
}

QueueItem QueueItem::fromUrl(const std::string& url, const std::string& title)
{
    QueueItem it;
    it.url = std::string(util::trim(url));
    it.title = title.empty() ? lastSegment(it.url) : title;
    if (it.title.empty()) it.title = it.url;
    it.mime = mimeFromExtension(lastSegment(it.url));
    return it;
}

bool naturalLess(const std::string& a, const std::string& b)
{
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        const unsigned char ca = static_cast<unsigned char>(a[i]), cb = static_cast<unsigned char>(b[j]);
        if (std::isdigit(ca) && std::isdigit(cb)) {
            // Se comparan los números por valor: sin ceros a la izquierda, por longitud y luego cifra a cifra.
            size_t ea = i, eb = j;
            while (ea < a.size() && std::isdigit(static_cast<unsigned char>(a[ea]))) ++ea;
            while (eb < b.size() && std::isdigit(static_cast<unsigned char>(b[eb]))) ++eb;
            size_t za = i, zb = j;
            while (za + 1 < ea && a[za] == '0') ++za;
            while (zb + 1 < eb && b[zb] == '0') ++zb;
            const size_t la = ea - za, lb = eb - zb;
            if (la != lb) return la < lb;
            const int c = a.compare(za, la, b, zb, lb);
            if (c != 0) return c < 0;
            i = ea;
            j = eb;
            continue;
        }
        const int la = std::tolower(ca), lb = std::tolower(cb);
        if (la != lb) return la < lb;
        ++i;
        ++j;
    }
    if ((a.size() - i) != (b.size() - j)) return (a.size() - i) < (b.size() - j);
    return a < b; // desempate estable
}

bool isMediaFile(const std::string& fileName)
{
    const std::string mime = mimeFromExtension(fileName);
    const MediaKind k = kindFromMime(mime);
    return k == MediaKind::Video || k == MediaKind::Audio;
}

std::vector<QueueItem> QueueItem::fromFolder(const std::filesystem::path& folder)
{
    namespace fs = std::filesystem;
    std::vector<std::pair<std::string, fs::path>> found; // (ruta relativa para ordenar, ruta)
    std::error_code ec;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (it.depth() > 4) {
            it.disable_recursion_pending();
            continue;
        }
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        const std::string name = util::pathToUtf8(it->path().filename());
        if (name.empty() || name[0] == '.' || !isMediaFile(name)) continue;
        found.emplace_back(util::pathToUtf8(it->path().lexically_relative(folder)), it->path());
    }
    std::sort(found.begin(), found.end(), [](const auto& x, const auto& y) { return naturalLess(x.first, y.first); });
    std::vector<QueueItem> out;
    out.reserve(found.size());
    for (const auto& f : found) out.push_back(fromPath(f.second));
    return out;
}

std::vector<QueueItem> parseM3u(const std::string& text, const std::filesystem::path& baseDir)
{
    std::vector<QueueItem> out;
    std::string title;
    std::string_view t(text);
    if (util::startsWith(t, "\xEF\xBB\xBF")) t.remove_prefix(3); // BOM
    for (std::string_view line : util::split(t, '\n')) {
        line = util::trim(line);
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (util::istartsWith(line, "#EXTINF:")) {
                const size_t c = line.find(',');
                title = c == std::string_view::npos ? std::string() : std::string(util::trim(line.substr(c + 1)));
            }
            continue;
        }
        const std::string entry(line);
        if (entry.find("://") != std::string::npos) {
            if (allowedUrl(entry)) out.push_back(QueueItem::fromUrl(entry, title));
        } else {
            std::string local = entry;
            if (util::istartsWith(local, "file:")) { // file:///ruta
                local = local.substr(5);
                while (util::startsWith(local, "//")) local = local.substr(1);
#ifdef _WIN32
                if (local.size() > 2 && local[0] == '/' && local[2] == ':') local = local.substr(1);
#endif
                local = util::urlDecode(local);
            }
            std::filesystem::path p = util::u8path(local);
            if (p.is_relative()) p = baseDir / p;
            std::error_code ec;
            if (std::filesystem::is_regular_file(p, ec)) {
                QueueItem it = QueueItem::fromPath(p);
                if (!title.empty()) it.title = title;
                out.push_back(std::move(it));
            }
        }
        title.clear();
    }
    return out;
}

std::string toM3u(const std::vector<QueueItem>& items)
{
    std::string r = "#EXTM3U\n";
    for (const auto& it : items) {
        std::string target;
        if (it.isLocal() && !it.file.path.empty()) target = util::pathToUtf8(std::filesystem::absolute(it.file.path));
        else if (it.isLocal() && !it.file.ref.empty()) target = it.file.ref;
        else if (!it.url.empty() && it.url != "remote:") target = it.url;
        if (target.empty()) continue; // p. ej. archivos de Android abiertos por descriptor
        std::string title = it.title;
        for (char& c : title)
            if (c == '\n' || c == '\r') c = ' ';
        r += "#EXTINF:-1," + title + "\n" + target + "\n";
    }
    return r;
}

// =============================================================================
// Impl
// =============================================================================
class Sender::Impl {
public:
    DevicesCallback devicesCb;
    StatusCallback statusCb;
    QueueCallback queueCb;

    std::unique_ptr<EventLoop> loop;
    std::unique_ptr<HttpServer> http;
    std::thread thread;
    std::atomic<bool> running{false};
    uint16_t port = 0;

    // --- SSDP ---
    socket_t searchSock = kInvalidSocket;
    socket_t notifySock = kInvalidSocket;
    std::set<uint32_t> joined;

    // --- Dispositivos ---
    struct Device {
        DeviceInfo info;
        util::Url location;
        std::string avtControl, rcControl;
        util::Url wsUrl;
        bool hasWs = false;
        uint64_t lastSeen = 0;
        bool described = false;
        bool fetching = false;
    };
    std::map<std::string, Device> devices;   ///< Clave: URL de la descripción (LOCATION).

    // --- Control ---
    std::string selectedId;
    Status status;
    std::shared_ptr<WebSocketConnection> ws;
    bool wsOpen = false;
    bool polling = false;
    int pollCount = 0;
    EventLoop::TimerId wsRetry = 0;
    uint64_t positionAt = 0;       ///< Cuándo se midió status.position (para estimar la posición actual).

    // --- Cola ---
    std::vector<QueueItem> queue;
    int current = -1;
    std::string currentUrl, currentToken;
    std::string currentDidl, currentRoot;   ///< Para cargar el elemento actual en el grupo.
    bool seenPlaying = false, userStopped = false;
    uint64_t loadedAt = 0;
    long long lastEnded = -1;      ///< Último contador "ended" de PintaTV (-1: sin referencia aún).

    // --- Cola compartida: como dueño ---
    std::string instanceId;
    std::string name;
    std::string ownerUrl;          ///< ws://ip:puerto/queue tal como lo ve el TV actual.
    std::vector<WebSocketPtr> queueClients;

    // --- Cola compartida: como controlador de la cola de otro ---
    struct Remote {
        std::string id, name, url;
        std::shared_ptr<WebSocketConnection> ws;
        bool open = false;
        std::vector<QueueItem> items;
        int current = -1;
        uint64_t missingSince = 0;   ///< El TV dejó de anunciarla (se espera un poco antes de soltarla).
    } remote;
    EventLoop::TimerId remoteRetry = 0;
    bool forceLocal = false;       ///< Mientras se atiende una orden sobre nuestra propia cola.

    // --- Temporizador de apagado sin PintaTV (lo lleva este transmisor) ---
    Sleep localSleep = Sleep::Off;
    uint64_t localSleepDeadline = 0;
    EventLoop::TimerId localSleepTimer = 0;

    // --- Grupo: otros dispositivos que reproducen lo mismo ---
    struct Follower {
        std::string id;
        std::shared_ptr<WebSocketConnection> ws;
        bool wsOpen = false;
        EventLoop::TimerId retry = 0;
        bool polling = false;
        bool reachable = false;
        std::string state, uri;
        double position = 0;
        uint64_t positionAt = 0;
        double speed = 1.0;        ///< La que informa PintaTV.
        double speedSent = 0;      ///< Última velocidad enviada por la sincronía (0: ninguna).
        bool canSpeed = false;
        std::string expectUrl;     ///< URL del elemento actual tal como la recibe este dispositivo.
        int loadIndex = -1;
        int loadAttempts = 0;
        uint64_t loadedAt = 0, lastCorrection = 0, lastStateFix = 0;
        bool offsetKnown = false;
        double offset = 0;
    };
    std::map<std::string, Follower> followers;
    std::string leaderState;       ///< Para saber cuánto lleva el elegido en el mismo estado.
    uint64_t leaderStateSince = 0;

    // --- Archivos servidos ---
    struct Served {
        LocalFile file;
        std::string mime;
        std::string captionUrl;   ///< Para la cabecera CaptionInfo.sec (TV Samsung).
        int generation = 0;
    };
    std::map<std::string, Served> served;
    int generation = 0;

    // =========================================================================
    bool start(uint16_t wantedPort)
    {
        loop = std::make_unique<EventLoop>();
        if (!loop->ok()) return false;
        http = std::make_unique<HttpServer>(*loop);
        http->setServerHeader("PintaCast/1 UPnP/1.0 DLNADOC/1.50");
        if (!http->listen(wantedPort, 10)) {
            http.reset();
            loop.reset();
            return false;
        }
        port = http->port();
        instanceId = randomHex(16);
        if (name.empty()) {
            const std::string host = net::hostName();
            name = host.empty() ? "PintaCast" : "PintaCast (" + host + ")";
        }
        http->routePrefix("GET", "/media/", [this](const HttpRequest& r) { return serveMedia(r); });
        WebSocketHandlers qh;
        qh.onOpen = [this](const WebSocketPtr& c) {
            queueClients.push_back(c);
            log::info(kTag, "Controlador conectado a la cola: " + c->peerAddress());
            c->sendText(queueJson());
        };
        qh.onMessage = [this](const WebSocketPtr& c, const std::string& m) { onQueueCommand(c, m); };
        qh.onClose = [this](const WebSocketPtr& c) {
            queueClients.erase(std::remove(queueClients.begin(), queueClients.end(), c), queueClients.end());
        };
        http->websocket("/queue", std::move(qh));
        openSsdp();
        loop->setTimeout(50, [this] { search(); });
        loop->setTimeout(1500, [this] { search(); });
        loop->setInterval(30000, [this] { search(); });
        loop->setInterval(15000, [this] { expire(); });
        loop->setInterval(1000, [this] { poll(); });
        loop->setInterval(1000, [this] { syncGroup(); });
        thread = std::thread([this] { loop->run(); });
        running = true;
        log::info(kTag, "Transmisor activo; archivos servidos en el puerto " + std::to_string(port));
        return true;
    }

    void stop()
    {
        if (!running) return;
        // Si la cola del TV es la nuestra, se retira el anuncio (los demás dejan de buscarla).
        loop->post([this] {
            if (ws && wsOpen && current >= 0) {
                JsonWriter w;
                w.beginObject().key("cmd").value("owner").key("clear").value(true).key("id").value(instanceId).endObject();
                ws->sendText(w.str());
            }
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        loop->stop();
        if (thread.joinable()) thread.join();
        if (ws) ws->close();
        ws.reset();
        for (auto& kv : followers)
            if (kv.second.ws) kv.second.ws->close();
        followers.clear();
        if (remote.ws) remote.ws->close();
        remote = Remote();
        queueClients.clear();
        for (socket_t s : {searchSock, notifySock}) {
            if (s == kInvalidSocket) continue;
            loop->unwatch(s);
            net::closeSocket(s);
        }
        searchSock = notifySock = kInvalidSocket;
        http->close();
        http.reset();
        loop.reset();
        running = false;
    }

    void post(EventLoop::Task t)
    {
        if (running && loop) loop->post(std::move(t));
    }

    // =========================================================================
    // SSDP
    // =========================================================================
    void openSsdp()
    {
        searchSock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (searchSock != kInvalidSocket) {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_ANY);
            ::bind(searchSock, reinterpret_cast<sockaddr*>(&a), sizeof a);
            int ttl = 2, on = 1;
            setsockopt(searchSock, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&ttl), sizeof ttl);
            setsockopt(searchSock, IPPROTO_IP, IP_MULTICAST_LOOP, reinterpret_cast<const char*>(&on), sizeof on);
            net::setNonBlocking(searchSock);
            loop->watch(searchSock, POLLIN, [this](short) { readSsdp(searchSock); });
        }
        // Avisos NOTIFY: los TV anuncian su llegada y su salida. Se comparte el 1900 (SO_REUSEADDR).
        notifySock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (notifySock != kInvalidSocket) {
            net::setReuseAddress(notifySock);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_ANY);
            a.sin_port = htons(1900);
            if (::bind(notifySock, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                log::warn(kTag, "Puerto 1900 no disponible: solo búsqueda activa");
                net::closeSocket(notifySock);
                notifySock = kInvalidSocket;
            } else {
                net::setNonBlocking(notifySock);
                loop->watch(notifySock, POLLIN, [this](short) { readSsdp(notifySock); });
            }
        }
        joinGroups();
    }

    void joinGroups()
    {
        if (notifySock == kInvalidSocket) return;
        for (const auto& itf : net::listInterfaces(false)) {
            if (joined.count(itf.addr)) continue;
            ip_mreq m{};
            inet_pton(AF_INET, kMulticastIp, &m.imr_multiaddr);
            m.imr_interface.s_addr = itf.addr;
            setsockopt(notifySock, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&m), sizeof m);
            joined.insert(itf.addr);
        }
    }

    void search()
    {
        if (searchSock == kInvalidSocket) return;
        joinGroups();
        const std::string msg = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\n"
                                "MX: 2\r\nST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n";
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(1900);
        inet_pton(AF_INET, kMulticastIp, &to.sin_addr);
        for (const auto& itf : net::listInterfaces(false)) {
            in_addr ifa{};
            ifa.s_addr = itf.addr;
            setsockopt(searchSock, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&ifa), sizeof ifa);
            ::sendto(searchSock, msg.data(), static_cast<int>(msg.size()), 0, reinterpret_cast<sockaddr*>(&to), sizeof to);
        }
    }

    void readSsdp(socket_t s)
    {
        char buf[2048];
        for (;;) {
            sockaddr_in from{};
            socklen_t len = sizeof from;
            const auto n = ::recvfrom(s, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
            if (n <= 0) return;
            const std::string_view msg(buf, static_cast<size_t>(n));
            const bool response = util::istartsWith(msg, "HTTP/1.1 200");
            const bool notify = util::istartsWith(msg, "NOTIFY");
            if (!response && !notify) continue;
            std::string location, usn, target, nts;
            for (std::string_view line : util::split(msg, '\n')) {
                line = util::trim(line);
                const size_t c = line.find(':');
                if (c == std::string_view::npos) continue;
                const std::string_view k = util::trim(line.substr(0, c));
                const std::string v(util::trim(line.substr(c + 1)));
                if (util::iequals(k, "LOCATION")) location = v;
                else if (util::iequals(k, "USN")) usn = v;
                else if (util::iequals(k, "ST") || util::iequals(k, "NT")) target = v;
                else if (util::iequals(k, "NTS")) nts = v;
            }
            const std::string uuid = usn.substr(0, usn.find("::"));
            if (nts == "ssdp:byebye") {
                removeByUuid(uuid);
                continue;
            }
            if (target.find(":MediaRenderer:") == std::string::npos || location.empty()) continue;
            onSeen(location);
        }
    }

    // =========================================================================
    // Dispositivos
    // =========================================================================
    void onSeen(const std::string& location)
    {
        Device& d = devices[location];
        d.lastSeen = util::nowMs();
        if (d.described || d.fetching) return;
        if (!util::parseUrl(location, d.location) || d.location.scheme != "http") {
            devices.erase(location);
            return;
        }
        d.fetching = true;
        const std::string key = location;
        httpRequestAsync(*loop, d.location, "GET", {}, {}, [this, key](const HttpClientResponse& r) {
            auto it = devices.find(key);
            if (it == devices.end()) return;
            it->second.fetching = false;
            if (r.status != 200 || !describe(it->second, r.body)) {
                log::debug(kTag, "Descripción no válida: " + key);
                return;
            }
            // Mismo dispositivo con otra dirección (cambió de IP): se queda la nueva.
            for (auto o = devices.begin(); o != devices.end();) {
                if (o->first != key && o->second.described && o->second.info.id == it->second.info.id) o = devices.erase(o);
                else ++o;
            }
            log::info(kTag, "Dispositivo: " + it->second.info.name + " (" + it->second.info.address + ")" +
                                (it->second.info.pintaTV ? " [PintaTV]" : ""));
            publishDevices();
            if (it->second.info.id == selectedId) connectWs();
        });
    }

    bool describe(Device& d, const std::string& body)
    {
        XmlNode root;
        if (!parseXml(body, root)) return false;
        const XmlNode* dev = findRenderer(root);
        if (!dev) return false;
        util::Url base = d.location;
        const std::string urlBase = root.childText("URLBase");
        if (!urlBase.empty()) util::parseUrl(urlBase, base);

        d.info.id = dev->childText("UDN");
        d.info.name = dev->childText("friendlyName");
        d.info.manufacturer = dev->childText("manufacturer");
        d.info.model = dev->childText("modelName");
        d.info.address = d.location.host;
        if (d.info.id.empty()) d.info.id = "loc:" + d.location.host + ":" + std::to_string(d.location.port);
        if (d.info.name.empty()) d.info.name = d.info.model.empty() ? d.location.host : d.info.model;

        if (const XmlNode* list = dev->child("serviceList")) {
            for (const auto& svc : list->children) {
                const std::string type = svc.childText("serviceType");
                const std::string ctl = resolveUrl(base, svc.childText("controlURL"));
                if (type.find(":AVTransport:") != std::string::npos) d.avtControl = ctl;
                else if (type.find(":RenderingControl:") != std::string::npos) d.rcControl = ctl;
            }
        }
        if (d.avtControl.empty()) return false;

        d.hasWs = false;
        if (const XmlNode* x = dev->child("X_RemoteControl")) {
            const std::string path(util::trim(x->text));
            if (!path.empty() && path[0] == '/') {
                d.wsUrl = base;
                d.wsUrl.scheme = "ws";
                d.wsUrl.path = path;
                d.hasWs = true;
            }
        }
        d.info.pintaTV = d.hasWs;
        d.described = true;
        return true;
    }

    void removeByUuid(const std::string& uuid)
    {
        if (uuid.empty()) return;
        bool changed = false;
        for (auto it = devices.begin(); it != devices.end();) {
            if (it->second.info.id == uuid && uuid != selectedId) {
                it = devices.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (changed) publishDevices();
    }

    void expire()
    {
        const uint64_t now = util::nowMs();
        bool changed = false;
        for (auto it = devices.begin(); it != devices.end();) {
            if (it->second.info.id != selectedId && now - it->second.lastSeen > kDeviceTtlMs) {
                if (it->second.described) changed = true;
                it = devices.erase(it);
            } else {
                ++it;
            }
        }
        if (changed) publishDevices();
    }

    Device* selected()
    {
        if (selectedId.empty()) return nullptr;
        for (auto& kv : devices)
            if (kv.second.described && kv.second.info.id == selectedId) return &kv.second;
        return nullptr;
    }

    void publishDevices()
    {
        if (!devicesCb) return;
        std::vector<DeviceInfo> list;
        for (const auto& kv : devices)
            if (kv.second.described) list.push_back(kv.second.info);
        std::sort(list.begin(), list.end(), [](const DeviceInfo& a, const DeviceInfo& b) { return a.name < b.name; });
        devicesCb(list);
    }

    void selectDevice(const std::string& id)
    {
        if (id == selectedId) return;
        removeFollower(id);   // El nuevo elegido deja de ser parte del grupo.
        positionAt = 0;
        if (ws) ws->close();
        ws.reset();
        wsOpen = false;
        if (wsRetry) loop->cancel(wsRetry);
        wsRetry = 0;
        selectedId = id;
        status = Status();
        status.deviceId = id;
        current = -1;
        currentUrl.clear();
        currentToken.clear();
        lastEnded = -1;
        dropRemote();
        cancelLocalSleep();
        publishQueue();
        publishStatus();
        connectWs();
        poll();
    }

    // =========================================================================
    // Canal PintaTV (WebSocket)
    // =========================================================================
    void connectWs()
    {
        Device* d = selected();
        if (!d || !d->hasWs || ws) return;
        const std::string id = d->info.id;
        WebSocketConnection::Handlers h;
        h.onOpen = [this] {
            wsOpen = true;
            lastEnded = -1;
            log::info(kTag, "Canal PintaTV abierto");
            if (current >= 0) announceOwner();
        };
        h.onMessage = [this](const std::string& m) { onWsMessage(m); };
        h.onClose = [this, id] {
            wsOpen = false;
            ws.reset();
            if (selectedId == id && !wsRetry)
                wsRetry = loop->setTimeout(5000, [this] {
                    wsRetry = 0;
                    connectWs();
                });
        };
        ws = WebSocketConnection::connect(*loop, d->wsUrl, std::move(h));
    }

    void onWsMessage(const std::string& m)
    {
        JsonValue v;
        if (!parseJson(m, v) || !v.isObject()) return;
        if (v.str("type") != "status") return;
        const std::string uri = v.str("uri");
        status.reachable = true;
        status.position = v.num("position");
        positionAt = util::nowMs();
        status.duration = v.num("duration");
        status.volume = static_cast<int>(v.num("volume", -1));
        status.muted = v.flag("muted");
        status.tracks.clear();
        if (const JsonValue* tracks = v.get("tracks"); tracks && tracks->isArray()) {
            for (const auto& t : tracks->items) {
                TrackInfo ti;
                ti.type = t.str("type") == "audio" ? TrackInfo::Type::Audio : TrackInfo::Type::Subtitle;
                ti.id = static_cast<int>(t.num("id"));
                ti.lang = t.str("lang");
                ti.title = t.str("title");
                ti.codec = t.str("codec");
                ti.selected = t.flag("selected");
                ti.external = t.flag("external");
                status.tracks.push_back(std::move(ti));
            }
        }
        status.speed = v.num("speed", 1.0);
        status.subtitleScale = v.num("subScale", 1.0);
        status.subtitleDelay = v.num("subDelay", 0.0);
        status.caps = IPlayer::Capabilities();
        if (const JsonValue* caps = v.get("caps"); caps && caps->isObject()) {
            status.caps.speed = caps->flag("speed");
            status.caps.subtitleScale = caps->flag("subScale");
            status.caps.subtitleDelay = caps->flag("subDelay");
        }
        if (const JsonValue* sl = v.get("sleep"); sl && sl->isObject()) {
            status.sleep = sleepFromName(sl->str("mode"));
            status.sleepRemaining = static_cast<int>(sl->num("remaining"));
        }
        // Cola de otro PintaCast anunciada por el TV.
        const JsonValue* q = v.get("queue");
        if (q && q->isObject() && !q->str("url").empty() && q->str("id") != instanceId) {
            remote.missingSince = 0;
            followRemote(q->str("id"), q->str("name"), q->str("url"));
        } else if (!remote.url.empty()) {
            // Entre un elemento y el siguiente el anuncio desaparece un momento: se espera.
            if (!remote.missingSince) remote.missingSince = util::nowMs();
            else if (util::nowMs() - remote.missingSince > 8000) dropRemote();
        }

        // Fin natural del contenido (contador de PintaTV): avanza la cola si era nuestro.
        const long long ended = static_cast<long long>(v.num("ended", -1));
        const bool ours = current >= 0 && !uri.empty() &&
                          (uri == currentUrl || (!currentToken.empty() && uri.find(currentToken) != std::string::npos));
        if (ended >= 0) {
            const bool advance = lastEnded >= 0 && ended > lastEnded && ours;
            lastEnded = ended;
            if (advance && !remoteActive()) {
                if (current + 1 < static_cast<int>(queue.size())) {
                    log::info(kTag, "Fin del elemento " + std::to_string(current + 1) + ": siguiente");
                    applyState(transportFromVtv(v.str("state"), true), uri);
                    playIndex(current + 1);
                    return;
                }
                log::info(kTag, "Fin de la cola");
            }
        }
        applyState(transportFromVtv(v.str("state"), !uri.empty()), uri);
    }

    // =========================================================================
    // Cola compartida
    // =========================================================================
    /// ¿Se está mostrando y manejando la cola de otro PintaCast?
    bool remoteActive() const { return !forceLocal && remote.open && !remote.url.empty(); }

    /// Avisa a PintaTV de que la cola del contenido actual está aquí.
    void announceOwner()
    {
        if (!ws || !wsOpen || current < 0 || currentUrl.empty() || ownerUrl.empty()) return;
        JsonWriter w;
        w.beginObject()
            .key("cmd").value("owner")
            .key("id").value(instanceId)
            .key("name").value(name)
            .key("url").value(ownerUrl)
            .key("uri").value(currentUrl)
            .endObject();
        ws->sendText(w.str());
    }

    std::string queueJson() const
    {
        JsonWriter w;
        w.beginObject();
        w.key("type").value("queue");
        w.key("id").value(instanceId);
        w.key("name").value(name);
        w.key("current").value(current);
        w.key("items").beginArray();
        for (const auto& it : queue) {
            w.beginObject();
            w.key("title").value(it.title);
            w.key("kind").value(it.isLocal() ? "file" : "url");
            w.key("subtitles").value(it.subtitleCount());
            w.endObject();
        }
        w.endArray();
        w.endObject();
        return w.str();
    }

    void broadcastQueue()
    {
        if (queueClients.empty()) return;
        const std::string j = queueJson();
        const auto copy = queueClients;
        for (const auto& c : copy) c->sendText(j);
    }

    /// Órdenes de otro PintaCast sobre nuestra cola.
    void onQueueCommand(const WebSocketPtr& c, const std::string& m)
    {
        JsonValue v;
        if (!parseJson(m, v) || !v.isObject()) return;
        const std::string cmd = v.str("cmd");
        log::info(kTag, "Cola: orden \"" + cmd + "\" de " + c->peerAddress());
        // Las órdenes de otros siempre son sobre nuestra cola (aunque estemos siguiendo otra).
        struct Guard {
            bool& f;
            explicit Guard(bool& x) : f(x) { f = true; }
            ~Guard() { f = false; }
        } guard(forceLocal);
        if (cmd == "play") playIndex(static_cast<int>(v.num("index", -1)));
        else if (cmd == "next") next();
        else if (cmd == "previous") previous();
        else if (cmd == "remove") removeFromQueue(static_cast<int>(v.num("index", -1)));
        else if (cmd == "move") moveInQueue(static_cast<int>(v.num("from", -1)), static_cast<int>(v.num("to", -1)));
        else if (cmd == "clear") clearQueue();
        else if (cmd == "add") {
            std::vector<QueueItem> items;
            if (const JsonValue* list = v.get("items"); list && list->isArray()) {
                for (const auto& e : list->items) {
                    if (!e.isObject() || !allowedUrl(e.str("url"))) continue;
                    QueueItem it = QueueItem::fromUrl(e.str("url"), e.str("title"));
                    if (const JsonValue* subs = e.get("subtitles"); subs && subs->isArray())
                        for (const auto& su : subs->items)
                            if (su.type == JsonValue::Type::String && allowedUrl(su.string)) it.subtitleUrls.push_back(su.string);
                    items.push_back(std::move(it));
                    if (items.size() >= 1000) break;
                }
            }
            addToQueue(std::move(items), v.flag("playNow"));
        } else if (cmd == "status") {
            c->sendText(queueJson());
        }
    }

    /// Empieza a seguir la cola de otro PintaCast (o sigue con la misma).
    void followRemote(const std::string& id, const std::string& ownerName, const std::string& url)
    {
        if (remote.url == url && remote.id == id) {
            if (remote.name != ownerName) {
                remote.name = ownerName;
                publishQueue();
            }
            return;
        }
        dropRemote();
        util::Url u;
        if (!util::parseUrl(url, u) || u.scheme != "ws") return;
        // Un anuncio antiguo puede apuntar a nuestra propia dirección (otra ejecución anterior en este equipo).
        if (Device* d = selected(); d && url == "ws" + mediaBase(*d).substr(4) + "/queue") return;
        remote.id = id;
        remote.name = ownerName;
        remote.url = url;
        log::info(kTag, "Cola de " + ownerName + " en " + url);
        connectRemote();
    }

    void connectRemote()
    {
        util::Url u;
        if (remote.url.empty() || remote.ws || !util::parseUrl(remote.url, u)) return;
        const std::string url = remote.url;
        WebSocketConnection::Handlers h;
        h.onOpen = [this, url] {
            if (remote.url != url) return;
            remote.open = true;
            log::info(kTag, "Conectado a la cola de " + remote.name);
        };
        h.onMessage = [this, url](const std::string& msg) {
            if (remote.url == url) onRemoteQueue(msg);
        };
        h.onClose = [this, url] {
            if (remote.url != url) return;
            const bool was = remote.open;
            remote.open = false;
            remote.ws.reset();
            if (was) publishQueue();
            if (!remoteRetry)
                remoteRetry = loop->setTimeout(4000, [this] {
                    remoteRetry = 0;
                    connectRemote();
                });
        };
        remote.ws = WebSocketConnection::connect(*loop, u, std::move(h));
    }

    void dropRemote()
    {
        if (remoteRetry) loop->cancel(remoteRetry);
        remoteRetry = 0;
        const bool was = remoteActive();
        if (remote.ws) remote.ws->close();
        if (!remote.url.empty()) log::info(kTag, "Se deja de seguir la cola de " + remote.name);
        remote = Remote();
        if (was) publishQueue();
    }

    void onRemoteQueue(const std::string& msg)
    {
        JsonValue v;
        if (!parseJson(msg, v) || !v.isObject() || v.str("type") != "queue") return;
        remote.items.clear();
        if (const JsonValue* list = v.get("items"); list && list->isArray()) {
            for (const auto& e : list->items) {
                QueueItem it;
                it.title = e.str("title");
                // Solo para mostrarla: no se puede enviar desde aquí (la reproduce su dueño).
                if (e.str("kind") == "file") it.file.name = it.title;
                else it.url = "remote:";
                it.remoteSubtitles = static_cast<int>(e.num("subtitles"));
                remote.items.push_back(std::move(it));
            }
        }
        remote.current = static_cast<int>(v.num("current", -1));
        if (!v.str("name").empty()) remote.name = v.str("name");
        publishQueue();
    }

    void sendRemote(const JsonWriter& w)
    {
        if (remote.ws && remote.open) remote.ws->sendText(w.str());
    }

    void remoteSimple(const char* cmd)
    {
        JsonWriter w;
        w.beginObject().key("cmd").value(cmd).endObject();
        sendRemote(w);
    }

    /// Base de las URL de nuestros archivos tal como las ve el TV elegido.
    std::string mediaBase(const Device& d)
    {
        sockaddr_in peer{};
        peer.sin_family = AF_INET;
        peer.sin_port = htons(d.location.port);
        uint32_t ip = 0;
        net::parseIp(d.info.address, ip);
        peer.sin_addr.s_addr = ip;
        const std::string host = net::localAddressFor(peer);
        return "http://" + host + ":" + std::to_string(port);
    }

    /// Añade elementos a la cola de otro PintaCast: nuestros archivos se sirven desde aquí.
    void addToRemote(std::vector<QueueItem> items, bool playNow)
    {
        Device* d = selected();
        if (!d) return;
        const std::string base = mediaBase(*d) + "/media/";
        JsonWriter w;
        w.beginObject().key("cmd").value("add").key("playNow").value(playNow).key("items").beginArray();
        for (const auto& it : items) {
            std::string url = it.url;
            if (it.isLocal()) {
                std::string mime = it.mime.empty() ? mimeFromExtension(it.file.name) : it.mime;
                if (mime.empty()) mime = "application/octet-stream";
                url = base + registerFile(it.file, mime, true) + "/" + urlEncodePath(it.file.name);
            }
            if (url.empty()) continue;
            w.beginObject().key("url").value(url).key("title").value(it.title).key("subtitles").beginArray();
            for (const auto& sub : it.subtitles) {
                const std::string m = subtitleMime(sub.name);
                w.value(base + registerFile(sub, m == "text/srt" ? "application/x-subrip" : m, true) + "/" +
                        urlEncodePath(sub.name));
            }
            for (const auto& su : it.subtitleUrls) w.value(su);
            w.endArray().endObject();
        }
        w.endArray().endObject();
        sendRemote(w);
    }

    // =========================================================================
    // Temporizador de apagado
    // =========================================================================
    void cancelLocalSleep()
    {
        if (localSleepTimer) loop->cancel(localSleepTimer);
        localSleepTimer = 0;
        localSleep = Sleep::Off;
        localSleepDeadline = 0;
    }

    void setSleep(Sleep mode, int minutes)
    {
        Device* d = selected();
        if (!d) return;
        if (ws && wsOpen) {
            cancelLocalSleep();
            JsonWriter w;
            w.beginObject().key("cmd").value("sleep").key("mode").value(sleepName(mode));
            if (mode == Sleep::Timer) w.key("minutes").value(minutes);
            w.endObject();
            ws->sendText(w.str());
            return;
        }
        // TV sin PintaTV: lo lleva este transmisor.
        cancelLocalSleep();
        localSleep = mode;
        if (mode == Sleep::Timer) {
            if (minutes <= 0) {
                localSleep = Sleep::Off;
            } else {
                const uint32_t ms = static_cast<uint32_t>(std::min(minutes, 24 * 60)) * 60000u;
                localSleepDeadline = util::nowMs() + ms;
                localSleepTimer = loop->setTimeout(ms, [this] {
                    localSleepTimer = 0;
                    localSleep = Sleep::Off;
                    localSleepDeadline = 0;
                    log::info(kTag, "Temporizador de apagado: parar");
                    stopPlayback();
                    publishStatus();
                });
            }
        }
        publishStatus();
    }

    void sendWs(const char* cmd, double value)
    {
        JsonWriter w;
        w.beginObject().key("cmd").value(cmd).key("value").value(value, 3).endObject();
        if (ws && wsOpen) ws->sendText(w.str());
        groupWs(w.str());
        if (std::string(cmd) == "speed")
            for (auto& kv : followers) kv.second.speedSent = 0;   // La sincronía parte de la nueva velocidad.
    }

    // =========================================================================
    // Grupo («enviar a varios»)
    // =========================================================================
    Device* deviceById(const std::string& id)
    {
        if (id.empty()) return nullptr;
        for (auto& kv : devices)
            if (kv.second.described && kv.second.info.id == id) return &kv.second;
        return nullptr;
    }

    /// El grupo solo acompaña a la cola propia (no en modo «controlar»).
    bool groupActive() const { return !followers.empty() && !remoteActive(); }

    void setGroup(const std::vector<std::string>& ids)
    {
        std::set<std::string> wanted(ids.begin(), ids.end());
        wanted.erase(selectedId);
        wanted.erase(std::string());
        std::vector<std::string> gone;
        for (const auto& kv : followers)
            if (!wanted.count(kv.first)) gone.push_back(kv.first);
        for (const auto& id : gone) removeFollower(id);
        for (const auto& id : wanted) {
            if (followers.count(id)) continue;
            Follower f;
            f.id = id;
            followers[id] = std::move(f);
            const Device* d = deviceById(id);
            log::info(kTag, "Grupo: + " + (d ? d->info.name : id));
            connectFollowerWs(id);
            pollFollower(id);
            // Si ya suena algo nuestro, se une (la sincronía lo lleva a la misma posición).
            if (current >= 0 && !remoteActive() && !currentUrl.empty() &&
                (status.state == "PLAYING" || status.state == "PAUSED_PLAYBACK"))
                loadFollower(id);
        }
        publishStatus();
    }

    void removeFollower(const std::string& id)
    {
        auto it = followers.find(id);
        if (it == followers.end()) return;
        if (it->second.retry) loop->cancel(it->second.retry);
        auto conn = std::move(it->second.ws);
        const Device* d = deviceById(id);
        log::info(kTag, "Grupo: - " + (d ? d->info.name : id));
        followers.erase(it);
        if (conn) conn->close();
    }

    void connectFollowerWs(const std::string& id)
    {
        auto it = followers.find(id);
        Device* d = deviceById(id);
        if (it == followers.end() || !d || !d->hasWs || it->second.ws) return;
        WebSocketConnection::Handlers h;
        h.onOpen = [this, id] {
            auto f = followers.find(id);
            if (f != followers.end()) f->second.wsOpen = true;
        };
        h.onMessage = [this, id](const std::string& m) { onFollowerWs(id, m); };
        h.onClose = [this, id] {
            auto f = followers.find(id);
            if (f == followers.end()) return;
            f->second.wsOpen = false;
            f->second.ws.reset();
            if (!f->second.retry)
                f->second.retry = loop->setTimeout(5000, [this, id] {
                    auto g = followers.find(id);
                    if (g == followers.end()) return;
                    g->second.retry = 0;
                    connectFollowerWs(id);
                });
        };
        it->second.ws = WebSocketConnection::connect(*loop, d->wsUrl, std::move(h));
    }

    void onFollowerWs(const std::string& id, const std::string& m)
    {
        JsonValue v;
        if (!parseJson(m, v) || !v.isObject() || v.str("type") != "status") return;
        auto it = followers.find(id);
        if (it == followers.end()) return;
        Follower& f = it->second;
        f.uri = v.str("uri");
        f.state = transportFromVtv(v.str("state"), !f.uri.empty());
        f.position = v.num("position");
        f.positionAt = util::nowMs();
        f.speed = v.num("speed", 1.0);
        f.reachable = true;
        f.canSpeed = false;
        if (const JsonValue* caps = v.get("caps"); caps && caps->isObject()) f.canSpeed = caps->flag("speed");
    }

    /// Estado de un dispositivo del grupo sin canal PintaTV (SOAP).
    void pollFollower(const std::string& id)
    {
        auto it = followers.find(id);
        if (it == followers.end()) return;
        Device* d = deviceById(id);
        if (!d) {
            it->second.reachable = false;
            return;
        }
        if (it->second.wsOpen || it->second.polling) return;
        it->second.polling = true;
        avtOn(d, "GetTransportInfo", {}, [this, id](bool ok, const Out& o, int) {
            auto f = followers.find(id);
            if (f == followers.end()) return;
            Device* d2 = deviceById(id);
            if (!ok || !d2) {
                f->second.polling = false;
                f->second.reachable = false;
                return;
            }
            const std::string state = o.count("CurrentTransportState") ? o.at("CurrentTransportState") : "";
            avtOn(d2, "GetPositionInfo", {}, [this, id, state](bool ok2, const Out& p, int) {
                auto g = followers.find(id);
                if (g == followers.end()) return;
                Follower& fl = g->second;
                fl.polling = false;
                if (fl.wsOpen) return;   // Mientras tanto se abrió el canal PintaTV: manda ese.
                fl.reachable = true;
                fl.state = state;
                if (ok2) {
                    const double pos = util::parseTime(p.count("RelTime") ? p.at("RelTime") : "");
                    // RelTime va al segundo: la mitad del segundo es la mejor estimación.
                    fl.position = pos > 0 ? pos + 0.5 : 0;
                    fl.positionAt = util::nowMs();
                    fl.uri = p.count("TrackURI") ? std::string(util::trim(p.at("TrackURI"))) : "";
                }
            });
        });
    }

    /// Carga el elemento actual en un dispositivo del grupo (con su propia ruta hasta este equipo).
    void loadFollower(const std::string& id)
    {
        auto it = followers.find(id);
        Device* d = deviceById(id);
        if (it == followers.end() || !d || currentUrl.empty() || current < 0) return;
        const std::string root = mediaBase(*d);
        std::string url = currentUrl, didl = currentDidl;
        if (!currentRoot.empty() && root != currentRoot) {
            url = replaceAll(url, currentRoot, root);
            didl = replaceAll(didl, currentRoot, root);
        }
        Follower& f = it->second;
        if (f.loadIndex != current || f.expectUrl != url) f.loadAttempts = 0;
        ++f.loadAttempts;
        f.loadIndex = current;
        f.expectUrl = url;
        f.loadedAt = util::nowMs();
        f.lastCorrection = f.loadedAt;
        f.offsetKnown = false;
        f.speedSent = 0;
        log::info(kTag, "Grupo: enviando también a " + d->info.name);
        const int index = current;
        // Como con el elegido: algunos TV no aceptan contenido nuevo sin un Stop antes.
        avtOn(d, "Stop", {}, [this, id, url, didl, index](bool, const Out&, int) {
            Device* d2 = deviceById(id);
            if (!d2 || !followers.count(id) || current != index) return;
            avtOn(d2, "SetAVTransportURI", {{"CurrentURI", url}, {"CurrentURIMetaData", didl}},
                  [this, id, index](bool ok, const Out&, int code) {
                      Device* d3 = deviceById(id);
                      if (!d3 || !followers.count(id) || current != index) return;
                      if (!ok) {
                          log::warn(kTag, "Grupo: " + d3->info.name + " no acepta el contenido (" +
                                              std::to_string(code) + ")");
                          return;
                      }
                      avtOn(d3, "Play", {{"Speed", "1"}});
                  });
        });
    }

    /// Orden SOAP sin argumentos (salvo la velocidad de Play) a todo el grupo.
    void groupCmd(const char* action)
    {
        if (!groupActive()) return;
        const uint64_t now = util::nowMs();
        const bool isPlay = std::string(action) == "Play";
        for (auto& kv : followers) {
            Device* d = deviceById(kv.first);
            if (!d) continue;
            kv.second.lastStateFix = now;
            kv.second.lastCorrection = now;
            avtOn(d, action, isPlay ? Args{{"Speed", "1"}} : Args{});
        }
    }

    /// Reenvía una orden del canal PintaTV a los del grupo que lo tienen.
    void groupWs(const std::string& json)
    {
        if (!groupActive()) return;
        for (auto& kv : followers)
            if (kv.second.ws && kv.second.wsOpen) kv.second.ws->sendText(json);
    }

    void seekFollower(Follower& f, double s)
    {
        if (s < 0) s = 0;
        if (f.ws && f.wsOpen) {
            JsonWriter w;
            w.beginObject().key("cmd").value("seek").key("position").value(s, 3).endObject();
            f.ws->sendText(w.str());
        } else if (Device* d = deviceById(f.id)) {
            avtOn(d, "Seek", {{"Unit", "REL_TIME"}, {"Target", util::formatTime(s)}});
        }
        f.position = s;
        f.positionAt = util::nowMs();
    }

    void sendFollowerSpeed(Follower& f, double speed)
    {
        if (!f.ws || !f.wsOpen) return;
        JsonWriter w;
        w.beginObject().key("cmd").value("speed").key("value").value(speed, 3).endObject();
        f.ws->sendText(w.str());
        f.speedSent = speed;
    }

    /// Deja la velocidad de un seguidor igual que la del elegido (si la sincronía la había cambiado).
    void restoreSpeed(Follower& f, double leaderSpeed)
    {
        if (f.speedSent > 0 && std::fabs(f.speedSent - leaderSpeed) > 0.004) sendFollowerSpeed(f, leaderSpeed);
        f.speedSent = 0;
    }

    /// Cada segundo: estado de cada seguidor y corrección del desfase.
    void syncGroup()
    {
        if (followers.empty()) return;
        const uint64_t now = util::nowMs();
        if (status.state != leaderState) {
            leaderState = status.state;
            leaderStateSince = now;
        }
        for (auto& kv : followers) {
            if (!kv.second.wsOpen) {
                connectFollowerWs(kv.first);
                pollFollower(kv.first);
            }
        }
        const double leaderSpeed = (wsOpen && status.speed > 0) ? status.speed : 1.0;
        if (remoteActive() || current < 0) {
            for (auto& kv : followers) kv.second.offsetKnown = false;
            publishStatus();
            return;
        }
        const double lp = estimatePosition(status.position, positionAt, status.state, leaderSpeed, now);
        for (auto& kv : followers) {
            Follower& f = kv.second;
            f.offsetKnown = false;
            Device* d = deviceById(f.id);
            if (!d || !f.reachable) continue;
            const bool ours = !f.uri.empty() && (f.uri == f.expectUrl ||
                                                 (!currentToken.empty() && f.uri.find(currentToken) != std::string::npos));
            if (!ours) {
                // No llegó a cargarlo (o lo perdió): se reintenta, pero sin pelear con otro controlador.
                if (status.state == "PLAYING" && now - f.loadedAt > 15000 && f.loadAttempts < 2) loadFollower(f.id);
                continue;
            }
            if (now - f.loadedAt < 4000 || now - loadedAt < 4000) continue;

            // 1) Mismo estado que el elegido (también si se pausó o paró desde el propio TV).
            if (f.state != status.state && now - leaderStateSince > 1500 && now - f.lastStateFix > 3000) {
                const char* action = nullptr;
                if (status.state == "PLAYING" && (f.state == "PAUSED_PLAYBACK" || f.state == "STOPPED")) action = "Play";
                else if (status.state == "PAUSED_PLAYBACK" && f.state == "PLAYING") action = "Pause";
                else if (status.state == "STOPPED" && (f.state == "PLAYING" || f.state == "PAUSED_PLAYBACK")) action = "Stop";
                if (action) {
                    f.lastStateFix = now;
                    f.lastCorrection = now;
                    avtOn(d, action, std::string(action) == "Play" ? Args{{"Speed", "1"}} : Args{});
                    continue;
                }
            }
            if (status.state != "PLAYING" || f.state != "PLAYING") {
                restoreSpeed(f, leaderSpeed);
                continue;
            }

            // 2) Desfase.
            const double fs = f.wsOpen ? (f.speedSent > 0 ? f.speedSent : f.speed) : 1.0;
            const double diff = estimatePosition(f.position, f.positionAt, f.state, fs, now) - lp;
            f.offset = diff;
            f.offsetKnown = true;
            const bool fine = wsOpen && f.wsOpen;   // Los dos informan de la posición con décimas.
            if (fine && f.canSpeed && std::fabs(diff) <= kSyncSpeedRange) {
                // Control proporcional sobre la velocidad: sin cortes ni saltos.
                const double adj =
                    std::fabs(diff) < kSyncDeadband ? 0.0 : std::clamp(-kSyncGain * diff, -kSyncMaxAdjust, kSyncMaxAdjust);
                const double want = leaderSpeed * (1.0 + adj);
                const double curSpeed = f.speedSent > 0 ? f.speedSent : f.speed;
                if (std::fabs(want - curSpeed) > 0.004) sendFollowerSpeed(f, want);
                continue;
            }
            const double tol = fine ? (f.canSpeed ? kSyncSpeedRange : 0.5) : kSyncCoarse;
            if (std::fabs(diff) > tol && now - f.lastCorrection > (fine ? 3000u : 15000u)) {
                restoreSpeed(f, leaderSpeed);
                log::info(kTag, "Grupo: " + d->info.name + " desfasado " + std::to_string(diff) + " s: salto");
                seekFollower(f, lp + (fine ? kSyncSeekLeadFine : kSyncSeekLeadCoarse));
                f.lastCorrection = now;
            }
        }
        publishStatus();
    }

    // =========================================================================
    // SOAP
    // =========================================================================
    void soap(const std::string& control, const char* type, const std::string& action, const Args& args,
              std::function<void(bool ok, const Out& out, int errorCode)> done)
    {
        util::Url url;
        if (control.empty() || !util::parseUrl(control, url)) {
            if (done) done(false, {}, 0);
            return;
        }
        std::string body = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                           "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                           "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" +
                           action + " xmlns:u=\"" + type + "\">";
        for (const auto& kv : args) body += "<" + kv.first + ">" + util::xmlEscape(kv.second) + "</" + kv.first + ">";
        body += "</u:" + action + "></s:Body></s:Envelope>";
        HttpHeaders h;
        h.set("Content-Type", "text/xml; charset=\"utf-8\"");
        h.set("SOAPACTION", "\"" + std::string(type) + "#" + action + "\"");
        httpRequestAsync(*loop, url, "POST", h, body, [done, action](const HttpClientResponse& r) {
            Out out;
            int code = 0;
            XmlNode root;
            const bool parsed = !r.body.empty() && parseXml(r.body, root);
            if (r.status == 200 && parsed) {
                if (const XmlNode* resp = root.find(action + "Response"))
                    for (const auto& c : resp->children) out[c.name] = c.text;
                if (done) done(true, out, 0);
                return;
            }
            if (parsed) {
                long long c = 0;
                if (const XmlNode* e = root.find("errorCode")) util::parseInt(e->text, c);
                code = static_cast<int>(c);
            }
            log::debug(kTag, action + " -> HTTP " + std::to_string(r.status) + " error " + std::to_string(code));
            if (done) done(false, out, code);
        });
    }

    void avt(const std::string& action, Args args, std::function<void(bool, const Out&, int)> done = nullptr)
    {
        avtOn(selected(), action, std::move(args), std::move(done));
    }

    void avtOn(Device* d, const std::string& action, Args args, std::function<void(bool, const Out&, int)> done = nullptr)
    {
        if (!d) {
            if (done) done(false, {}, 0);
            return;
        }
        args.insert(args.begin(), std::make_pair(std::string("InstanceID"), std::string("0")));
        soap(d->avtControl, kAVT, action, args, std::move(done));
    }

    void rc(const std::string& action, Args args, std::function<void(bool, const Out&, int)> done = nullptr)
    {
        Device* d = selected();
        if (!d || d->rcControl.empty()) {
            if (done) done(false, {}, 0);
            return;
        }
        args.insert(args.begin(), std::make_pair(std::string("InstanceID"), std::string("0")));
        soap(d->rcControl, kRC, action, args, std::move(done));
    }

    // =========================================================================
    // Estado
    // =========================================================================
    void poll()
    {
        Device* d = selected();
        if (!d || wsOpen || polling) return;
        polling = true;
        const std::string id = d->info.id;
        avt("GetTransportInfo", {}, [this, id](bool ok, const Out& o, int) {
            if (selectedId != id) {
                polling = false;
                return;
            }
            if (!ok) {
                polling = false;
                status.reachable = false;
                publishStatus();
                return;
            }
            const std::string state = o.count("CurrentTransportState") ? o.at("CurrentTransportState") : "";
            avt("GetPositionInfo", {}, [this, id, state](bool ok2, const Out& p, int) {
                if (selectedId != id) {
                    polling = false;
                    return;
                }
                std::string uri;
                if (ok2) {
                    const double pos = util::parseTime(p.count("RelTime") ? p.at("RelTime") : "");
                    const double dur = util::parseTime(p.count("TrackDuration") ? p.at("TrackDuration") : "");
                    status.position = pos > 0 ? pos : 0;
                    positionAt = util::nowMs();
                    status.duration = dur > 0 ? dur : 0;
                    uri = p.count("TrackURI") ? std::string(util::trim(p.at("TrackURI"))) : "";
                }
                status.reachable = true;
                if (++pollCount % 3 == 1) {
                    rc("GetVolume", {{"Channel", "Master"}}, [this, id](bool ok3, const Out& v, int) {
                        long long vol = -1;
                        if (ok3 && selectedId == id && v.count("CurrentVolume") && util::parseInt(v.at("CurrentVolume"), vol))
                            status.volume = static_cast<int>(vol);
                    });
                    rc("GetMute", {{"Channel", "Master"}}, [this, id](bool ok4, const Out& v, int) {
                        if (ok4 && selectedId == id && v.count("CurrentMute"))
                            status.muted = v.at("CurrentMute") == "1" || util::iequals(v.at("CurrentMute"), "true");
                    });
                }
                polling = false;
                applyState(state, uri);
            });
        });
    }

    /// Nuevo estado del dispositivo: detecta contenido ajeno y el final de cada elemento de la cola.
    void applyState(const std::string& state, const std::string& uri)
    {
        status.state = state;
        // Justo después de enviar, el TV aún puede informar del contenido anterior: se espera un poco.
        if (current >= 0 && !uri.empty() && uri != currentUrl &&
            (currentToken.empty() || uri.find(currentToken) == std::string::npos) && util::nowMs() - loadedAt > 5000) {
            // Otro controlador cambió el contenido: ya no es nuestra cola.
            current = -1;
            currentUrl.clear();
            currentToken.clear();
            publishQueue();
        }
        if (current >= 0 && !wsOpen) {
            // TV sin canal PintaTV: el final se deduce (PLAYING → STOPPED sin Stop de este transmisor).
            if (state == "PLAYING") {
                seenPlaying = true;
            } else if ((state == "STOPPED" || state == "NO_MEDIA_PRESENT") && seenPlaying && !userStopped &&
                       util::nowMs() - loadedAt > 3000) {
                seenPlaying = false;
                if (localSleep == Sleep::AfterCurrent) {
                    log::info(kTag, "Temporizador de apagado: fin del elemento, la cola no avanza");
                    cancelLocalSleep();
                } else if (current + 1 < static_cast<int>(queue.size())) {
                    log::info(kTag, "Fin del elemento " + std::to_string(current + 1) + ": siguiente");
                    playIndex(current + 1);
                    return;
                }
            }
        }
        publishStatus();
    }

    void publishStatus()
    {
        status.current = remoteActive() ? remote.current : current;
        status.group.clear();
        for (const auto& kv : followers) {
            GroupMember g;
            g.id = kv.first;
            const Device* d = deviceById(kv.first);
            g.name = d ? d->info.name : kv.first;
            g.pintaTV = kv.second.wsOpen;
            g.reachable = d && kv.second.reachable;
            g.state = kv.second.state;
            g.offsetKnown = kv.second.offsetKnown;
            g.offset = kv.second.offset;
            const double tol = (wsOpen && kv.second.wsOpen) ? kSyncFineTolerance : kSyncCoarse;
            g.synced = g.offsetKnown && std::fabs(g.offset) <= tol;
            status.group.push_back(std::move(g));
        }
        std::sort(status.group.begin(), status.group.end(),
                  [](const GroupMember& a, const GroupMember& b) { return a.name < b.name; });
        if (!selectedId.empty() && wsOpen) status.reachable = true;
        if (!wsOpen) {
            // Sin PintaTV: el temporizador lo lleva este transmisor; los ajustes no están disponibles.
            status.caps = IPlayer::Capabilities();
            status.sleep = localSleep;
            status.sleepRemaining = 0;
            if (localSleep == Sleep::Timer && localSleepDeadline > util::nowMs())
                status.sleepRemaining = static_cast<int>((localSleepDeadline - util::nowMs() + 999) / 1000);
        }
        if (statusCb) statusCb(status);
    }

    void publishQueue()
    {
        broadcastQueue();
        if (!queueCb) return;
        if (remoteActive()) {
            QueueInfo info;
            info.remote = true;
            info.ownerName = remote.name;
            queueCb(remote.items, remote.current, info);
        } else {
            queueCb(queue, current, QueueInfo());
        }
    }

    void setError(const std::string& key, const std::string& detail)
    {
        status.error = key;
        status.errorDetail = detail;
        log::warn(kTag, key + " " + detail);
        publishStatus();
    }

    // =========================================================================
    // Archivos servidos
    // =========================================================================
    /// @p pinned: no caduca (archivos añadidos a la cola de otro PintaCast).
    std::string registerFile(const LocalFile& f, const std::string& mime, bool pinned = false)
    {
        const std::string token = randomHex(20);
        Served s;
        s.file = f;
        s.mime = mime;
        s.generation = pinned ? INT_MAX : generation;
        served[token] = std::move(s);
        return token;
    }

    HttpResponse serveMedia(const HttpRequest& req)
    {
        // /media/<token>/<nombre>
        const std::string rest = req.path.substr(7);
        const std::string token = rest.substr(0, rest.find('/'));
        auto it = served.find(token);
        if (it == served.end()) return HttpResponse::make(404, "Not Found");
        std::shared_ptr<FileSource> src = it->second.file.source;
        if (!src) src = openFileSource(it->second.file.path);
        if (!src) {
            log::warn(kTag, "No se puede leer " + it->second.file.name);
            return HttpResponse::make(404, "Not Found");
        }
        HttpResponse r = HttpResponse::serveFile(req, src, it->second.mime);
        if (!it->second.captionUrl.empty() && !req.headers.value("getCaptionInfo.sec").empty())
            r.headers.set("CaptionInfo.sec", it->second.captionUrl);
        log::debug(kTag, req.peerAddress + " " + req.method + " " + it->second.file.name + " [" +
                             req.headers.value("Range") + "] -> " + std::to_string(r.status));
        return r;
    }

    // =========================================================================
    // Cola y reproducción
    // =========================================================================
    void playIndex(int index)
    {
        Device* d = selected();
        if (!d) {
            setError("error.no_device", "");
            return;
        }
        if (remoteActive()) {
            JsonWriter w;
            w.beginObject().key("cmd").value("play").key("index").value(index).endObject();
            return sendRemote(w);
        }
        if (index < 0 || index >= static_cast<int>(queue.size())) return;
        const QueueItem& item = queue[static_cast<size_t>(index)];

        // Dirección local por la que el TV llega a este equipo.
        const std::string root = mediaBase(*d);
        const std::string base = root + "/media/";
        ownerUrl = "ws" + root.substr(4) + "/queue";

        // Los archivos de cargas anteriores (salvo la última) dejan de servirse.
        ++generation;
        for (auto it = served.begin(); it != served.end();) {
            if (it->second.generation < generation - 1) it = served.erase(it);
            else ++it;
        }

        std::string url, token;
        std::string mime = item.mime;
        if (item.isLocal()) {
            if (mime.empty()) mime = mimeFromExtension(item.file.name);
            if (mime.empty()) mime = "application/octet-stream";
            token = registerFile(item.file, mime);
            url = base + token + "/" + urlEncodePath(item.file.name);
        } else {
            url = item.url;
        }
        std::vector<std::pair<std::string, std::string>> subs; // (url, mime)
        for (const auto& s : item.subtitles) {
            const std::string m = subtitleMime(s.name);
            const std::string t = registerFile(s, m == "text/srt" ? "application/x-subrip" : m);
            subs.emplace_back(base + t + "/" + urlEncodePath(s.name), m);
        }
        for (const auto& u : item.subtitleUrls) subs.emplace_back(u, subtitleMime(lastSegment(u)));
        if (!token.empty() && !subs.empty()) served[token].captionUrl = subs.front().first;

        // DIDL-Lite con el contenido y los subtítulos (res adicionales + extensión de Samsung).
        const std::string dlna = "DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000";
        std::string didl =
            "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
            "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\" "
            "xmlns:sec=\"http://www.sec.co.kr/\"><item id=\"1\" parentID=\"0\" restricted=\"1\"><dc:title>" +
            util::xmlEscape(item.title) + "</dc:title><upnp:class>" + upnpClass(mime) + "</upnp:class>" +
            "<res protocolInfo=\"http-get:*:" + (mime.empty() ? std::string("*") : mime) + ":" +
            (item.isLocal() ? dlna : std::string("*")) + "\">" + util::xmlEscape(url) + "</res>";
        for (const auto& s : subs)
            didl += "<res protocolInfo=\"http-get:*:" + s.second + ":*\">" + util::xmlEscape(s.first) + "</res>";
        for (const auto& s : subs) {
            const std::string ext = s.second == "text/vtt" ? "vtt" : (s.second == "text/x-ssa" ? "ass" : "srt");
            didl += "<sec:CaptionInfoEx sec:type=\"" + ext + "\">" + util::xmlEscape(s.first) + "</sec:CaptionInfoEx>";
        }
        didl += "</item></DIDL-Lite>";

        current = index;
        currentUrl = url;
        currentToken = token;
        currentDidl = didl;
        currentRoot = root;
        seenPlaying = false;
        userStopped = false;
        loadedAt = util::nowMs();
        status.tracks.clear();
        status.error.clear();
        status.errorDetail.clear();
        status.position = 0;
        status.duration = 0;
        publishQueue();
        publishStatus();
        log::info(kTag, "Enviando [" + std::to_string(index + 1) + "/" + std::to_string(queue.size()) + "] " +
                            item.title + " -> " + d->info.name);
        for (auto& kv : followers) loadFollower(kv.first);

        const std::string id = d->info.id;
        auto load = [this, id, url, didl, index]() {
            avt("SetAVTransportURI", {{"CurrentURI", url}, {"CurrentURIMetaData", didl}},
                [this, id, index](bool ok, const Out&, int code) {
                    if (selectedId != id || current != index) return;
                    if (!ok) {
                        setError("error.load", code ? std::to_string(code) : "");
                        return;
                    }
                    announceOwner();
                    avt("Play", {{"Speed", "1"}}, [this](bool ok2, const Out&, int code2) {
                        if (!ok2) setError("error.play", code2 ? std::to_string(code2) : "");
                    });
                });
        };
        // Algunos TV no aceptan contenido nuevo mientras reproducen: primero Stop.
        if (status.state == "PLAYING" || status.state == "PAUSED_PLAYBACK" || status.state == "TRANSITIONING")
            avt("Stop", {}, [load](bool, const Out&, int) { load(); });
        else
            load();
    }

    void play()
    {
        if (!selected()) {
            setError("error.no_device", "");
            return;
        }
        if (remoteActive()) {
            const bool idle = status.state.empty() || status.state == "NO_MEDIA_PRESENT";
            if (idle && !remote.items.empty()) {
                JsonWriter w;
                w.beginObject().key("cmd").value("play").key("index").value(remote.current < 0 ? 0 : remote.current).endObject();
                sendRemote(w);
            } else {
                avt("Play", {{"Speed", "1"}});
            }
            return;
        }
        // Si no hay nada nuestro cargado (o terminó), se empieza por la cola.
        const bool idle = status.state.empty() || status.state == "NO_MEDIA_PRESENT" ||
                          (status.state == "STOPPED" && current < 0);
        if ((current < 0 || idle) && !queue.empty()) {
            playIndex(current < 0 ? 0 : current);
            return;
        }
        userStopped = false;
        avt("Play", {{"Speed", "1"}});
        groupCmd("Play");
    }

    void pause()
    {
        avt("Pause", {});
        groupCmd("Pause");
    }

    void togglePause()
    {
        if (status.state == "PLAYING" || status.state == "TRANSITIONING") pause();
        else play();
    }

    void stopPlayback()
    {
        userStopped = true;
        avt("Stop", {});
        groupCmd("Stop");
    }

    void next()
    {
        if (remoteActive()) return remoteSimple("next");
        if (current + 1 < static_cast<int>(queue.size())) playIndex(current + 1);
    }

    void previous()
    {
        if (remoteActive()) return remoteSimple("previous");
        if (status.position > 5 || current <= 0) seek(0);
        else playIndex(current - 1);
    }

    void seek(double s)
    {
        if (s < 0) s = 0;
        status.position = s;
        positionAt = util::nowMs();
        if (ws && wsOpen) {
            // PintaTV: con decimales (SOAP solo admite segundos enteros).
            JsonWriter w;
            w.beginObject().key("cmd").value("seek").key("position").value(s, 3).endObject();
            ws->sendText(w.str());
        } else {
            avt("Seek", {{"Unit", "REL_TIME"}, {"Target", util::formatTime(s)}});
        }
        if (groupActive()) {
            for (auto& kv : followers) {
                kv.second.lastCorrection = positionAt;
                seekFollower(kv.second, s);
            }
        }
    }

    void setVolume(int v)
    {
        v = std::clamp(v, 0, 100);
        status.volume = v;
        rc("SetVolume", {{"Channel", "Master"}, {"DesiredVolume", std::to_string(v)}});
    }

    void setMute(bool m)
    {
        status.muted = m;
        rc("SetMute", {{"Channel", "Master"}, {"DesiredMute", m ? "1" : "0"}});
    }

    void selectTrack(TrackInfo::Type type, int id)
    {
        if (!ws || !wsOpen) return;
        JsonWriter w;
        w.beginObject().key("cmd").value(type == TrackInfo::Type::Audio ? "audio" : "subtitle").key("id").value(id).endObject();
        ws->sendText(w.str());
        groupWs(w.str());   // Mismo archivo: las pistas tienen los mismos números.
    }

    void addToQueue(std::vector<QueueItem> items, bool playNow)
    {
        if (items.empty()) return;
        if (remoteActive()) return addToRemote(std::move(items), playNow);
        const int first = static_cast<int>(queue.size());
        for (auto& i : items) queue.push_back(std::move(i));
        publishQueue();
        if (playNow) playIndex(first);
    }

    void removeFromQueue(int index)
    {
        if (remoteActive()) {
            JsonWriter w;
            w.beginObject().key("cmd").value("remove").key("index").value(index).endObject();
            return sendRemote(w);
        }
        if (index < 0 || index >= static_cast<int>(queue.size())) return;
        queue.erase(queue.begin() + index);
        if (index < current) --current;
        else if (index == current) {
            current = -1; // lo que suena sigue sonando, pero ya no es de la cola
            currentToken.clear();
            currentUrl.clear();
        }
        publishQueue();
        publishStatus();
    }

    void moveInQueue(int from, int to)
    {
        if (remoteActive()) {
            JsonWriter w;
            w.beginObject().key("cmd").value("move").key("from").value(from).key("to").value(to).endObject();
            return sendRemote(w);
        }
        const int n = static_cast<int>(queue.size());
        if (from < 0 || from >= n || to < 0 || to >= n || from == to) return;
        QueueItem item = std::move(queue[static_cast<size_t>(from)]);
        queue.erase(queue.begin() + from);
        queue.insert(queue.begin() + to, std::move(item));
        if (current == from) current = to;
        else if (from < current && to >= current) --current;
        else if (from > current && to <= current) ++current;
        publishQueue();
        publishStatus();
    }

    void clearQueue()
    {
        if (remoteActive()) return remoteSimple("clear");
        queue.clear();
        current = -1;
        currentUrl.clear();
        currentToken.clear();
        publishQueue();
        publishStatus();
    }
};

// =============================================================================
// Sender (fachada: todo se encola en el hilo del núcleo)
// =============================================================================
Sender::Sender() : impl_(std::make_unique<Impl>()) {}

Sender::~Sender() { stop(); }

void Sender::setCallbacks(DevicesCallback devices, StatusCallback status, QueueCallback queue)
{
    impl_->devicesCb = std::move(devices);
    impl_->statusCb = std::move(status);
    impl_->queueCb = std::move(queue);
}

bool Sender::start(uint16_t httpPort) { return impl_->running ? true : impl_->start(httpPort); }
void Sender::stop() { impl_->stop(); }
bool Sender::running() const { return impl_->running; }

void Sender::refresh() { impl_->post([this] { impl_->search(); }); }
void Sender::selectDevice(const std::string& id) { impl_->post([this, id] { impl_->selectDevice(id); }); }
void Sender::setGroup(const std::vector<std::string>& ids) { impl_->post([this, ids] { impl_->setGroup(ids); }); }

void Sender::addToQueue(std::vector<QueueItem> items, bool playNow)
{
    auto shared = std::make_shared<std::vector<QueueItem>>(std::move(items));
    impl_->post([this, shared, playNow] { impl_->addToQueue(std::move(*shared), playNow); });
}
void Sender::removeFromQueue(int index) { impl_->post([this, index] { impl_->removeFromQueue(index); }); }
void Sender::moveInQueue(int from, int to) { impl_->post([this, from, to] { impl_->moveInQueue(from, to); }); }
void Sender::clearQueue() { impl_->post([this] { impl_->clearQueue(); }); }
void Sender::playIndex(int index) { impl_->post([this, index] { impl_->playIndex(index); }); }

void Sender::play() { impl_->post([this] { impl_->play(); }); }
void Sender::pause() { impl_->post([this] { impl_->pause(); }); }
void Sender::togglePause() { impl_->post([this] { impl_->togglePause(); }); }
void Sender::stopPlayback() { impl_->post([this] { impl_->stopPlayback(); }); }
void Sender::next() { impl_->post([this] { impl_->next(); }); }
void Sender::previous() { impl_->post([this] { impl_->previous(); }); }
void Sender::seek(double s) { impl_->post([this, s] { impl_->seek(s); }); }
void Sender::seekBy(double d) { impl_->post([this, d] { impl_->seek(impl_->status.position + d); }); }
void Sender::setVolume(int v) { impl_->post([this, v] { impl_->setVolume(v); }); }
void Sender::setMute(bool m) { impl_->post([this, m] { impl_->setMute(m); }); }
void Sender::selectTrack(TrackInfo::Type t, int id) { impl_->post([this, t, id] { impl_->selectTrack(t, id); }); }
void Sender::setSpeed(double v) { impl_->post([this, v] { impl_->sendWs("speed", v); }); }
void Sender::setSubtitleScale(double v) { impl_->post([this, v] { impl_->sendWs("subScale", v); }); }
void Sender::setSubtitleDelay(double v) { impl_->post([this, v] { impl_->sendWs("subDelay", v); }); }
void Sender::setSleep(Sleep mode, int minutes) { impl_->post([this, mode, minutes] { impl_->setSleep(mode, minutes); }); }

void Sender::setName(const std::string& name)
{
    if (!impl_->running) {
        impl_->name = name;
        return;
    }
    impl_->post([this, name] {
        impl_->name = name;
        impl_->announceOwner();
        impl_->broadcastQueue();
    });
}

} // namespace vtv::sender
