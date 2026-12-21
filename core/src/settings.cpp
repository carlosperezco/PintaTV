/**
 * @file settings.cpp
 * @brief Archivos "clave = valor" y carpetas de la aplicación.
 */
#include "vtvcore/settings.h"
#include "vtvcore/util.h"

#include <cstdlib>
#include <system_error>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <climits>
#  include <unistd.h>
#endif

namespace vtv {

bool KeyValueFile::load(const std::filesystem::path& file)
{
    std::string data;
    if (!util::readFile(file, data)) return false;
    for (std::string_view line : util::split(data, '\n')) {
        line = util::trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string key(util::trim(line.substr(0, eq)));
        if (key.empty()) continue;
        values_[key] = std::string(util::trim(line.substr(eq + 1)));
    }
    return true;
}

bool KeyValueFile::save(const std::filesystem::path& file, const std::string& header) const
{
    std::string out;
    if (!header.empty()) {
        for (std::string_view l : util::split(header, '\n')) {
            out += "# ";
            out += l;
            out += '\n';
        }
        out += '\n';
    }
    for (const auto& kv : values_) {
        out += kv.first;
        out += " = ";
        out += kv.second;
        out += '\n';
    }
    return util::writeFileAtomic(file, out);
}

bool KeyValueFile::has(const std::string& key) const { return values_.count(key) != 0; }

std::string KeyValueFile::get(const std::string& key, const std::string& def) const
{
    auto it = values_.find(key);
    return it == values_.end() ? def : it->second;
}

long long KeyValueFile::getInt(const std::string& key, long long def) const
{
    long long v = 0;
    auto it = values_.find(key);
    return (it != values_.end() && util::parseInt(it->second, v)) ? v : def;
}

bool KeyValueFile::getBool(const std::string& key, bool def) const
{
    auto it = values_.find(key);
    if (it == values_.end()) return def;
    const std::string v = util::toLower(it->second);
    if (v == "1" || v == "true" || v == "yes" || v == "si" || v == "on") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off") return false;
    return def;
}

void KeyValueFile::set(const std::string& key, const std::string& value)
{
    // Los valores son de una sola línea.
    std::string v = value;
    for (char& c : v)
        if (c == '\n' || c == '\r') c = ' ';
    values_[key] = std::string(util::trim(v));
}

void KeyValueFile::setInt(const std::string& key, long long value) { values_[key] = std::to_string(value); }

void KeyValueFile::setBool(const std::string& key, bool value) { values_[key] = value ? "true" : "false"; }

namespace paths {

std::filesystem::path userConfigDir(const std::string& organization, const std::string& appName)
{
    std::filesystem::path dir;
#ifdef _WIN32
    if (const wchar_t* env = _wgetenv(L"APPDATA"); env && *env) {
        dir = std::filesystem::path(env);
    } else {
        dir = executableDir();
    }
    dir /= util::u8path(organization);
    dir /= util::u8path(appName);
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        dir = xdg;
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        dir = std::filesystem::path(home) / ".config";
    } else {
        dir = ".";
    }
    dir /= util::toLower(organization);
    dir /= util::toLower(appName);
#endif
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::filesystem::path executableDir()
{
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof buf / sizeof buf[0]));
    if (n == 0) return {};
    return std::filesystem::path(buf).parent_path();
#else
    char buf[PATH_MAX] = {};
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return {};
    return std::filesystem::path(std::string(buf, static_cast<size_t>(n))).parent_path();
#endif
}

} // namespace paths
} // namespace vtv
