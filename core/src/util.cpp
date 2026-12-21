/**
 * @file util.cpp
 * @brief Implementación de las utilidades generales.
 */
#include "vtvcore/util.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <system_error>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace vtv::util {

// =============================================================================
// Texto
// =============================================================================
static inline char lowerChar(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

std::string toLower(std::string_view s)
{
    std::string r(s);
    for (char& c : r) c = lowerChar(c);
    return r;
}

bool iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lowerChar(a[i]) != lowerChar(b[i])) return false;
    return true;
}

std::string_view trim(std::string_view s)
{
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

bool startsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }

bool istartsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && iequals(s.substr(0, p.size()), p); }

std::vector<std::string_view> split(std::string_view s, char sep)
{
    std::vector<std::string_view> out;
    size_t start = 0;
    for (;;) {
        const size_t pos = s.find(sep, start);
        if (pos == std::string_view::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

std::string urlDecode(std::string_view s)
{
    auto hexValue = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int h = hexValue(s[i + 1]), l = hexValue(s[i + 2]);
            if (h >= 0 && l >= 0) {
                r += static_cast<char>(h * 16 + l);
                i += 2;
                continue;
            }
        }
        r += s[i];
    }
    return r;
}

// =============================================================================
// Números (sin locale)
// =============================================================================
bool parseInt(std::string_view s, long long& out)
{
    s = trim(s);
    if (s.empty()) return false;
    bool neg = false;
    size_t i = 0;
    if (s[0] == '+' || s[0] == '-') { neg = s[0] == '-'; i = 1; }
    if (i >= s.size()) return false;
    long long v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        if (v > (9223372036854775807LL - 9) / 10) return false;
        v = v * 10 + (s[i] - '0');
    }
    out = neg ? -v : v;
    return true;
}

bool parseDouble(std::string_view s, double& out)
{
    s = trim(s);
    if (s.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') { neg = s[i] == '-'; ++i; }
    double v = 0.0;
    bool digits = false;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') { v = v * 10.0 + (s[i] - '0'); ++i; digits = true; }
    if (i < s.size() && s[i] == '.') {
        ++i;
        double scale = 0.1;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') { v += (s[i] - '0') * scale; scale *= 0.1; ++i; digits = true; }
    }
    if (!digits) return false;
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        bool eneg = false;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) { eneg = s[i] == '-'; ++i; }
        int e = 0;
        bool edigits = false;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') { if (e < 400) e = e * 10 + (s[i] - '0'); ++i; edigits = true; }
        if (!edigits) return false;
        v *= std::pow(10.0, eneg ? -e : e);
    }
    if (i != s.size()) return false;
    out = neg ? -v : v;
    return std::isfinite(out);
}

std::string formatDouble(double v, int decimals)
{
    if (!std::isfinite(v)) return "0";
    if (decimals < 0) decimals = 0;
    if (decimals > 9) decimals = 9;
    long long scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    const bool neg = v < 0;
    const double av = std::fabs(v);
    if (av > 9.0e15 / static_cast<double>(scale)) return neg ? "-0" : "0"; // fuera de rango razonable
    const long long scaled = static_cast<long long>(std::llround(av * static_cast<double>(scale)));
    std::string r = std::to_string(scaled / scale);
    if (decimals > 0) {
        std::string frac = std::to_string(scaled % scale);
        r += '.';
        r.append(static_cast<size_t>(decimals) - frac.size(), '0');
        r += frac;
    }
    if (neg && scaled != 0) r.insert(r.begin(), '-');
    return r;
}

// =============================================================================
// Tiempo
// =============================================================================
std::string formatTime(double seconds)
{
    if (!(seconds > 0)) seconds = 0;
    const long long total = static_cast<long long>(seconds);
    const long long h = total / 3600, m = (total / 60) % 60, s = total % 60;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", h, m, s);
    return buf;
}

double parseTime(std::string_view s)
{
    s = trim(s);
    if (s.empty()) return -1;
    const auto parts = split(s, ':');
    if (parts.size() > 3) return -1;
    double total = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
        double v = 0;
        if (!parseDouble(parts[i], v) || v < 0) return -1;
        // Solo el último campo puede tener fracción.
        if (i + 1 < parts.size() && parts[i].find('.') != std::string_view::npos) return -1;
        total = total * 60.0 + v;
    }
    return total;
}

uint64_t nowMs()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

std::string httpDate()
{
    static const char* const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const std::time_t t = std::time(nullptr);
    std::tm g{};
#ifdef _WIN32
    gmtime_s(&g, &t);
#else
    gmtime_r(&t, &g);
#endif
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s, %02d %s %04d %02d:%02d:%02d GMT", days[g.tm_wday % 7], g.tm_mday,
                  months[g.tm_mon % 12], g.tm_year + 1900, g.tm_hour, g.tm_min, g.tm_sec);
    return buf;
}

// =============================================================================
// Aleatorios
// =============================================================================
static std::mt19937_64& rng()
{
    thread_local std::mt19937_64 gen([] {
        std::random_device rd;
        const uint64_t seed = (static_cast<uint64_t>(rd()) << 32) ^ rd() ^
                              static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
        return seed;
    }());
    return gen;
}

uint32_t randomInt(uint32_t lo, uint32_t hi)
{
    if (hi <= lo) return lo;
    std::uniform_int_distribution<uint32_t> d(lo, hi);
    return d(rng());
}

std::string makeUuid()
{
    uint8_t b[16];
    const uint64_t a = rng()(), c = rng()();
    std::memcpy(b, &a, 8);
    std::memcpy(b + 8, &c, 8);
    b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
    b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
    static const char hex[] = "0123456789abcdef";
    std::string r;
    r.reserve(36);
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) r += '-';
        r += hex[b[i] >> 4];
        r += hex[b[i] & 15];
    }
    return r;
}

// =============================================================================
// Codificaciones
// =============================================================================
std::string base64Encode(const void* data, size_t len)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto* p = static_cast<const uint8_t*>(data);
    std::string r;
    r.reserve((len + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < len; i += 3) {
        const uint32_t v = (uint32_t(p[i]) << 16) | (uint32_t(p[i + 1]) << 8) | p[i + 2];
        r += tbl[(v >> 18) & 63]; r += tbl[(v >> 12) & 63]; r += tbl[(v >> 6) & 63]; r += tbl[v & 63];
    }
    if (i < len) {
        uint32_t v = uint32_t(p[i]) << 16;
        if (i + 1 < len) v |= uint32_t(p[i + 1]) << 8;
        r += tbl[(v >> 18) & 63];
        r += tbl[(v >> 12) & 63];
        r += (i + 1 < len) ? tbl[(v >> 6) & 63] : '=';
        r += '=';
    }
    return r;
}

std::array<uint8_t, 20> sha1(const void* data, size_t len)
{
    uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
    const auto* msg = static_cast<const uint8_t*>(data);
    const uint64_t bitLen = static_cast<uint64_t>(len) * 8;

    auto rol = [](uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    auto block = [&](const uint8_t* blk) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(blk[i * 4]) << 24) | (uint32_t(blk[i * 4 + 1]) << 16) | (uint32_t(blk[i * 4 + 2]) << 8) | blk[i * 4 + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else             { f = b ^ c ^ d;                   k = 0xCA62C1D6; }
            const uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    };

    size_t i = 0;
    for (; i + 64 <= len; i += 64) block(msg + i);
    uint8_t tail[128] = {};
    const size_t rem = len - i;
    std::memcpy(tail, msg + i, rem);
    tail[rem] = 0x80;
    const size_t tailLen = (rem + 1 + 8 <= 64) ? 64 : 128;
    for (int k = 0; k < 8; ++k) tail[tailLen - 1 - k] = static_cast<uint8_t>(bitLen >> (8 * k));
    block(tail);
    if (tailLen == 128) block(tail + 64);

    std::array<uint8_t, 20> out{};
    const uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int k = 0; k < 5; ++k) {
        out[k * 4] = static_cast<uint8_t>(hs[k] >> 24);
        out[k * 4 + 1] = static_cast<uint8_t>(hs[k] >> 16);
        out[k * 4 + 2] = static_cast<uint8_t>(hs[k] >> 8);
        out[k * 4 + 3] = static_cast<uint8_t>(hs[k]);
    }
    return out;
}

std::string xmlEscape(std::string_view s)
{
    std::string r;
    r.reserve(s.size() + s.size() / 8);
    for (char c : s) {
        switch (c) {
        case '&': r += "&amp;"; break;
        case '<': r += "&lt;"; break;
        case '>': r += "&gt;"; break;
        case '"': r += "&quot;"; break;
        case '\'': r += "&apos;"; break;
        default: r += c;
        }
    }
    return r;
}

std::string jsonEscape(std::string_view s)
{
    std::string r;
    r.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': r += "\\\""; break;
        case '\\': r += "\\\\"; break;
        case '\n': r += "\\n"; break;
        case '\r': r += "\\r"; break;
        case '\t': r += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                r += buf;
            } else {
                r += static_cast<char>(c);
            }
        }
    }
    return r;
}

void appendUtf8(std::string& out, uint32_t cp)
{
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x110000) {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// =============================================================================
// URL
// =============================================================================
std::string urlScheme(std::string_view text)
{
    const size_t p = text.find("://");
    if (p == std::string_view::npos || p == 0) return {};
    return toLower(text.substr(0, p));
}

bool parseUrl(std::string_view text, Url& url)
{
    text = trim(text);
    const size_t p = text.find("://");
    if (p == std::string_view::npos || p == 0) return false;
    url.scheme = toLower(text.substr(0, p));
    std::string_view rest = text.substr(p + 3);
    const size_t slash = rest.find('/');
    std::string_view hostPort = rest.substr(0, slash);
    url.path = slash == std::string_view::npos ? "/" : std::string(rest.substr(slash));
    // Quita "usuario@" si lo hubiera.
    const size_t at = hostPort.rfind('@');
    if (at != std::string_view::npos) hostPort = hostPort.substr(at + 1);
    const size_t colon = hostPort.rfind(':');
    if (colon != std::string_view::npos && hostPort.find(']') == std::string_view::npos) {
        long long port = 0;
        if (!parseInt(hostPort.substr(colon + 1), port) || port <= 0 || port > 65535) return false;
        url.port = static_cast<uint16_t>(port);
        url.host = std::string(hostPort.substr(0, colon));
    } else {
        url.host = std::string(hostPort);
        url.port = url.scheme == "https" ? 443 : 80;
    }
    return !url.host.empty();
}

// =============================================================================
// Archivos
// =============================================================================
std::filesystem::path u8path(const std::string& utf8)
{
#ifdef _WIN32
    return std::filesystem::path(utf8ToWide(utf8));
#else
    return std::filesystem::path(utf8);
#endif
}

std::string pathToUtf8(const std::filesystem::path& p)
{
#ifdef _WIN32
    return wideToUtf8(p.wstring().c_str());
#else
    return p.string();
#endif
}

bool readFile(const std::filesystem::path& p, std::string& out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff size = f.tellg();
    if (size < 0) return false;
    f.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(size));
    if (size > 0) f.read(&out[0], size);
    return static_cast<bool>(f);
}

bool writeFileAtomic(const std::filesystem::path& p, const std::string& data)
{
    std::filesystem::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, p, ec);
    if (ec) {
        // Algunos sistemas no reemplazan al renombrar: se borra el anterior y se reintenta.
        std::filesystem::remove(p, ec);
        std::filesystem::rename(tmp, p, ec);
    }
    return !ec;
}

#ifdef _WIN32
std::string wideToUtf8(const wchar_t* w)
{
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string r(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &r[0], n, nullptr, nullptr);
    return r;
}

std::wstring utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring r(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &r[0], n);
    return r;
}
#endif

} // namespace vtv::util
