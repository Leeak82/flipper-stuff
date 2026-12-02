/*
 * ur2ez_hub.c — UR2EZ Hub: one .fap holding Anthony's vehicle apps.
 *
 * VEHICLE ONLY. GovScan and FreqID are NOT in this app — they stay
 * as their own separate .faps.
 *
 * Hub menu -> pick a module -> the module runs its own
 * ViewDispatcher until "Back to Hub" (or Back on its menu) ->
 * hub menu comes back. The hub owns no radio and no UART; each
 * module owns its resource while it runs and releases it in its
 * free path, so nothing is ever left running in the background
 * and the CC1101 / USART is never double-owned.
 *
 * Made by UR2EZ.
 *
 * Modules (see README.md for the honest limits of each):
 *   OBD Gauges v1.0   live OBD-II diagnostics + DTCs, Demo mode
 *   CAN Switches v1.0 CAN comfort switches, listen-only default
 *   Key Backup v1.0   own fob/garage remote backup + emulate
 *   Immobilizer v1.0  Add Key with a dealer-issued PIN.
 *                     ON/OFF toggle, DEFAULT OFF. No guessing:
 *                     a 4-digit PIN is 10,000 combos and the
 *                     SKIM locks after 3 wrong PINs (1-hour
 *                     lockout). PIN is masked, never logged.
 */
#include <furi.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/text_box.h>
#include <input/input.h>
#include <storage/storage.h>

#include "hub_logic.h"
#include "modules.h"

#define HUB_SETTINGS_PATH "/ext/apps_data/ur2ez_hub/hub_settings.txt"
#define HUB_SETTINGS_DIR  "/ext/apps_data/ur2ez_hub"
#define HUB_TIMER_MS      100

typedef enum {
    HubViewSplash,
    HubViewMenu,
    HubViewConfirm,
    HubViewInfo,
} HubView;

typedef enum {
    HubMenuObd,
    HubMenuCan,
    HubMenuKey,
    HubMenuImmo,
    HubMenuImmoToggle,
    HubMenuBeep,
    HubMenuAbout,
    HubMenuExit,
    HubMenuCount,
} HubMenuItem;

typedef struct {
    Gui* gui;
    Storage* storage;
    ViewDispatcher* view_dispatcher;
    TextBox* text_box;
    View* splash_view;
    View* menu_view;
    View* confirm_view;
    FuriTimer* timer;
    HubState* state;
    HubModule selected;
    uint32_t tick;
    int menu_sel;
    char info_text[2600];
} HubApp;

typedef struct {
    int sel;
    int scroll;
    bool immo_enabled;
    bool beep_muted;
    uint32_t tick;
} HubMenuModel;

typedef struct {
    uint32_t tick;
} HubSplashModel;

/* ------------------------------------------------------------------ */
/* Settings file (Immobilizer toggle, persisted)                       */
/* ------------------------------------------------------------------ */

static void hub_settings_load(HubApp* app) {
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, HUB_SETTINGS_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char text[64];
        uint16_t n = storage_file_read(f, (uint8_t*)text, sizeof(text) - 1);
        storage_file_close(f);
        text[n] = '\0';
        hub_settings_parse(text, app->state);
    }
    storage_file_free(f);
}

static void hub_settings_save(HubApp* app) {
    char text[32];
    hub_settings_serialize(text, sizeof(text), app->state);
    storage_simply_mkdir(app->storage, HUB_SETTINGS_DIR);
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, HUB_SETTINGS_PATH, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        storage_file_write(f, text, strlen(text));
        storage_file_close(f);
    }
    storage_file_free(f);
}

/* ------------------------------------------------------------------ */
/* Splash — animated gauge needle + car, "Made by UR2EZ"              */
/* ------------------------------------------------------------------ */

static void hub_push_splash_model(HubApp* app) {
    with_view_model(app->splash_view, HubSplashModel * model, { model->tick = app->tick; }, true);
}

static void hub_splash_draw(Canvas* canvas, void* context) {
    HubSplashModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    /* Dial, top left, needle sweeps with the tick. */
    static const int16_t sin15[9] = {0, 259, 500, 707, 866, 966, 1000, 966, 866};
    static const int16_t cos15[9] = {1000, 966, 866, 707, 500, 259, 0, -259, -500};
    int cx = 24, cy = 22, r = 16;
    /* Arc: 0..120 deg (right half of the dial). */
    for(int i = 0; i < 9; i++) {
        int x1 = cx + (r * sin15[i]) / 1000;
        int y1 = cy - (r * cos15[i]) / 1000;
        int x0 = cx + ((r - 3) * sin15[i]) / 1000;
        int y0 = cy - ((r - 3) * cos15[i]) / 1000;
        canvas_draw_line(canvas, x0, y0, x1, y1);
    }
    int idx = (int)((m->tick / 3) % 9);
    int nx = cx + ((r - 4) * sin15[idx]) / 1000;
    int ny = cy - ((r - 4) * cos15[idx]) / 1000;
    canvas_draw_line(canvas, cx, cy, nx, ny);
    canvas_draw_dot(canvas, cx, cy);
    /* Wordmark. */
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 46, 20, "UR2EZ");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 46, 32, "Made by UR2EZ");
    /* Car silhouette, bottom left. */
    canvas_draw_line(canvas, 10, 50, 38, 50); /* body base */
    canvas_draw_line(canvas, 10, 50, 12, 44);
    canvas_draw_line(canvas, 12, 44, 18, 42);
    canvas_draw_line(canvas, 18, 42, 28, 42);
    canvas_draw_line(canvas, 28, 42, 34, 44);
    canvas_draw_line(canvas, 34, 44, 38, 50);
    canvas_draw_circle(canvas, 17, 51, 3);
    canvas_draw_circle(canvas, 31, 51, 3);
    canvas_draw_str(canvas, 46, 48, "4 tools in one app");
    canvas_draw_str(canvas, 46, 60, "Any key to start");
}

static bool hub_splash_input(InputEvent* event, void* context) {
    HubApp* app = context;
    if(event->type == InputTypeShort || event->type == InputTypeLong ||
       event->type == InputTypeRepeat) {
        view_dispatcher_switch_to_view(app->view_dispatcher, HubViewMenu);
        return true;
    }
    return false;
}

static void hub_splash_enter(void* context) {
    HubApp* app = context;
    hub_push_splash_model(app);
}

static uint32_t hub_splash_previous(void* context) {
    (void)context;
    return HubViewMenu;
}

/* ------------------------------------------------------------------ */
/* Menu — custom view with drawn icons per module                     */
/* ------------------------------------------------------------------ */

static void hub_push_menu_model(HubApp* app) {
    with_view_model(
        app->menu_view,
        HubMenuModel * model,
        {
            model->sel = app->menu_sel;
            model->scroll = app->menu_sel > 4 ? app->menu_sel - 4 : 0;
            model->immo_enabled = app->state->immo_enabled;
            model->beep_muted = app->state->beep_muted;
            model->tick = app->tick;
        },
        true);
}

/* 9x9 icons, drawn at (x, y) top-left. */
static void hub_icon_draw(Canvas* canvas, int x, int y, HubMenuItem item, bool immo_on) {
    switch(item) {
    case HubMenuObd: {
        /* Gauge: arc + needle. */
        canvas_draw_circle(canvas, x + 4, y + 4, 4);
        canvas_draw_line(canvas, x + 4, y + 4, x + 7, y + 2);
        break;
    }
    case HubMenuCan: {
        /* Switch: frame + toggle nub. */
        canvas_draw_frame(canvas, x, y + 1, 9, 6);
        canvas_draw_box(canvas, x + 5, y + 2, 3, 4);
        break;
    }
    case HubMenuKey: {
        /* Key: bow + shaft + teeth. */
        canvas_draw_circle(canvas, x + 2, y + 4, 2);
        canvas_draw_line(canvas, x + 4, y + 4, x + 8, y + 4);
        canvas_draw_line(canvas, x + 7, y + 4, x + 7, y + 6);
        break;
    }
    case HubMenuImmo:
    case HubMenuImmoToggle: {
        /* Chip: square + pins. */
        canvas_draw_frame(canvas, x + 1, y + 1, 7, 7);
        canvas_draw_line(canvas, x + 3, y, x + 3, y + 1);
        canvas_draw_line(canvas, x + 6, y, x + 6, y + 1);
        canvas_draw_line(canvas, x + 3, y + 8, x + 3, y + 9);
        canvas_draw_line(canvas, x + 6, y + 8, x + 6, y + 9);
        canvas_draw_line(canvas, x, y + 3, x + 1, y + 3);
        canvas_draw_line(canvas, x, y + 6, x + 1, y + 6);
        if(item == HubMenuImmoToggle && !immo_on) {
            /* Locked: slash through the chip. */
            canvas_draw_line(canvas, x, y + 8, x + 8, y);
        }
        break;
    }
    case HubMenuBeep: {
        /* Speaker: cone + waves. */
        canvas_draw_line(canvas, x + 1, y + 3, x + 3, y + 3);
        canvas_draw_line(canvas, x + 3, y + 3, x + 6, y + 1);
        canvas_draw_line(canvas, x + 6, y + 1, x + 6, y + 7);
        canvas_draw_line(canvas, x + 6, y + 7, x + 3, y + 5);
        canvas_draw_line(canvas, x + 3, y + 5, x + 1, y + 5);
        canvas_draw_line(canvas, x + 1, y + 5, x + 1, y + 3);
        break;
    }
    case HubMenuAbout: {
        /* Wrench: handle + open jaw. */
        canvas_draw_line(canvas, x + 1, y + 7, x + 6, y + 2);
        canvas_draw_circle(canvas, x + 6, y + 2, 2);
        break;
    }
    case HubMenuExit: {
        /* Door + arrow out. */
        canvas_draw_frame(canvas, x + 1, y, 6, 9);
        canvas_draw_line(canvas, x + 6, y + 4, x + 8, y + 4);
        break;
    }
    default:
        break;
    }
}

static void hub_menu_draw(Canvas* canvas, void* context) {
    HubMenuModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 8, "UR2EZ Hub — vehicle tools");
    static const char* labels[HubMenuCount] = {
        "OBD Gauges",
        "CAN Switches",
        "Key Backup",
        "Immobilizer / Add Key",
        NULL, /* toggle, built below */
        NULL, /* beep, built below */
        "About",
        "Exit",
    };
    for(int r = 0; r < 5; r++) {
        int row = m->scroll + r;
        if(row >= HubMenuCount) break;
        int y = 17 + r * 9;
        char buf[32];
        const char* label = labels[row];
        if(row == HubMenuImmoToggle) {
            snprintf(buf, sizeof(buf), "Immobilizer: %s", m->immo_enabled ? "ON" : "OFF");
            label = buf;
        } else if(row == HubMenuBeep) {
            snprintf(buf, sizeof(buf), "Beep: %s", m->beep_muted ? "OFF" : "ON");
            label = buf;
        }
        if(row == m->sel) {
            canvas_draw_box(canvas, 0, y - 7, 128, 10);
            canvas_set_color(canvas, ColorWhite);
            hub_icon_draw(canvas, 2, y - 7, (HubMenuItem)row, m->immo_enabled);
            canvas_draw_str(canvas, 14, y, label);
            canvas_set_color(canvas, ColorBlack);
        } else {
            hub_icon_draw(canvas, 2, y - 7, (HubMenuItem)row, m->immo_enabled);
            canvas_draw_str(canvas, 14, y, label);
        }
    }
}

static void hub_show_info(HubApp* app, const char* text) {
    snprintf(app->info_text, sizeof(app->info_text), "%s", text);
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->info_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, HubViewInfo);
}

static void hub_show_about(HubApp* app) {
    hub_show_info(
        app,
        "UR2EZ Hub v1.0\n"
        "Made by UR2EZ\n"
        "\n"
        "Four vehicle tools in one app:\n"
        " OBD Gauges - live diagnostics,\n"
        "  DTCs, misfire, readiness,\n"
        "  Sensor Health, odometer\n"
        " CAN Switches - comfort\n"
        "  switches, listen-only by\n"
        "  default, live button edit\n"
        " Key Backup - back up YOUR\n"
        "  OWN fob/remote, rename\n"
        "  saved backups live\n"
        " Immobilizer / Add Key -\n"
        "  program a key with a\n"
        "  dealer-issued PIN for a\n"
        "  vehicle you own. OFF by\n"
        "  default. No guessing, no\n"
        "  bypass, no brute force.\n"
        "\n"
        "IMMOBILIZER TOGGLE\n"
        "Menu: Immobilizer: OFF/ON.\n"
        "Turning ON asks once:\n"
        "\"Only use on a vehicle you\n"
        "own. PIN must be dealer-\n"
        "issued for that vehicle.\n"
        "No bypass.\" OK enables it,\n"
        "Back cancels. Turning OFF\n"
        "is one tap, no confirm.\n"
        "Why no guessing: a 4-digit\n"
        "PIN is 10,000 combos. The\n"
        "SKIM locks after 3 wrong\n"
        "PINs = 1-hour lockout, and\n"
        "wrong guesses can lock the\n"
        "module so only a dealer\n"
        "can unlock it - costing\n"
        "more than the ~$200 PIN.\n"
        "\n"
        "Beep is one global setting:\n"
        "it follows every module.\n"
        "Pick a module, Back on its\n"
        "menu (or Back to Hub)\n"
        "returns here. Nothing runs\n"
        "in the background.\n"
        "\n"
        "Honest limits: OBD/CAN need\n"
        "CAN on the port (US 2006+)\n"
        "- a 2003 Ram is PCI, no\n"
        "CAN. Key Backup is your own\n"
        "keys only. Nothing tested\n"
        "on a live car yet - use\n"
        "Demo first.\n");
}

static bool hub_menu_input(InputEvent* event, void* context) {
    HubApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp) {
        if(app->menu_sel > 0) app->menu_sel--;
        hub_push_menu_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->menu_sel < HubMenuCount - 1) app->menu_sel++;
        hub_push_menu_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        switch(app->menu_sel) {
        case HubMenuObd:
            app->selected = HubModuleObd;
            view_dispatcher_stop(app->view_dispatcher);
            break;
        case HubMenuCan:
            app->selected = HubModuleCan;
            view_dispatcher_stop(app->view_dispatcher);
            break;
        case HubMenuKey:
            app->selected = HubModuleKey;
            view_dispatcher_stop(app->view_dispatcher);
            break;
        case HubMenuImmo:
            if(!app->state->immo_enabled) {
                hub_show_info(
                    app,
                    "Immobilizer OFF\n"
                    "\n"
                    "Turn it ON in Settings\n"
                    "to use it.\n"
                    "\n"
                    "Menu: Immobilizer: OFF\n"
                    "-> ON (asks once).\n");
            } else {
                app->selected = HubModuleImmo;
                view_dispatcher_stop(app->view_dispatcher);
            }
            break;
        case HubMenuImmoToggle:
            if(app->state->immo_enabled) {
                /* OFF is one tap, no confirm. */
                app->state->immo_enabled = false;
                hub_settings_save(app);
                hub_push_menu_model(app);
            } else {
                view_dispatcher_switch_to_view(app->view_dispatcher, HubViewConfirm);
            }
            break;
        case HubMenuBeep:
            app->state->beep_muted = !app->state->beep_muted;
            hub_push_menu_model(app);
            break;
        case HubMenuAbout:
            hub_show_about(app);
            break;
        case HubMenuExit:
            app->selected = HubModuleExit;
            view_dispatcher_stop(app->view_dispatcher);
            break;
        default:
            break;
        }
        return true;
    }
    return false;
}

static void hub_menu_enter(void* context) {
    HubApp* app = context;
    hub_push_menu_model(app);
}

static bool hub_navigation_callback(void* context) {
    HubApp* app = context;
    /* Back from the menu exits the hub. */
    app->selected = HubModuleExit;
    return false;
}

/* ------------------------------------------------------------------ */
/* Immobilizer enable confirm                                          */
/* ------------------------------------------------------------------ */

static void hub_confirm_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "ENABLE IMMOBILIZER?");
    canvas_draw_str(canvas, 2, 20, "Only use on a vehicle");
    canvas_draw_str(canvas, 2, 30, "you own. PIN must be");
    canvas_draw_str(canvas, 2, 40, "dealer-issued for that");
    canvas_draw_str(canvas, 2, 50, "vehicle. No bypass.");
    canvas_draw_str(canvas, 2, 62, "OK=enable  Back=cancel");
}

static bool hub_confirm_input(InputEvent* event, void* context) {
    HubApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        app->state->immo_enabled = true;
        hub_settings_save(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, HubViewMenu);
        return true;
    }
    return false;
}

static uint32_t hub_confirm_previous(void* context) {
    (void)context;
    return HubViewMenu;
}

static uint32_t hub_info_previous(void* context) {
    (void)context;
    return HubViewMenu;
}

/* ------------------------------------------------------------------ */
/* Timer + alloc / free / entry                                        */
/* ------------------------------------------------------------------ */

static void hub_timer_callback(void* context) {
    HubApp* app = context;
    app->tick++;
    hub_push_splash_model(app);
    hub_push_menu_model(app);
}

static HubApp* hub_app_alloc(HubState* state) {
    HubApp* app = malloc(sizeof(HubApp));
    memset(app, 0, sizeof(HubApp));
    app->state = state;
    app->selected = HubModuleNone;

    app->gui = furi_record_open(RECORD_GUI);
    app->storage = furi_record_open(RECORD_STORAGE);
    hub_settings_load(app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, hub_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    /* Splash. */
    app->splash_view = view_alloc();
    view_set_context(app->splash_view, app);
    view_allocate_model(app->splash_view, ViewModelTypeLocking, sizeof(HubSplashModel));
    view_set_draw_callback(app->splash_view, hub_splash_draw);
    view_set_input_callback(app->splash_view, hub_splash_input);
    view_set_enter_callback(app->splash_view, hub_splash_enter);
    view_set_previous_callback(app->splash_view, hub_splash_previous);
    view_dispatcher_add_view(app->view_dispatcher, HubViewSplash, app->splash_view);

    /* Menu. */
    app->menu_view = view_alloc();
    view_set_context(app->menu_view, app);
    view_allocate_model(app->menu_view, ViewModelTypeLocking, sizeof(HubMenuModel));
    view_set_draw_callback(app->menu_view, hub_menu_draw);
    view_set_input_callback(app->menu_view, hub_menu_input);
    view_set_enter_callback(app->menu_view, hub_menu_enter);
    view_dispatcher_add_view(app->view_dispatcher, HubViewMenu, app->menu_view);

    /* Confirm. */
    app->confirm_view = view_alloc();
    view_set_context(app->confirm_view, app);
    view_set_draw_callback(app->confirm_view, hub_confirm_draw);
    view_set_input_callback(app->confirm_view, hub_confirm_input);
    view_set_previous_callback(app->confirm_view, hub_confirm_previous);
    view_dispatcher_add_view(app->view_dispatcher, HubViewConfirm, app->confirm_view);

    /* About / info text. */
    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_dispatcher_add_view(app->view_dispatcher, HubViewInfo, text_box_get_view(app->text_box));
    view_set_previous_callback(text_box_get_view(app->text_box), hub_info_previous);

    app->timer = furi_timer_alloc(hub_timer_callback, FuriTimerTypePeriodic, app);
    furi_timer_start(app->timer, furi_ms_to_ticks(HUB_TIMER_MS));

    return app;
}

static void hub_app_free(HubApp* app) {
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
    view_dispatcher_remove_view(app->view_dispatcher, HubViewSplash);
    view_dispatcher_remove_view(app->view_dispatcher, HubViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, HubViewConfirm);
    view_dispatcher_remove_view(app->view_dispatcher, HubViewInfo);
    view_free(app->splash_view);
    view_free(app->menu_view);
    view_free(app->confirm_view);
    text_box_free(app->text_box);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_GUI);
    free(app);
}

static void hub_run_module(HubModule m, HubState* state) {
    switch(m) {
    case HubModuleObd:
        obd_gauges_run(state);
        break;
    case HubModuleCan:
        can_switches_run(state);
        break;
    case HubModuleKey:
        key_backup_run(state);
        break;
    case HubModuleImmo:
        immo_run(state);
        break;
    default:
        break;
    }
}

int32_t ur2ez_hub_app(void* p) {
    (void)p;
    HubState state;
    hub_state_init(&state);

    while(1) {
        HubApp* app = hub_app_alloc(&state);
        if(!state.splash_shown) {
            view_dispatcher_switch_to_view(app->view_dispatcher, HubViewSplash);
            state.splash_shown = true;
        } else {
            view_dispatcher_switch_to_view(app->view_dispatcher, HubViewMenu);
        }
        view_dispatcher_run(app->view_dispatcher);
        HubModule selected = app->selected;
        hub_app_free(app);

        if(selected == HubModuleExit || selected == HubModuleNone) break;
        /* One module at a time; it owns its radio/UART while it
         * runs and releases it before returning here. */
        if(!hub_enter_module(&state, selected)) break;
        hub_run_module(selected, &state);
        hub_exit_module(&state);
    }
    return 0;
}
