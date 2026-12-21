/**
 * @file scpd.h
 * @brief Descripciones de servicio (SCPD) de AVTransport, RenderingControl y ConnectionManager.
 *
 * Las acciones y variables se definen en tablas y el XML se genera a partir de ellas,
 * para no mantener a mano tres documentos XML largos.
 */
#pragma once

#include <string>

namespace vtv::dlna {

constexpr const char* kDeviceType = "urn:schemas-upnp-org:device:MediaRenderer:1";
constexpr const char* kAVTransport = "urn:schemas-upnp-org:service:AVTransport:1";
constexpr const char* kRenderingControl = "urn:schemas-upnp-org:service:RenderingControl:1";
constexpr const char* kConnectionManager = "urn:schemas-upnp-org:service:ConnectionManager:1";

std::string scpdAVTransport();
std::string scpdRenderingControl();
std::string scpdConnectionManager();

/// Lista de formatos aceptados (SinkProtocolInfo).
std::string sinkProtocolInfo();

} // namespace vtv::dlna
