/**
 * @file main_window.h
 * @brief Ventana principal: vídeo a pantalla completa y pantalla de espera.
 */
#pragma once

#include "app/app_settings.h"

#include "vtvcore/receiver.h"

namespace gui {

/**
 * @brief Inicia GTK, mpv y el núcleo, y ejecuta la interfaz hasta que se cierra.
 * @return Código de salida del programa.
 */
int run(int& argc, char**& argv, AppResources& res, AppSettings& settings, vtv::CoreConfig& config);

} // namespace gui
