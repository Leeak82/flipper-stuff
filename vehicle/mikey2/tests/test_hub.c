/*
 * test_hub.c — host tests for hub_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I.. -o /tmp/hub_logic_test tests/test_hub.c ../hub_logic.c
 *   /tmp/hub_logic_test
 *
 * Covers what the hub itself guarantees, since the radio/UART
 * behaviour lives on the Flipper and cannot run here:
 *  - menu routing: every hub menu item maps to the right module
 *  - enter/exit state: one module at a time, resource owned while
 *    active and released on exit, never both resources at once
 *  - beep default: beeps on (muted == false) until toggled
 */
#include <stdio.h>
#include <string.h>

#include "hub_logic.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                        \
    do {                                                   \
        checks++;                                          \
        if(!(cond)) {                                      \
            failures++;                                    \
            printf("FAIL line %d: %s\n", __LINE__, #cond); \
        }                                                  \
    } while(0)

int main(void) {
    HubState s;
    hub_state_init(&s);

    /* Fresh state: nothing active, no resource, beep on. */
    CHECK(s.active == HubModuleNone);
    CHECK(s.resource == HubResNone);
    CHECK(s.beep_muted == false);
    CHECK(s.splash_shown == false);
    /* Mikey2 defaults OFF — the toggle must be turned on
     * deliberately, with the confirm screen, every fresh start
     * until it is persisted on. */
    CHECK(s.mikey2_enabled == false);

    /* Settings file: only the Mikey2 toggle persists.
     * Round-trip, both values, garbage tolerated, missing key
     * leaves the default (OFF). */
    char settings[32];
    hub_settings_serialize(settings, sizeof(settings), &s);
    CHECK(strcmp(settings, "mikey2=0\n") == 0);
    CHECK(hub_settings_parse("mikey2=1\n", &s));
    CHECK(s.mikey2_enabled == true);
    hub_settings_serialize(settings, sizeof(settings), &s);
    CHECK(strcmp(settings, "mikey2=1\n") == 0);
    CHECK(hub_settings_parse("mikey2=0\n", &s));
    CHECK(s.mikey2_enabled == false);
    CHECK(!hub_settings_parse("beep=1\n", &s)); /* unknown key ignored */
    CHECK(s.mikey2_enabled == false);
    CHECK(!hub_settings_parse("", &s));
    CHECK(!hub_settings_parse(NULL, &s));
    hub_settings_serialize(NULL, 0, &s); /* NULL-safe */
    CHECK(hub_settings_parse("junk\nmikey2=1\nmore junk\n", &s));
    CHECK(s.mikey2_enabled == true);

    /* Labels: every runnable module has a label, and the labels
     * are the hub menu strings. Vehicle-only hub: no BlueScan,
     * no FreqID — those stay as their own separate .faps. */
    CHECK(strcmp(hub_module_label(HubModuleObd), "OBD Gauges") == 0);
    CHECK(strcmp(hub_module_label(HubModuleCan), "CAN Switches") == 0);
    CHECK(strcmp(hub_module_label(HubModuleKey), "Key Backup") == 0);
    CHECK(strcmp(hub_module_label(HubModuleMikey2), "Mikey2 / Add Key") == 0);
    CHECK(strcmp(hub_module_label(HubModuleExit), "Exit") == 0);

    /* Resource ownership: Key Backup alone holds the CC1101
     * (remote read/emulate); the three UART modules share the
     * USART. */
    CHECK(hub_module_resource(HubModuleKey) == HubResRadio);
    CHECK(hub_module_resource(HubModuleObd) == HubResUart);
    CHECK(hub_module_resource(HubModuleCan) == HubResUart);
    CHECK(hub_module_resource(HubModuleMikey2) == HubResUart);
    CHECK(hub_module_resource(HubModuleNone) == HubResNone);
    CHECK(hub_module_resource(HubModuleExit) == HubResNone);

    /* Enter/exit: one module at a time, resource held while
     * active, released on exit. A second enter while one is
     * active must fail — that is what stops the radio and the
     * UART from ever being owned twice. */
    CHECK(hub_enter_module(&s, HubModuleKey));
    CHECK(s.active == HubModuleKey);
    CHECK(s.resource == HubResRadio);
    CHECK(!hub_enter_module(&s, HubModuleObd)); /* module busy */
    CHECK(s.active == HubModuleKey);
    CHECK(s.resource == HubResRadio);
    hub_exit_module(&s);
    CHECK(s.active == HubModuleNone);
    CHECK(s.resource == HubResNone);

    /* UART module after a radio module: clean hand-off, no
     * resource left held over. */
    CHECK(hub_enter_module(&s, HubModuleObd));
    CHECK(s.resource == HubResUart);
    hub_exit_module(&s);
    CHECK(hub_enter_module(&s, HubModuleCan));
    CHECK(s.resource == HubResUart);
    hub_exit_module(&s);

    /* Enter rejects non-modules; exit with nothing active is safe. */
    CHECK(!hub_enter_module(&s, HubModuleNone));
    CHECK(!hub_enter_module(&s, HubModuleExit));
    CHECK(!hub_enter_module(&s, HubModuleCount));
    CHECK(s.active == HubModuleNone);
    hub_exit_module(&s);
    CHECK(s.active == HubModuleNone);
    CHECK(s.resource == HubResNone);

    /* NULL safety. */
    CHECK(!hub_enter_module(NULL, HubModuleKey));
    hub_exit_module(NULL);
    hub_state_init(NULL);

    /* Full walk: every runnable module enters and exits cleanly
     * in turn, like the hub menu loop does. */
    for(int m = HubModuleObd; m < HubModuleExit; m++) {
        CHECK(hub_enter_module(&s, (HubModule)m));
        CHECK(s.resource == hub_module_resource((HubModule)m));
        hub_exit_module(&s);
        CHECK(s.active == HubModuleNone);
        CHECK(s.resource == HubResNone);
    }

    if(failures == 0) {
        printf("hub_logic: all %d checks passed\n", checks);
        return 0;
    }
    printf("hub_logic: %d of %d checks FAILED\n", failures, checks);
    return 1;
}
