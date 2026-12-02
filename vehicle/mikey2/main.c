/*
 * main.c — UR2EZ Mikey2: standalone split-out of the Mikey2 /
 * Add Key module from the UR2EZ Hub (same features, smaller .fap).
 *
 * Made by UR2EZ.
 *
 * Splash -> menu (Submenu) -> Enter Mikey2 runs mikey2_run() from
 * mikey2.c, unchanged. The Mikey2 toggle defaults OFF and is
 * persisted in /ext/apps_data/mikey2/settings.txt via the hub
 * settings helpers (mikey2=0/1). Turning ON asks once with the hub's
 * exact warning; turning OFF is one tap, no confirm.
 *
 * v1.1 BusFault fix: the menu is built ONCE (no submenu_reset in
 * a menu enter callback), the app runs once and exits — "Back to
 * Hub" in the module menu exits, like the OBD/CAN/Key splits —
 * and the stack is 8192 (the hub value), not 4096. See README.
 *
 * No brute force anywhere: the PIN is dealer-issued, 4-6 digits,
 * masked, never logged. 3 wrong PINs = 1-hour SKIM lockout.
 */
#include <furi.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_box.h>
#include <input/input.h>
#include <storage/storage.h>

#include "hub_logic.h"

/* Entry point of the Mikey2 module (mikey2.c, copied verbatim). */
int32_t mikey2_run(HubState* hub);

#define MIKEY2_SETTINGS_PATH "/ext/apps_data/mikey2/settings.txt"
#define MIKEY2_SETTINGS_DIR  "/ext/apps_data/mikey2"

typedef enum {
    Mikey2AppViewSplash,
    Mikey2AppViewMenu,
    Mikey2AppViewConfirm,
    Mikey2AppViewInfo,
} Mikey2AppView;

typedef enum {
    Mikey2AppMenuToggle,
    Mikey2AppMenuEnter,
    Mikey2AppMenuAbout,
    Mikey2AppMenuExit,
    Mikey2AppMenuCount,
} Mikey2AppMenuItem;

typedef struct {
    Gui* gui;
    Storage* storage;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    TextBox* text_box;
    View* splash_view;
    View* confirm_view;
    HubState* state;
    Mikey2AppMenuItem selected;
    char info_text[2600];
} Mikey2StandaloneApp;

/* ------------------------------------------------------------------ */
/* Settings file (Mikey2 toggle, persisted)                       */
/* ------------------------------------------------------------------ */

static void mikey2_settings_load(Mikey2StandaloneApp* app) {
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, MIKEY2_SETTINGS_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char text[64];
        uint16_t n = 0;
        n = storage_file_read(f, (uint8_t*)text, sizeof(text) - 1);
        storage_file_close(f);
        if(n > 0) {
            text[n] = '\0';
            hub_settings_parse(text, app->state);
        }
    }
    storage_file_free(f);
}

static void mikey2_settings_save(Mikey2StandaloneApp* app) {
    char text[32];
    hub_settings_serialize(text, sizeof(text), app->state);
    storage_simply_mkdir(app->storage, MIKEY2_SETTINGS_DIR);
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, MIKEY2_SETTINGS_PATH, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        storage_file_write(f, text, strlen(text));
        storage_file_close(f);
    }
    storage_file_free(f);
}

/* ------------------------------------------------------------------ */
/* Splash — "UR2EZ Mikey2" + "Made by UR2EZ", any key dismisses  */
/* ------------------------------------------------------------------ */

static void mikey2_splash_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 20, "UR2EZ Mikey2");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 34, "Made by UR2EZ");
    canvas_draw_str(canvas, 2, 50, "Add a key to a vehicle");
    canvas_draw_str(canvas, 2, 60, "you own. Any key to start");
}

static bool mikey2_splash_input(InputEvent* event, void* context) {
    Mikey2StandaloneApp* app = context;
    if(event->type == InputTypeShort || event->type == InputTypeLong ||
       event->type == InputTypeRepeat) {
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2AppViewMenu);
        return true;
    }
    return false;
}

static uint32_t mikey2_splash_previous(void* context) {
    (void)context;
    return Mikey2AppViewMenu;
}

/* ------------------------------------------------------------------ */
/* Info text box (About / locked message)                              */
/* ------------------------------------------------------------------ */

static void mikey2_show_info(Mikey2StandaloneApp* app, const char* text) {
    snprintf(app->info_text, sizeof(app->info_text), "%s", text);
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->info_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2AppViewInfo);
}

static void mikey2_show_about(Mikey2StandaloneApp* app) {
    mikey2_show_info(
        app,
        "UR2EZ Mikey2 v1.1\n"
        "Made by UR2EZ\n"
        "\n"
        "Add a key to a vehicle you\n"
        "own, with a dealer-issued\n"
        "PIN. OFF by default.\n"
        "\n"
        "No guessing, no bypass,\n"
        "no brute force. A 4-digit\n"
        "PIN is 10,000 combos and\n"
        "the SKIM locks after 3\n"
        "wrong PINs = 1-hour\n"
        "lockout. PIN is masked,\n"
        "never logged.\n"
        "\n"
        "Vehicle profile, PIN entry\n"
        "(4-6 digits), Security-\n"
        "Access + Add Key, verify\n"
        "and result log, PIN-read\n"
        "status per make, Demo mode.\n"
        "\n"
        "Transport: ELM327 UART\n"
        "(GPIO 13/14, 38400 baud).\n"
        "Not tested on live\n"
        "hardware yet - use Demo\n"
        "mode first.\n");
}

static uint32_t mikey2_info_previous(void* context) {
    (void)context;
    return Mikey2AppViewMenu;
}

/* ------------------------------------------------------------------ */
/* Mikey2 enable confirm (hub's exact warning)                    */
/* ------------------------------------------------------------------ */

static void mikey2_confirm_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "ENABLE MIKEY2?");
    canvas_draw_str(canvas, 2, 20, "Only use on a vehicle");
    canvas_draw_str(canvas, 2, 30, "you own. PIN must be");
    canvas_draw_str(canvas, 2, 40, "dealer-issued for that");
    canvas_draw_str(canvas, 2, 50, "vehicle. No bypass.");
    canvas_draw_str(canvas, 2, 62, "OK=enable  Back=cancel");
}

static bool mikey2_confirm_input(InputEvent* event, void* context) {
    Mikey2StandaloneApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        app->state->mikey2_enabled = true;
        mikey2_settings_save(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2AppViewMenu);
        return true;
    }
    return false;
}

static uint32_t mikey2_confirm_previous(void* context) {
    (void)context;
    return Mikey2AppViewMenu;
}

/* ------------------------------------------------------------------ */
/* Menu (Submenu)                                                      */
/* ------------------------------------------------------------------ */

static void mikey2_menu_callback(void* context, uint32_t index);

/* v1.1: the toggle label is updated with
 * submenu_change_item_label (the BlueScan/FreqID pattern — the
 * label string is copied by the submenu). The old code rebuilt
 * the whole menu with submenu_reset() inside the menu view's
 * enter callback on EVERY entry to the menu, including the
 * splash -> menu transition where the crash happened. That
 * reset-on-enter path is gone: the menu is built once, and only
 * the toggle label ever changes. */
static void mikey2_menu_update_toggle_label(Mikey2StandaloneApp* app) {
    char toggle_label[32];
    snprintf(
        toggle_label,
        sizeof(toggle_label),
        "Mikey2: %s",
        app->state->mikey2_enabled ? "ON" : "OFF");
    submenu_change_item_label(app->submenu, Mikey2AppMenuToggle, toggle_label);
}

static void mikey2_menu_rebuild(Mikey2StandaloneApp* app) {
    submenu_reset(app->submenu);
    char toggle_label[32];
    snprintf(
        toggle_label,
        sizeof(toggle_label),
        "Mikey2: %s",
        app->state->mikey2_enabled ? "ON" : "OFF");
    submenu_add_item(app->submenu, toggle_label, Mikey2AppMenuToggle, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "Enter Mikey2", Mikey2AppMenuEnter, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "About", Mikey2AppMenuAbout, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "Exit", Mikey2AppMenuExit, mikey2_menu_callback, app);
}

static void mikey2_menu_callback(void* context, uint32_t index) {
    Mikey2StandaloneApp* app = context;
    switch((Mikey2AppMenuItem)index) {
    case Mikey2AppMenuToggle:
        if(app->state->mikey2_enabled) {
            /* OFF is one tap, no confirm. Label only — no
             * submenu_reset here (see mikey2_menu_update_toggle_label). */
            app->state->mikey2_enabled = false;
            mikey2_settings_save(app);
            mikey2_menu_update_toggle_label(app);
        } else {
            view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2AppViewConfirm);
        }
        break;
    case Mikey2AppMenuEnter:
        if(!app->state->mikey2_enabled) {
            mikey2_show_info(
                app,
                "Mikey2 OFF\n"
                "\n"
                "Mikey2 OFF - turn it\n"
                "ON to use.\n"
                "\n"
                "Menu: Mikey2: OFF\n"
                "-> ON (asks once).\n");
        } else {
            app->selected = Mikey2AppMenuEnter;
            view_dispatcher_stop(app->view_dispatcher);
        }
        break;
    case Mikey2AppMenuAbout:
        mikey2_show_about(app);
        break;
    case Mikey2AppMenuExit:
        app->selected = Mikey2AppMenuExit;
        view_dispatcher_stop(app->view_dispatcher);
        break;
    default:
        break;
    }
}

static bool mikey2_navigation_callback(void* context) {
    Mikey2StandaloneApp* app = context;
    /* Back from the menu exits the app. */
    app->selected = Mikey2AppMenuExit;
    return false;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / entry                                                */
/* ------------------------------------------------------------------ */

static Mikey2StandaloneApp* mikey2_app_alloc(HubState* state) {
    Mikey2StandaloneApp* app = malloc(sizeof(Mikey2StandaloneApp));
    memset(app, 0, sizeof(Mikey2StandaloneApp));
    app->state = state;
    app->selected = Mikey2AppMenuCount;

    app->gui = furi_record_open(RECORD_GUI);
    app->storage = furi_record_open(RECORD_STORAGE);
    mikey2_settings_load(app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, mikey2_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    /* Splash. */
    app->splash_view = view_alloc();
    view_set_context(app->splash_view, app);
    view_set_draw_callback(app->splash_view, mikey2_splash_draw);
    view_set_input_callback(app->splash_view, mikey2_splash_input);
    view_set_previous_callback(app->splash_view, mikey2_splash_previous);
    view_dispatcher_add_view(app->view_dispatcher, Mikey2AppViewSplash, app->splash_view);

    /* Menu. Built once here (mikey2_menu_rebuild); the toggle label
     * is updated in place after that — no enter-callback rebuild
     * (v1.1: the old enter-callback submenu_reset ran on every
     * splash -> menu transition, the crash path). */
    app->submenu = submenu_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, Mikey2AppViewMenu, submenu_get_view(app->submenu));

    /* Confirm. */
    app->confirm_view = view_alloc();
    view_set_context(app->confirm_view, app);
    view_set_draw_callback(app->confirm_view, mikey2_confirm_draw);
    view_set_input_callback(app->confirm_view, mikey2_confirm_input);
    view_set_previous_callback(app->confirm_view, mikey2_confirm_previous);
    view_dispatcher_add_view(app->view_dispatcher, Mikey2AppViewConfirm, app->confirm_view);

    /* About / info text. */
    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_dispatcher_add_view(
        app->view_dispatcher, Mikey2AppViewInfo, text_box_get_view(app->text_box));
    view_set_previous_callback(text_box_get_view(app->text_box), mikey2_info_previous);

    return app;
}

static void mikey2_app_free(Mikey2StandaloneApp* app) {
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2AppViewSplash);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2AppViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2AppViewConfirm);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2AppViewInfo);
    view_free(app->splash_view);
    submenu_free(app->submenu);
    view_free(app->confirm_view);
    text_box_free(app->text_box);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t mikey2_app(void* p) {
    (void)p;
    HubState state;
    hub_state_init(&state); /* mikey2_enabled defaults OFF */

    /* v1.1: single run, no loop. The old code re-allocated the
     * whole standalone dispatcher in a while(1) loop after
     * mikey2_run() returned, then re-allocated it again — a second
     * dispatcher lifetime that was never proven on hardware and
     * sat on the crash path (splash -> menu -> module -> menu
     * again). The OBD/CAN/Key splits do this instead: splash
     * once, run the module once, exit. "Back to Hub" in the
     * module menu therefore exits the app, exactly like the
     * other three splits. */
    Mikey2StandaloneApp* app = mikey2_app_alloc(&state);
    mikey2_menu_rebuild(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2AppViewSplash);
    view_dispatcher_run(app->view_dispatcher);
    Mikey2AppMenuItem selected = app->selected;
    mikey2_app_free(app);

    if(selected == Mikey2AppMenuEnter) {
        /* mikey2_run returns at once unless mikey2_enabled is set. */
        state.mikey2_enabled = true;
        if(hub_enter_module(&state, HubModuleMikey2)) {
            mikey2_run(&state);
            hub_exit_module(&state);
        }
    }
    return 0;
}
