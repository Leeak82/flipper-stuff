/*
 * main.c — UR2EZ CAN: standalone entry point for CAN Switches.
 *
 * This is the only new code in this app. can_switches.c,
 * can_logic.c and hub_logic.c are copied verbatim from the
 * UR2EZ Hub — no CAN feature was cut, slimmed or changed.
 *
 * Flow: splash ("UR2EZ CAN" / "Made by UR2EZ", any key dismisses)
 * -> can_switches_run(&state) with a HubState from
 * hub_state_init() (carries the global beep setting) -> when the
 * user picks "Back to Hub" on the module menu, can_switches_run
 * returns and this app exits (return 0). There is no hub menu
 * here: "Back to Hub" means exit the app.
 */
#include <furi.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <input/input.h>

#include "hub_logic.h"

int32_t can_switches_run(HubState* hub);

typedef enum {
    CanSplashView,
} CanSplashViewId;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    View* splash_view;
} CanSplashApp;

static void can_splash_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 20, "UR2EZ CAN");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 34, "Made by UR2EZ");
    canvas_draw_str(canvas, 2, 48, "CAN comfort switches");
    canvas_draw_str(canvas, 2, 60, "Any key to start");
}

static bool can_splash_input(InputEvent* event, void* context) {
    CanSplashApp* app = context;
    if(event->type == InputTypeShort || event->type == InputTypeLong ||
       event->type == InputTypeRepeat) {
        view_dispatcher_stop(app->view_dispatcher);
        return true;
    }
    return false;
}

static uint32_t can_splash_previous(void* context) {
    (void)context;
    /* Back from the splash dismisses it too (handled by the
     * navigation callback below, which stops the dispatcher). */
    return CanSplashView;
}

static bool can_splash_nav(void* context) {
    (void)context;
    /* Back key: stop the splash dispatcher. */
    return false;
}

int32_t ur2ez_can_app(void* p) {
    (void)p;
    HubState state;
    hub_state_init(&state);

    /* Splash: any key dismisses. */
    CanSplashApp splash;
    memset(&splash, 0, sizeof(splash));
    splash.gui = furi_record_open(RECORD_GUI);
    splash.view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(splash.view_dispatcher, &splash);
    view_dispatcher_set_navigation_event_callback(splash.view_dispatcher, can_splash_nav);
    view_dispatcher_attach_to_gui(
        splash.view_dispatcher, splash.gui, ViewDispatcherTypeFullscreen);
    splash.splash_view = view_alloc();
    view_set_context(splash.splash_view, &splash);
    view_set_draw_callback(splash.splash_view, can_splash_draw);
    view_set_input_callback(splash.splash_view, can_splash_input);
    view_set_previous_callback(splash.splash_view, can_splash_previous);
    view_dispatcher_add_view(splash.view_dispatcher, CanSplashView, splash.splash_view);
    view_dispatcher_switch_to_view(splash.view_dispatcher, CanSplashView);
    view_dispatcher_run(splash.view_dispatcher);
    view_dispatcher_remove_view(splash.view_dispatcher, CanSplashView);
    view_free(splash.splash_view);
    view_dispatcher_free(splash.view_dispatcher);
    furi_record_close(RECORD_GUI);

    /* Full CAN Switches module, verbatim from the hub. Returns
     * when the user picks "Back to Hub" on the module menu —
     * here that exits the app. */
    can_switches_run(&state);
    return 0;
}
