/**
 * @file settings_dialog.h
 * @brief Ventana de preferencias.
 */
#pragma once

#include "app/app_settings.h"

#include <gtk/gtk.h>

namespace gui {

struct SettingsResult {
    bool accepted = false;
    bool networkChanged = false;   ///< Nombre, puerto o interfaz: hay que reiniciar el núcleo.
    bool languageChanged = false;  ///< Se aplica al reiniciar la aplicación.
};

/// Muestra el diálogo (modal) y, si se acepta, modifica y guarda @p settings.
SettingsResult runSettingsDialog(GtkWindow* parent, AppSettings& settings);

} // namespace gui
