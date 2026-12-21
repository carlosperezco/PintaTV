/**
 * @file settings.h
 * @brief Archivos de texto "clave = valor" y carpetas de la aplicación.
 */
#pragma once

#include <filesystem>
#include <map>
#include <string>

namespace vtv {

/**
 * @brief Archivo "clave = valor" en UTF-8. Las líneas que empiezan por '#' son comentarios.
 */
class KeyValueFile {
public:
    bool load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file, const std::string& header = {}) const;

    bool has(const std::string& key) const;
    std::string get(const std::string& key, const std::string& def = {}) const;
    long long getInt(const std::string& key, long long def) const;
    bool getBool(const std::string& key, bool def) const;

    void set(const std::string& key, const std::string& value);
    void setInt(const std::string& key, long long value);
    void setBool(const std::string& key, bool value);

    const std::map<std::string, std::string>& values() const { return values_; }

private:
    std::map<std::string, std::string> values_;
};

namespace paths {

/**
 * @brief Carpeta de ajustes del usuario; la crea si no existe.
 * Windows: %APPDATA%\\<Organización>\\<App>.  Linux: ~/.config/<organización>/<app>.
 */
std::filesystem::path userConfigDir(const std::string& organization, const std::string& appName);

/// Carpeta del ejecutable (vacía si no se puede saber).
std::filesystem::path executableDir();

} // namespace paths
} // namespace vtv
