/**
 * @file settings_dialog.cpp
 * @brief Ventana de preferencias.
 */
#include "gui/settings_dialog.h"

#include "vtvcore/i18n.h"
#include "vtvcore/net.h"
#include "vtvcore/util.h"

#include <string>
#include <vector>

namespace gui {

using vtv::i18n::tr;

namespace {

GtkWidget* label(const std::string& text)
{
    GtkWidget* l = gtk_label_new(text.c_str());
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    return l;
}

} // namespace

SettingsResult runSettingsDialog(GtkWindow* parent, AppSettings& s)
{
    SettingsResult result;
    GtkWidget* dlg = gtk_dialog_new_with_buttons(tr("settings.title").c_str(), parent,
                                                 static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
                                                 tr("button.cancel").c_str(), GTK_RESPONSE_CANCEL,
                                                 tr("button.ok").c_str(), GTK_RESPONSE_OK, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 16);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid, TRUE, TRUE, 0);

    int row = 0;
    // Nombre
    GtkWidget* name = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(name), s.name.c_str());
    gtk_entry_set_max_length(GTK_ENTRY(name), 64);
    gtk_entry_set_activates_default(GTK_ENTRY(name), TRUE);
    gtk_widget_set_hexpand(name, TRUE);
    gtk_grid_attach(GTK_GRID(grid), label(tr("settings.name")), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), name, 1, row++, 1, 1);

    // Puerto
    GtkWidget* port = gtk_spin_button_new_with_range(1024, 65000, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(port), s.port);
    gtk_grid_attach(GTK_GRID(grid), label(tr("settings.port")), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), port, 1, row++, 1, 1);

    // Interfaz de red
    GtkWidget* iface = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(iface), "", tr("settings.interface_all").c_str());
    bool found = s.bindAddress.empty();
    for (const auto& i : vtv::net::listInterfaces(false)) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(iface), i.address.c_str(), (i.address + "  (" + i.name + ")").c_str());
        if (i.address == s.bindAddress) found = true;
    }
    if (!found) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(iface), s.bindAddress.c_str(), s.bindAddress.c_str());
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(iface), s.bindAddress.c_str());
    gtk_grid_attach(GTK_GRID(grid), label(tr("settings.interface")), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), iface, 1, row++, 1, 1);

    // Idioma
    GtkWidget* lang = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang), "", tr("settings.language_system").c_str());
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang), "es", "Español");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang), "en", "English");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lang), "it", "Italiano");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(lang), s.language.c_str());
    gtk_grid_attach(GTK_GRID(grid), label(tr("settings.language")), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), lang, 1, row++, 1, 1);

    // Pantalla completa
    GtkWidget* fsPlay = gtk_check_button_new_with_label(tr("settings.fullscreen_on_play").c_str());
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fsPlay), s.fullscreenOnPlay);
    gtk_grid_attach(GTK_GRID(grid), fsPlay, 0, row++, 2, 1);
    GtkWidget* fsStart = gtk_check_button_new_with_label(tr("settings.start_fullscreen").c_str());
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(fsStart), s.startFullscreen);
    gtk_grid_attach(GTK_GRID(grid), fsStart, 0, row++, 2, 1);

    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
        result.accepted = true;
        std::string newName(vtv::util::trim(gtk_entry_get_text(GTK_ENTRY(name))));
        if (newName.empty()) newName = s.name;
        const int newPort = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(port));
        const char* ifId = gtk_combo_box_get_active_id(GTK_COMBO_BOX(iface));
        const std::string newIf = ifId ? ifId : "";
        const char* langId = gtk_combo_box_get_active_id(GTK_COMBO_BOX(lang));
        const std::string newLang = langId ? langId : "";

        result.networkChanged = newName != s.name || newPort != s.port || newIf != s.bindAddress;
        result.languageChanged = newLang != s.language;
        s.name = newName;
        s.port = newPort;
        s.bindAddress = newIf;
        s.language = newLang;
        s.fullscreenOnPlay = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(fsPlay));
        s.startFullscreen = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(fsStart));
        s.save();
    }
    gtk_widget_destroy(dlg);
    return result;
}

} // namespace gui
