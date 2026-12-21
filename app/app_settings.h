/**
 * @file app_settings.h
 * @brief Ajustes del usuario y recursos de la aplicación de PC.
 */
#pragma once

#include "vtvcore/receiver.h"
#include "vtvcore/settings.h"

#include <filesystem>
#include <string>

/// Recursos de la aplicación (config/app.conf, lang/, web/).
struct AppResources {
    std::filesystem::path dir;   ///< Carpeta que contiene config/, lang/ y web/.
    vtv::KeyValueFile appConf;   ///< config/app.conf

    /// Busca los recursos junto al ejecutable o en ../share/<app>.
    bool locate(const std::string& appId);
    std::filesystem::path langFile(const std::string& language) const;
    std::filesystem::path webDir() const { return dir / "web"; }
};

/// Ajustes del usuario (settings.conf en su carpeta de configuración).
struct AppSettings {
    std::string name;            ///< Nombre visible en la red.
    std::string uuid;            ///< Identificador estable del dispositivo.
    int port = 39520;
    std::string language;        ///< "es", "en", "it" o vacío (idioma del sistema).
    std::string bindAddress;     ///< Vacío = todas las interfaces.
    bool fullscreenOnPlay = true;
    bool startFullscreen = false;
    int volume = 100;

    std::filesystem::path file;

    /// Carga (o crea) los ajustes. Genera el UUID la primera vez.
    void load(const std::filesystem::path& configDir, const AppResources& res);
    bool save() const;
    /// Idioma efectivo (el elegido o el del sistema).
    std::string effectiveLanguage() const;
    /// Configuración del núcleo a partir de estos ajustes.
    vtv::CoreConfig coreConfig(const AppResources& res) const;
};
