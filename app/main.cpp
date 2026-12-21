/**
 * @file main.cpp
 * @brief Punto de entrada: recursos, ajustes, idioma y arranque (con o sin interfaz).
 *
 * Opciones de la línea de órdenes:
 *   --version            Muestra la versión.
 *   --help               Muestra la ayuda.
 *   --list               Lista los receptores (protocolos) disponibles.
 *   --headless           Sin interfaz ni vídeo: reproductor simulado (pruebas de red).
 *   --name "Nombre"      Nombre en la red para esta ejecución (no se guarda).
 *   --port N             Puerto HTTP para esta ejecución (no se guarda).
 *   --verbose            Registro detallado.
 */
#include "app/app_settings.h"
#include "version.h"

#include "vtvcore/core.h"
#include "vtvcore/i18n.h"
#include "vtvcore/log.h"
#include "vtvcore/net.h"
#include "vtvcore/null_player.h"
#include "vtvcore/util.h"

#ifndef VTV_NO_GUI
#  include "gui/main_window.h"
#endif

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace {

struct Options {
    bool headless = false;
    bool verbose = false;
    std::string name;
    int port = 0;
};

std::atomic<bool> g_quit{false};

void onSignal(int) { g_quit = true; }

void printHelp()
{
    std::printf("%s %s\n\n", APP_NAME, APP_VERSION);
    std::printf("  --version         Show the version\n"
                "  --help            Show this help\n"
                "  --list            List the available receivers (protocols)\n"
                "  --headless        No window or video: simulated player (network tests)\n"
                "  --name \"Name\"     Network name for this run (not saved)\n"
                "  --port N          HTTP port for this run (not saved)\n"
                "  --verbose         Detailed log\n");
}

#ifdef _WIN32
/// El ejecutable es de tipo "ventana": si se lanzó desde una consola, se escribe en ella.
void attachParentConsole()
{
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
        SetConsoleOutputCP(CP_UTF8);
    }
}
#endif

int runHeadless(const vtv::CoreConfig& cfg)
{
    vtv::NullPlayer player;
    vtv::Core core(player);
    if (!core.start(cfg)) {
        std::fprintf(stderr, "%s\n",
                     vtv::i18n::tr(core.lastError() == vtv::Core::Error::Port ? "error.port" : "error.network").c_str());
        return 1;
    }
    std::printf("%s %s — %s\n", APP_NAME, APP_VERSION, cfg.friendlyName.c_str());
    for (const auto& u : core.remoteUrls()) std::printf("  %s %s\n", vtv::i18n::tr("idle.remote").c_str(), u.c_str());
    std::fflush(stdout);
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    while (!g_quit) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    core.stop();
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
#ifdef _WIN32
    attachParentConsole();
#endif
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--version" || a == "-v") {
            std::printf("%s %s\n", APP_NAME, APP_VERSION);
            return 0;
        }
        if (a == "--help" || a == "-h") {
            printHelp();
            return 0;
        }
        if (a == "--list") {
            for (const auto& r : vtv::ReceiverRegistry::list()) std::printf("%-6s %s\n", r.id, r.description);
            return 0;
        }
        if (a == "--headless") opt.headless = true;
        else if (a == "--verbose") opt.verbose = true;
        else if (a == "--name" && i + 1 < argc) opt.name = argv[++i];
        else if (a == "--port" && i + 1 < argc) opt.port = std::atoi(argv[++i]);
    }
    if (opt.verbose) vtv::log::setLevel(vtv::log::Level::Debug);

    if (!vtv::net::init()) {
        std::fprintf(stderr, "No se pudo iniciar la red\n");
        return 1;
    }

    AppResources res;
    if (!res.locate(APP_ID)) vtv::log::warn("app", "No se encontraron los recursos (lang/, config/, web/)");

    AppSettings settings;
    settings.load(vtv::paths::userConfigDir(APP_ORGANIZATION, APP_NAME), res);

    const std::string lang = settings.effectiveLanguage();
    if (!vtv::i18n::global().load(res.langFile(lang), lang)) vtv::i18n::global().load(res.langFile("en"), "en");

    vtv::CoreConfig cfg = settings.coreConfig(res);
    if (!opt.name.empty()) cfg.friendlyName = opt.name;
    if (opt.port > 0 && opt.port < 65536) cfg.httpPort = static_cast<uint16_t>(opt.port);

    int rc = 0;
#ifndef VTV_NO_GUI
    if (!opt.headless) rc = gui::run(argc, argv, res, settings, cfg);
    else rc = runHeadless(cfg);
#else
    rc = runHeadless(cfg);
#endif
    vtv::net::cleanup();
    return rc;
}
