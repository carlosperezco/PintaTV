/**
 * @file util.h
 * @brief Utilidades generales: texto, tiempo, UUID, SHA-1, base64, URL y archivos.
 *
 * Las conversiones de números NO dependen de la configuración regional (locale):
 * GTK llama a setlocale() y en español o italiano printf/strtod usarían coma decimal,
 * lo que rompería los protocolos.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace vtv::util {

// --- Texto -------------------------------------------------------------------
std::string toLower(std::string_view s);
bool iequals(std::string_view a, std::string_view b);
std::string_view trim(std::string_view s);
bool startsWith(std::string_view s, std::string_view prefix);
bool istartsWith(std::string_view s, std::string_view prefix);
/// Divide por un separador; conserva los campos vacíos.
std::vector<std::string_view> split(std::string_view s, char sep);
/// Deshace los escapes %XX de una URL ("%20" → " "). Los escapes no válidos se dejan tal cual.
std::string urlDecode(std::string_view s);

// --- Números (independientes del locale) --------------------------------------
bool parseInt(std::string_view s, long long& out);
bool parseDouble(std::string_view s, double& out);
/// Número con un número fijo de decimales y punto decimal ("12.500").
std::string formatDouble(double v, int decimals);

// --- Tiempo ------------------------------------------------------------------
/// Formato DLNA "H:MM:SS" (sin fracciones). Valores negativos se tratan como 0.
std::string formatTime(double seconds);
/// Interpreta "H:MM:SS", "H:MM:SS.fff", "MM:SS" o segundos. Devuelve -1 si no es válido.
double parseTime(std::string_view s);
/// Milisegundos de un reloj monótono.
uint64_t nowMs();
/// Fecha HTTP (RFC 1123), siempre en inglés y GMT.
std::string httpDate();

// --- Aleatorios e identificadores --------------------------------------------
uint32_t randomInt(uint32_t lo, uint32_t hi);
/// UUID versión 4 en minúsculas, sin el prefijo "uuid:".
std::string makeUuid();

// --- Codificaciones ----------------------------------------------------------
std::string base64Encode(const void* data, size_t len);
std::array<uint8_t, 20> sha1(const void* data, size_t len);
/// Escapa &, <, >, " y ' para XML.
std::string xmlEscape(std::string_view s);
/// Escapa una cadena para JSON (sin las comillas exteriores).
std::string jsonEscape(std::string_view s);
/// Añade el carácter Unicode cp codificado en UTF-8.
void appendUtf8(std::string& out, uint32_t cp);

// --- URL ---------------------------------------------------------------------
struct Url {
    std::string scheme;   ///< En minúsculas ("http").
    std::string host;
    uint16_t port = 0;
    std::string path;     ///< Incluye la consulta; "/" como mínimo.
};
bool parseUrl(std::string_view text, Url& url);
/// Esquema en minúsculas de una URL ("http", "https"...), o vacío.
std::string urlScheme(std::string_view text);

// --- Archivos ----------------------------------------------------------------
std::filesystem::path u8path(const std::string& utf8);
std::string pathToUtf8(const std::filesystem::path& p);
bool readFile(const std::filesystem::path& p, std::string& out);
/// Escribe en un archivo temporal y lo renombra (no deja archivos a medias).
bool writeFileAtomic(const std::filesystem::path& p, const std::string& data);

#ifdef _WIN32
std::string wideToUtf8(const wchar_t* w);
std::wstring utf8ToWide(const std::string& s);
#endif

} // namespace vtv::util
