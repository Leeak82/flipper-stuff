/*
 * main.c — UR2EZ OBD (standalone).
 *
 * The OBD Gauges module split out of the UR2EZ Hub into its own
 * .fap, byte-for-byte the same module code (obd_gauges.c /
 * obd_logic.c / obd_dtc.h untouched). The hub was 187,308 bytes
 * and too big to load on the Flipper; this split exists so the
 * same OBD features fit in their own app.
 *
 * Flow: splash ("UR2EZ OBD" / "Made by UR2EZ", any key dismisses)
 * -> obd_gauges_run() with a HubState from hub_state_init().
 *
 * Standalone behaviour: there is no hub to go back to. When the
 * user picks "Back to Hub" on the OBD menu, obd_gauges_run()
 * returns and this app exits (return 0). That menu label is
 * unchanged from the hub on purpose — no module code was edited.
 *
 * Made by UR2EZ.
 */
#include <furi.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <input/input.h>

#include "hub_logic.h"

/* Entry point of the OBD module (obd_gauges.c). Declared here
 * instead of a modules.h so this app needs no hub header. */
int32_t obd_gauges_run(HubState* hub);

typedef enum {
    ObdStandaloneViewSplash,
} ObdStandaloneView;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    View* splash_view;
    bool back_pressed;
} ObdStandaloneApp;

static void obd_splash_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    /* Small gauge dial, top left. */
    canvas_draw_circle(canvas, 20, 20, 14);
    canvas_draw_line(canvas, 20, 20, 30, 10);
    canvas_draw_dot(canvas, 20, 20);
    /* Wordmark. */
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 42, 20, "UR2EZ OBD");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 42, 32, "Made by UR2EZ");
    canvas_draw_str(canvas, 42, 48, "Live OBD diagnostics");
    canvas_draw_str(canvas, 42, 60, "Any key to start");
}

static bool obd_splash_input(InputEvent* event, void* context) {
    ObdStandaloneApp* app = context;
    if(event->type == InputTypeShort || event->type == InputTypeLong ||
       event->type == InputTypeRepeat) {
        if(event->key == InputKeyBack) app->back_pressed = true;
        view_dispatcher_stop(app->view_dispatcher);
        return true;
    }
    return false;
}

static uint32_t obd_splash_previous(void* context) {
    (void)context;
    return ObdStandaloneViewSplash;
}

static ObdStandaloneApp* obd_standalone_alloc(void) {
    ObdStandaloneApp* app = malloc(sizeof(ObdStandaloneApp));
    memset(app, 0, sizeof(ObdStandaloneApp));

    app->gui = furi_record_open(RECORD_GUI);
    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->splash_view = view_alloc();
    view_set_context(app->splash_view, app);
    view_set_draw_callback(app->splash_view, obd_splash_draw);
    view_set_input_callback(app->splash_view, obd_splash_input);
    view_set_previous_callback(app->splash_view, obd_splash_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdStandaloneViewSplash, app->splash_view);

    return app;
}

static void obd_standalone_free(ObdStandaloneApp* app) {
    view_dispatcher_remove_view(app->view_dispatcher, ObdStandaloneViewSplash);
    view_free(app->splash_view);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t ur2ez_obd_app(void* p) {
    (void)p;
    HubState state;
    hub_state_init(&state);

    /* Splash: any key dismisses. Back on the splash exits the
     * app without opening OBD. */
    ObdStandaloneApp* app = obd_standalone_alloc();
    view_dispatcher_switch_to_view(app->view_dispatcher, ObdStandaloneViewSplash);
    view_dispatcher_run(app->view_dispatcher);
    bool back = app->back_pressed;
    obd_standalone_free(app);
    if(back) return 0;

    /* Full OBD module, verbatim from the hub. When it returns
     * (user picked "Back to Hub" on the module menu) there is no
     * hub to return to, so the app exits. */
    obd_gauges_run(&state);
    return 0;
}
