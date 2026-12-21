/**
 * @file main_window.cpp
 * @brief Ventana principal (GTK 3).
 *
 * Estructura:
 *   GtkWindow
 *    └ GtkBox (vertical)
 *       ├ GtkMenuBar               (oculta en pantalla completa)
 *       └ GtkOverlay
 *          ├ GtkGLArea             vídeo (mpv)
 *          └ GtkBox "idle"         pantalla de espera: nombre, estado y direcciones
 *
 * El GtkGLArea existe siempre (debajo de la pantalla de espera) para que el
 * contexto OpenGL de mpv esté listo antes de que llegue el primer vídeo.
 */
#include "gui/main_window.h"
#include "gui/mpv_player.h"
#include "gui/settings_dialog.h"
#include "version.h"

#include "vtvcore/core.h"
#include "vtvcore/i18n.h"
#include "vtvcore/log.h"
#include "vtvcore/util.h"

#include <gtk/gtk.h>

#include <clocale>
#include <string>

namespace gui {

using vtv::i18n::tr;

namespace {

const char* const kCss = R"css(
#idle { background-color: #101418; }
#idle label { color: #e8eef2; }
#idle .title { font-size: 34px; font-weight: bold; }
#idle .subtitle { font-size: 18px; color: #9fb3c8; }
#idle .hint { font-size: 14px; color: #9fb3c8; }
#idle .url { font-family: monospace; font-size: 17px; color: #7fd1ff; }
#idle .now { font-size: 20px; color: #ffffff; }
#idle .error { font-size: 15px; color: #ff8a80; }
#idle .footer { font-size: 12px; color: #5d6d7e; }
#video { background-color: #000000; }
)css";

class MainWindow {
public:
    MainWindow(MpvPlayer& player, vtv::Core& core, AppResources& res, AppSettings& settings, vtv::CoreConfig& cfg)
        : player_(player), core_(core), res_(res), settings_(settings), cfg_(cfg)
    {
    }

    ~MainWindow()
    {
        if (refreshTimer_) g_source_remove(refreshTimer_);
        if (cursorTimer_) g_source_remove(cursorTimer_);
    }

    void build();
    void startCore();
    /// Destruye la ventana (antes que mpv: libera el contexto de render).
    void destroy()
    {
        if (window_) gtk_widget_destroy(window_);
        window_ = nullptr;
    }

private:
    // Señales
    static gboolean onDelete(GtkWidget*, GdkEvent*, gpointer) { gtk_main_quit(); return TRUE; }
    static gboolean onKey(GtkWidget*, GdkEventKey* ev, gpointer data);
    static gboolean onWindowState(GtkWidget*, GdkEventWindowState* ev, gpointer data);
    static gboolean onButton(GtkWidget*, GdkEventButton* ev, gpointer data);
    static gboolean onMotion(GtkWidget*, GdkEventMotion*, gpointer data);
    static gboolean onRefresh(gpointer data);
    static gboolean onHideCursor(gpointer data);

    GtkWidget* addMenu(GtkWidget* bar, const std::string& title);
    GtkWidget* addItem(GtkWidget* menu, const std::string& text, GCallback cb);

    void updateIdle();
    void onPlayerState();
    void toggleFullscreen();
    void setCursorVisible(bool visible);
    void openSettings();
    void showAbout();
    void showError(const std::string& msg);

    MpvPlayer& player_;
    vtv::Core& core_;
    AppResources& res_;
    AppSettings& settings_;
    vtv::CoreConfig& cfg_;

    GtkWidget* window_ = nullptr;
    GtkWidget* menubar_ = nullptr;
    GtkWidget* glArea_ = nullptr;
    GtkWidget* idle_ = nullptr;
    GtkWidget* nameLabel_ = nullptr;
    GtkWidget* statusLabel_ = nullptr;
    GtkWidget* urlTitleLabel_ = nullptr;
    GtkWidget* urlLabel_ = nullptr;
    GtkWidget* nowLabel_ = nullptr;
    GtkWidget* errorLabel_ = nullptr;

    bool fullscreen_ = false;
    bool autoFullscreen_ = false;   ///< La pantalla completa la activó la reproducción.
    bool cursorHidden_ = false;
    guint refreshTimer_ = 0, cursorTimer_ = 0;
};

// =============================================================================
// Construcción
// =============================================================================
GtkWidget* MainWindow::addMenu(GtkWidget* bar, const std::string& title)
{
    GtkWidget* item = gtk_menu_item_new_with_mnemonic(title.c_str());
    GtkWidget* menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), menu);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), item);
    return menu;
}

GtkWidget* MainWindow::addItem(GtkWidget* menu, const std::string& text, GCallback cb)
{
    GtkWidget* item = gtk_menu_item_new_with_mnemonic(text.c_str());
    g_signal_connect_swapped(item, "activate", cb, this);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    return item;
}

void MainWindow::build()
{
    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, kCss, -1, nullptr);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    // Icono de la ventana (y de la barra de tareas).
    GList* icons = nullptr;
    for (int size : {16, 32, 48, 64, 128, 256}) {
        const auto file = res_.dir / "assets" / ("icon-" + std::to_string(size) + ".png");
        if (GdkPixbuf* pb = gdk_pixbuf_new_from_file(vtv::util::pathToUtf8(file).c_str(), nullptr))
            icons = g_list_append(icons, pb);
    }
    if (icons) {
        gtk_window_set_default_icon_list(icons);
        g_list_free_full(icons, g_object_unref);
    }

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), res_.appConf.get("title", APP_NAME).c_str());
    gtk_window_set_default_size(GTK_WINDOW(window_), 1280, 720);
    g_signal_connect(window_, "delete-event", G_CALLBACK(&MainWindow::onDelete), this);
    g_signal_connect(window_, "key-press-event", G_CALLBACK(&MainWindow::onKey), this);
    g_signal_connect(window_, "window-state-event", G_CALLBACK(&MainWindow::onWindowState), this);

    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(window_), vbox);

    // --- Menús ---
    menubar_ = gtk_menu_bar_new();
    GtkWidget* mFile = addMenu(menubar_, tr("menu.file"));
    addItem(mFile, tr("menu.quit"), G_CALLBACK(+[](MainWindow*) { gtk_main_quit(); }));
    GtkWidget* mView = addMenu(menubar_, tr("menu.view"));
    addItem(mView, tr("menu.fullscreen"), G_CALLBACK(+[](MainWindow* w) { w->toggleFullscreen(); }));
    GtkWidget* mTools = addMenu(menubar_, tr("menu.tools"));
    addItem(mTools, tr("menu.settings"), G_CALLBACK(+[](MainWindow* w) { w->openSettings(); }));
    GtkWidget* mHelp = addMenu(menubar_, tr("menu.help"));
    addItem(mHelp, tr("menu.about"), G_CALLBACK(+[](MainWindow* w) { w->showAbout(); }));
    gtk_box_pack_start(GTK_BOX(vbox), menubar_, FALSE, FALSE, 0);

    // --- Vídeo + pantalla de espera ---
    GtkWidget* overlay = gtk_overlay_new();
    gtk_box_pack_start(GTK_BOX(vbox), overlay, TRUE, TRUE, 0);

    glArea_ = gtk_gl_area_new();
    gtk_widget_set_name(glArea_, "video");
    gtk_gl_area_set_has_alpha(GTK_GL_AREA(glArea_), FALSE);
    gtk_widget_add_events(glArea_, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(glArea_, "button-press-event", G_CALLBACK(&MainWindow::onButton), this);
    g_signal_connect(glArea_, "motion-notify-event", G_CALLBACK(&MainWindow::onMotion), this);
    player_.attach(glArea_);
    gtk_container_add(GTK_CONTAINER(overlay), glArea_);

    // Un GtkEventBox permite pintar el fondo y recibir el doble clic.
    idle_ = gtk_event_box_new();
    gtk_widget_set_name(idle_, "idle");
    g_signal_connect(idle_, "button-press-event", G_CALLBACK(&MainWindow::onButton), this);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(idle_), box);

    auto addLabel = [box](const char* cls) {
        GtkWidget* l = gtk_label_new("");
        gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
        gtk_label_set_selectable(GTK_LABEL(l), FALSE);
        gtk_style_context_add_class(gtk_widget_get_style_context(l), cls);
        gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
        return l;
    };
    nameLabel_ = addLabel("title");
    statusLabel_ = addLabel("subtitle");
    GtkWidget* hint = addLabel("hint");
    gtk_label_set_text(GTK_LABEL(hint), tr("idle.hint").c_str());
    nowLabel_ = addLabel("now");
    errorLabel_ = addLabel("error");
    urlTitleLabel_ = addLabel("hint");
    urlLabel_ = addLabel("url");
    GtkWidget* footer = addLabel("footer");
    gtk_label_set_text(GTK_LABEL(footer), (std::string(APP_NAME) + " " + APP_VERSION + " · " + APP_ORGANIZATION).c_str());
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), idle_);

    player_.setStateCallback([this] { onPlayerState(); });

    gtk_widget_show_all(window_);
    if (settings_.startFullscreen) gtk_window_fullscreen(GTK_WINDOW(window_));
    updateIdle();
    onPlayerState();
    refreshTimer_ = g_timeout_add_seconds(15, &MainWindow::onRefresh, this);
}

void MainWindow::startCore()
{
    if (!core_.start(cfg_)) {
        showError(tr(core_.lastError() == vtv::Core::Error::Port ? "error.port" : "error.network"));
    }
    updateIdle();
}

// =============================================================================
// Pantalla de espera y estado
// =============================================================================
void MainWindow::updateIdle()
{
    gtk_label_set_text(GTK_LABEL(nameLabel_), cfg_.friendlyName.c_str());
    gtk_label_set_text(GTK_LABEL(statusLabel_), tr("idle.ready").c_str());
    std::string urls, title;
    if (core_.running()) {
        for (const auto& u : core_.remoteUrls()) urls += (urls.empty() ? "" : "\n") + u;
        title = urls.empty() ? tr("idle.no_network") : tr("idle.remote");
    }
    gtk_label_set_text(GTK_LABEL(urlTitleLabel_), title.c_str());
    gtk_label_set_text(GTK_LABEL(urlLabel_), urls.c_str());
}

void MainWindow::onPlayerState()
{
    using vtv::PlayState;
    const PlayState st = player_.state();
    const bool active = st == PlayState::Loading || st == PlayState::Playing || st == PlayState::Paused ||
                        st == PlayState::Ended;
    const bool showVideo = active && player_.hasVideo();
    gtk_widget_set_visible(idle_, !showVideo);

    const std::string title = player_.mediaTitle();
    std::string now;
    if (st == PlayState::Loading) now = tr("idle.loading");
    else if (st == PlayState::Playing && !title.empty()) now = tr("idle.now_playing") + " " + title;
    else if (st == PlayState::Paused && !title.empty()) now = tr("idle.paused") + " " + title;
    gtk_label_set_text(GTK_LABEL(nowLabel_), now.c_str());
    gtk_widget_set_visible(nowLabel_, !now.empty());

    const std::string err = st == PlayState::Error ? tr("idle.error") + "\n" + player_.lastError() : std::string();
    gtk_label_set_text(GTK_LABEL(errorLabel_), err.c_str());
    gtk_widget_set_visible(errorLabel_, !err.empty());

    // Pantalla completa automática, como un TV.
    if (settings_.fullscreenOnPlay) {
        if ((st == PlayState::Loading || st == PlayState::Playing) && !fullscreen_) {
            autoFullscreen_ = true;
            gtk_window_fullscreen(GTK_WINDOW(window_));
        } else if (!active && autoFullscreen_ && fullscreen_) {
            autoFullscreen_ = false;
            gtk_window_unfullscreen(GTK_WINDOW(window_));
        }
    }
    setCursorVisible(!(fullscreen_ && showVideo && st == PlayState::Playing));
}

gboolean MainWindow::onRefresh(gpointer data)
{
    static_cast<MainWindow*>(data)->updateIdle(); // las direcciones IP pueden cambiar (wifi, cable...)
    return G_SOURCE_CONTINUE;
}

// =============================================================================
// Teclado, ratón y pantalla completa
// =============================================================================
void MainWindow::toggleFullscreen()
{
    autoFullscreen_ = false;
    if (fullscreen_) gtk_window_unfullscreen(GTK_WINDOW(window_));
    else gtk_window_fullscreen(GTK_WINDOW(window_));
}

gboolean MainWindow::onWindowState(GtkWidget*, GdkEventWindowState* ev, gpointer data)
{
    auto* self = static_cast<MainWindow*>(data);
    self->fullscreen_ = (ev->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
    gtk_widget_set_visible(self->menubar_, !self->fullscreen_);
    if (!self->fullscreen_) self->setCursorVisible(true);
    return FALSE;
}

gboolean MainWindow::onKey(GtkWidget*, GdkEventKey* ev, gpointer data)
{
    auto* self = static_cast<MainWindow*>(data);
    switch (ev->keyval) {
    case GDK_KEY_F11:
    case GDK_KEY_f:
        self->toggleFullscreen();
        return TRUE;
    case GDK_KEY_Escape:
        if (self->fullscreen_) {
            self->autoFullscreen_ = false;
            gtk_window_unfullscreen(GTK_WINDOW(self->window_));
        }
        return TRUE;
    case GDK_KEY_space:
    case GDK_KEY_k:
        self->player_.togglePause();
        return TRUE;
    case GDK_KEY_Left: self->player_.seekRelative(-10); return TRUE;
    case GDK_KEY_Right: self->player_.seekRelative(10); return TRUE;
    case GDK_KEY_Up: self->player_.changeVolume(5); return TRUE;
    case GDK_KEY_Down: self->player_.changeVolume(-5); return TRUE;
    case GDK_KEY_m: self->player_.toggleMute(); return TRUE;
    case GDK_KEY_s: self->player_.stop(); return TRUE;
    case GDK_KEY_b: self->player_.cycleAudio(); return TRUE;     // como en VLC
    case GDK_KEY_v: self->player_.cycleSubtitle(); return TRUE;  // como en VLC
    default: return FALSE;
    }
}

gboolean MainWindow::onButton(GtkWidget*, GdkEventButton* ev, gpointer data)
{
    auto* self = static_cast<MainWindow*>(data);
    if (ev->type == GDK_2BUTTON_PRESS && ev->button == 1) {
        self->toggleFullscreen();
        return TRUE;
    }
    return FALSE;
}

gboolean MainWindow::onMotion(GtkWidget*, GdkEventMotion*, gpointer data)
{
    auto* self = static_cast<MainWindow*>(data);
    if (!self->fullscreen_) return FALSE;
    self->setCursorVisible(true);
    if (self->cursorTimer_) g_source_remove(self->cursorTimer_);
    self->cursorTimer_ = g_timeout_add(2000, &MainWindow::onHideCursor, self);
    return FALSE;
}

gboolean MainWindow::onHideCursor(gpointer data)
{
    auto* self = static_cast<MainWindow*>(data);
    self->cursorTimer_ = 0;
    if (self->fullscreen_ && self->player_.hasVideo()) self->setCursorVisible(false);
    return G_SOURCE_REMOVE;
}

void MainWindow::setCursorVisible(bool visible)
{
    if (visible == !cursorHidden_) return;
    GdkWindow* w = gtk_widget_get_window(glArea_);
    if (!w) return;
    if (visible) {
        gdk_window_set_cursor(w, nullptr);
    } else {
        GdkCursor* c = gdk_cursor_new_for_display(gdk_window_get_display(w), GDK_BLANK_CURSOR);
        gdk_window_set_cursor(w, c);
        g_object_unref(c);
    }
    cursorHidden_ = !visible;
}

// =============================================================================
// Diálogos
// =============================================================================
void MainWindow::openSettings()
{
    const SettingsResult r = runSettingsDialog(GTK_WINDOW(window_), settings_);
    if (!r.accepted) return;
    if (r.networkChanged) {
        cfg_ = settings_.coreConfig(res_);
        if (!core_.restart(cfg_))
            showError(tr(core_.lastError() == vtv::Core::Error::Port ? "error.port" : "error.network"));
        updateIdle();
    }
    if (r.languageChanged) {
        GtkWidget* d = gtk_message_dialog_new(GTK_WINDOW(window_), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
                                              "%s", tr("settings.language_restart").c_str());
        gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
    }
}

void MainWindow::showAbout()
{
    const char* authors[] = {APP_AUTHOR, nullptr};
    const std::string copyright = std::string("Copyright © ") + APP_COPYRIGHT_YEAR + " " + APP_AUTHOR + " (" +
                                  APP_ORGANIZATION + ")";
    gtk_show_about_dialog(GTK_WINDOW(window_),
                          "program-name", APP_NAME,
                          "version", APP_VERSION,
                          "comments", tr("about.description").c_str(),
                          "copyright", copyright.c_str(),
                          "license-type", GTK_LICENSE_MIT_X11,
                          "website", APP_WEBSITE,
                          "website-label", "donatellatech.com/Pinta",
                          "authors", authors,
                          nullptr);
}

void MainWindow::showError(const std::string& msg)
{
    GtkWidget* d = gtk_message_dialog_new(window_ ? GTK_WINDOW(window_) : nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                          GTK_BUTTONS_OK, "%s", msg.c_str());
    gtk_window_set_title(GTK_WINDOW(d), tr("error.title").c_str());
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

} // namespace

// =============================================================================
int run(int& argc, char**& argv, AppResources& res, AppSettings& settings, vtv::CoreConfig& config)
{
    gtk_init(&argc, &argv);
    // mpv exige el punto como separador decimal.
    std::setlocale(LC_NUMERIC, "C");

    MpvPlayer player;
    std::string err;
    if (!player.init(err)) {
        vtv::log::error("app", err);
        GtkWidget* d = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "%s\n\n%s",
                                              tr("error.player").c_str(), err.c_str());
        gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
        return 1;
    }
    player.setVolume(settings.volume);

    vtv::Core core(player);
    MainWindow win(player, core, res, settings, config);
    win.build();
    win.startCore();
    gtk_main();

    // Orden de cierre: núcleo (deja de dar órdenes) → ventana (libera OpenGL) → mpv.
    core.stop();
    player.setStateCallback(nullptr);
    settings.volume = player.volume();
    settings.save();
    win.destroy();
    return 0;
}

} // namespace gui
