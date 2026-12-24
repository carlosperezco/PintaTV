# =============================================================================
# PintaTV — DonatellaTech
# Receptor de contenido en red (UPnP AV / DLNA Media Renderer + control web).
#
# La versión se define SOLO aquí. De aquí salen --version, "Acerca de",
# el nombre del instalador y la descripción DLNA del dispositivo.
# =============================================================================
cmake_minimum_required(VERSION 3.16)

project(PintaTV VERSION 1.0.0 LANGUAGES CXX)

# Nombre visible y nombre interno.
set(APP_NAME "PintaTV")
set(APP_ID   "pintatv")
set(APP_ORGANIZATION "DonatellaTech")
set(APP_ORGANIZATION_URL "https://donatellatech.com/")
set(APP_COPYRIGHT_YEAR "2026")
set(APP_WEBSITE "https://donatellatech.com/Pinta/")
set(APP_REPOSITORY "https://github.com/carlosperezco/PintaTV")

option(VTV_BUILD_GUI "Compilar la interfaz gráfica (GTK 3 + mpv)" ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Tipo de compilación" FORCE)
endif()

if(MSVC)
    add_compile_options(/W4 /utf-8)
else()
    add_compile_options(-Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# Biblioteca sin interfaz (compartida con la versión Android)
# ---------------------------------------------------------------------------
add_subdirectory(core)

# ---------------------------------------------------------------------------
# Cabecera de versión
# ---------------------------------------------------------------------------
configure_file(app/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/version.h @ONLY)

set(APP_SOURCES
    app/main.cpp
    app/app_settings.cpp
)

# Icono y datos de versión del .exe
if(WIN32)
    enable_language(RC)
    set(ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.ico)
    configure_file(app/pintatv.rc.in ${CMAKE_CURRENT_BINARY_DIR}/generated/${APP_ID}.rc @ONLY)
    list(APPEND APP_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/generated/${APP_ID}.rc)
endif()

if(VTV_BUILD_GUI)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
    pkg_check_modules(MPV  REQUIRED IMPORTED_TARGET mpv)

    # En MSYS2 algunos archivos .pc declaran rutas como "/ucrt64/include", que CMake
    # (programa de Windows) no encuentra. Se descartan las rutas que no existen: el
    # compilador de UCRT64 ya busca en esa carpeta por su cuenta.
    foreach(_tgt PkgConfig::GTK3 PkgConfig::MPV)
        get_target_property(_dirs ${_tgt} INTERFACE_INCLUDE_DIRECTORIES)
        if(_dirs)
            set(_valid "")
            foreach(_d IN LISTS _dirs)
                if(EXISTS "${_d}")
                    list(APPEND _valid "${_d}")
                else()
                    message(STATUS "Ruta inexistente ignorada en ${_tgt}: ${_d}")
                endif()
            endforeach()
            set_target_properties(${_tgt} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_valid}")
        endif()
    endforeach()

    list(APPEND APP_SOURCES
        gui/main_window.cpp
        gui/mpv_player.cpp
        gui/settings_dialog.cpp
    )
    add_executable(${APP_ID} WIN32 ${APP_SOURCES})
    target_link_libraries(${APP_ID} PRIVATE PkgConfig::GTK3 PkgConfig::MPV)
    if(WIN32)
        target_link_libraries(${APP_ID} PRIVATE opengl32)
    else()
        target_link_libraries(${APP_ID} PRIVATE ${CMAKE_DL_LIBS})
    endif()
else()
    add_executable(${APP_ID} ${APP_SOURCES})
    target_compile_definitions(${APP_ID} PRIVATE VTV_NO_GUI=1)
endif()

target_include_directories(${APP_ID} PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${CMAKE_CURRENT_SOURCE_DIR}
)
# vtvreceivers es una biblioteca OBJECT: así los módulos que se registran solos
# no se pierden al enlazar.
target_link_libraries(${APP_ID} PRIVATE vtvcore vtvreceivers)

# ---------------------------------------------------------------------------
# Recursos junto al ejecutable (config, idiomas, página del control web)
# ---------------------------------------------------------------------------
add_custom_command(TARGET ${APP_ID} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/config $<TARGET_FILE_DIR:${APP_ID}>/config
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/lang   $<TARGET_FILE_DIR:${APP_ID}>/lang
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/core/web $<TARGET_FILE_DIR:${APP_ID}>/web
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:${APP_ID}>/assets
    COMMENT "Copiando recursos junto al ejecutable"
)

install(TARGETS ${APP_ID} RUNTIME DESTINATION bin)
install(DIRECTORY config lang assets DESTINATION share/${APP_ID})

# Escritorio Linux: entrada del menú de aplicaciones, iconos del tema y ficha AppStream.
if(UNIX AND NOT APPLE)
    install(FILES packaging/linux/pintatv.desktop DESTINATION share/applications)
    install(FILES packaging/linux/com.donatellatech.PintaTV.metainfo.xml DESTINATION share/metainfo)
    foreach(size 16 24 32 48 64 128 256 512)
        install(FILES assets/icon-${size}.png
                DESTINATION share/icons/hicolor/${size}x${size}/apps RENAME pintatv.png)
    endforeach()
    install(FILES assets/icon.svg DESTINATION share/icons/hicolor/scalable/apps RENAME pintatv.svg)
endif()
install(DIRECTORY core/web DESTINATION share/${APP_ID})
