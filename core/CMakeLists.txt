# =============================================================================
# vtvcore — lógica sin interfaz. Solo C++17 y la API de sockets del sistema.
# Se usa desde la aplicación de PC y desde Android (NDK, a través de JNI).
# =============================================================================

add_library(vtvcore STATIC
    src/log.cpp
    src/util.cpp
    src/net.cpp
    src/event_loop.cpp
    src/http_server.cpp
    src/http_client.cpp
    src/websocket_client.cpp
    src/file_source.cpp
    src/xml.cpp
    src/json.cpp
    src/settings.cpp
    src/i18n.cpp
    src/player.cpp
    src/null_player.cpp
    src/media_session.cpp
    src/receiver.cpp
    src/core.cpp
)

target_include_directories(vtvcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(vtvcore PUBLIC cxx_std_17)

find_package(Threads REQUIRED)
target_link_libraries(vtvcore PUBLIC Threads::Threads)

if(WIN32)
    # Windows 10 o posterior (WSAPoll, inet_ntop, GetAdaptersAddresses).
    target_compile_definitions(vtvcore PUBLIC
        _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
    target_link_libraries(vtvcore PUBLIC ws2_32 iphlpapi)
endif()

# Receptores (protocolos). Cada archivo se registra solo; por eso es una
# biblioteca OBJECT: el enlazador incluye todos sus objetos.
add_library(vtvreceivers OBJECT
    receivers/dlna/ssdp.cpp
    receivers/dlna/scpd.cpp
    receivers/dlna/dlna_renderer.cpp
    receivers/web/web_remote.cpp
)
target_include_directories(vtvreceivers PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/receivers)
target_link_libraries(vtvreceivers PUBLIC vtvcore)

# Transmisor (punto de control DLNA, servidor de archivos y cola). Solo lo usan los transmisores.
add_library(vtvsender STATIC
    sender/sender.cpp
)
target_link_libraries(vtvsender PUBLIC vtvcore)
