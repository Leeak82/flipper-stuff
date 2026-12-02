/*
 * main.c — UR2EZ Key (standalone Key Backup).
 *
 * Minimal launcher only: shows the "UR2EZ Key" splash, then hands
 * control to key_backup_run() (verbatim from the UR2EZ Hub) with a
 * HubState from hub_state_init(). When key_backup_run() returns —
 * the user picked "Back to Hub" on the Key Backup menu — there is
 * no hub to return to in this standalone build, so the app exits
 * (return 0).
 *
 * All Key Backup features live untouched in key_backup.c /
 * key_logic.c; nothing here re-implements or trims them.
 */
#include <furi.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/canvas.h>
#include <input/input.h>

#include "hub_logic.h"

int32_t key_backup_run(HubState* hub);

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    View* splash_view;
} KeySplashApp;

static void key_splash_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 30, 24, "UR2EZ Key");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 22, 38, "Made by UR2EZ");
    canvas_draw_str(canvas, 22, 52, "Any key to start");
}

static bool key_splash_input(InputEvent* event, void* context) {
    KeySplashApp* app = context;
    if(event->type == InputTypeShort || event->type == InputTypePress ||
       event->type == InputTypeLong || event->type == InputTypeRepeat) {
        view_dispatcher_stop(app->view_dispatcher);
        return true;
    }
    return false;
}

static uint32_t key_splash_previous(void* context) {
    KeySplashApp* app = context;
    view_dispatcher_stop(app->view_dispatcher);
    return VIEW_NONE;
}

int32_t ur2ez_key_app(void* p) {
    (void)p;
    HubState state;
    hub_state_init(&state);

    /* Splash: "UR2EZ Key" + "Made by UR2EZ", any key dismisses. */
    KeySplashApp splash;
    splash.gui = furi_record_open(RECORD_GUI);
    splash.view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(splash.view_dispatcher, &splash);
    view_dispatcher_attach_to_gui(
        splash.view_dispatcher, splash.gui, ViewDispatcherTypeFullscreen);
    splash.splash_view = view_alloc();
    view_set_context(splash.splash_view, &splash);
    view_set_draw_callback(splash.splash_view, key_splash_draw);
    view_set_input_callback(splash.splash_view, key_splash_input);
    view_set_previous_callback(splash.splash_view, key_splash_previous);
    view_dispatcher_add_view(splash.view_dispatcher, 0, splash.splash_view);
    view_dispatcher_switch_to_view(splash.view_dispatcher, 0);
    view_dispatcher_run(splash.view_dispatcher);
    view_dispatcher_remove_view(splash.view_dispatcher, 0);
    view_free(splash.splash_view);
    view_dispatcher_free(splash.view_dispatcher);
    furi_record_close(RECORD_GUI);

    /* Hand over to Key Backup (verbatim hub module). "Back to Hub"
     * on its menu returns here, and the standalone app exits. */
    key_backup_run(&state);
    return 0;
}
