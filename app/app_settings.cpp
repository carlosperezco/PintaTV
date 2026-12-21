/**
 * @file app_settings.cpp
 * @brief Ajustes del usuario y recursos de la aplicación.
 */
#include "app/app_settings.h"
#include "version.h"

#include "vtvcore/i18n.h"
#include "vtvcore/log.h"
#include "vtvcore/net.h"
#include "vtvcore/util.h"

#include <algorithm>
#include <system_error>

bool AppResources::locate(const std::string& appId)
{
    const auto exe = vtv::paths::executableDir();
    const std::filesystem::path candidates[] = {
        exe,
        exe.parent_path() / "share" / appId,
        std::filesystem::current_path(),
    };
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(c / "lang" / "en.lang", ec)) {
            dir = c;
            appConf.load(dir / "config" / "app.conf");
            return true;
        }
    }
    dir = exe;
    return false;
}

std::filesystem::path AppResources::langFile(const std::string& language) const
{
    return dir / "lang" / (language + ".lang");
}

static bool validLanguage(const std::string& l) { return l == "es" || l == "en" || l == "it"; }

void AppSettings::load(const std::filesystem::path& configDir, const AppResources& res)
{
    file = configDir / "settings.conf";
    vtv::KeyValueFile kv;
    const bool existed = kv.load(file);

    std::string host = vtv::net::hostName();
    std::string defName = res.appConf.get("default_name", APP_NAME);
    if (!host.empty()) defName += " (" + host + ")";

    name = kv.get("name", defName);
    if (name.empty()) name = defName;
    uuid = kv.get("uuid");
    if (uuid.size() != 36) uuid = vtv::util::makeUuid();
    port = static_cast<int>(kv.getInt("port", res.appConf.getInt("default_port", 39520)));
    if (port < 1024 || port > 65000) port = 39520;
    language = kv.get("language");
    if (!validLanguage(language)) language.clear();
    bindAddress = kv.get("interface");
    fullscreenOnPlay = kv.getBool("fullscreen_on_play", true);
    startFullscreen = kv.getBool("start_fullscreen", false);
    volume = std::clamp(static_cast<int>(kv.getInt("volume", 100)), 0, 100);

    if (!existed || kv.get("uuid") != uuid) save();
}

bool AppSettings::save() const
{
    vtv::KeyValueFile kv;
    kv.set("name", name);
    kv.set("uuid", uuid);
    kv.setInt("port", port);
    kv.set("language", language);
    kv.set("interface", bindAddress);
    kv.setBool("fullscreen_on_play", fullscreenOnPlay);
    kv.setBool("start_fullscreen", startFullscreen);
    kv.setInt("volume", volume);
    const bool ok = kv.save(file, std::string(APP_NAME) + " — ajustes del usuario (se pueden editar con la aplicación cerrada)");
    if (!ok) vtv::log::warn("app", "No se pudieron guardar los ajustes en " + vtv::util::pathToUtf8(file));
    return ok;
}

std::string AppSettings::effectiveLanguage() const
{
    return language.empty() ? vtv::i18n::systemLanguage() : language;
}

vtv::CoreConfig AppSettings::coreConfig(const AppResources& res) const
{
    vtv::CoreConfig c;
    c.friendlyName = name;
    c.uuid = uuid;
    c.httpPort = static_cast<uint16_t>(port);
    c.bindAddress = bindAddress;
    c.webRoot = vtv::util::pathToUtf8(res.webDir());
    c.appName = APP_NAME;
    c.appVersion = APP_VERSION;
    c.manufacturer = APP_ORGANIZATION;
    c.manufacturerUrl = APP_ORGANIZATION_URL;
    return c;
}
