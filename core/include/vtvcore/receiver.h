/**
 * @file receiver.h
 * @brief Receptores (protocolos) que se registran solos.
 *
 * Para añadir un protocolo basta con un archivo nuevo en core/receivers/ que
 * termine con VTV_REGISTER_RECEIVER(...). No hay que tocar la interfaz.
 */
#pragma once

#include "vtvcore/event_loop.h"
#include "vtvcore/http.h"
#include "vtvcore/media_session.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vtv {

/// Configuración común del núcleo.
struct CoreConfig {
    std::string friendlyName = "PintaTV";  ///< Nombre visible en la red.
    std::string uuid;                        ///< Identificador estable (sin "uuid:").
    uint16_t httpPort = 39520;
    std::string bindAddress;                 ///< IPv4 de una interfaz, o vacío = todas.
    std::string webRoot;                     ///< Carpeta con remote.html.
    std::string appName = "PintaTV";
    std::string appVersion = "0.0.0";
    std::string manufacturer = "DonatellaTech";
    std::string manufacturerUrl = "https://donatellatech.com/";
    std::vector<std::string> disabledReceivers;
};

/// Lo que un receptor recibe del núcleo.
struct ReceiverContext {
    EventLoop& loop;
    HttpServer& http;
    MediaSession& session;
    const CoreConfig& config;
    uint16_t httpPort;  ///< Puerto real (puede diferir del pedido).
};

class IReceiver {
public:
    virtual ~IReceiver() = default;
    /// Se llama antes de arrancar el bucle (mismo hilo). false si no pudo iniciarse.
    virtual bool start() = 0;
    /// Se llama con el bucle ya detenido.
    virtual void stop() = 0;
};

using ReceiverFactory = std::unique_ptr<IReceiver> (*)(ReceiverContext&);

struct ReceiverInfo {
    const char* id;
    const char* description;
    ReceiverFactory factory;
};

class ReceiverRegistry {
public:
    static bool add(const ReceiverInfo& info);
    static const std::vector<ReceiverInfo>& list();

private:
    static std::vector<ReceiverInfo>& storage();
};

} // namespace vtv

/// Registra un receptor. Usar una vez al final de su archivo .cpp.
#define VTV_REGISTER_RECEIVER(Class, IdText, DescriptionText)                                  \
    [[maybe_unused]] static const bool vtvRegistered_##Class = ::vtv::ReceiverRegistry::add(   \
        {IdText, DescriptionText,                                                              \
         [](::vtv::ReceiverContext& ctx) -> std::unique_ptr<::vtv::IReceiver> {                \
             return std::make_unique<Class>(ctx);                                              \
         }})
