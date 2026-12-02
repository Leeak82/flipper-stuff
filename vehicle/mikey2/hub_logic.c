/*
 * hub_logic.c — pure logic for the UR2EZ Hub (no Flipper includes).
 * See hub_logic.h. Host-tested in tests/test_hub.c.
 */
#include <stdio.h>
#include <string.h>

#include "hub_logic.h"

void hub_state_init(HubState* s) {
    if(s == NULL) return;
    s->beep_muted = false;
    s->splash_shown = false;
    s->mikey2_enabled = false; /* Mikey2 defaults OFF */
    s->active = HubModuleNone;
    s->resource = HubResNone;
}

void hub_settings_serialize(char* dst, size_t size, const HubState* s) {
    if(dst == NULL || size == 0) return;
    snprintf(dst, size, "mikey2=%d\n", (s != NULL && s->mikey2_enabled) ? 1 : 0);
}

bool hub_settings_parse(const char* text, HubState* s) {
    if(text == NULL || s == NULL) return false;
    bool found = false;
    /* One key per line; only mikey2= is known, the rest is ignored. */
    const char* cur = text;
    while(*cur != '\0') {
        if(strncmp(cur, "mikey2=", 7) == 0) {
            s->mikey2_enabled = (cur[7] == '1');
            found = true;
        }
        while(*cur != '\0' && *cur != '\n')
            cur++;
        if(*cur == '\n') cur++;
    }
    return found;
}

HubResource hub_module_resource(HubModule m) {
    switch(m) {
    case HubModuleKey:
        return HubResRadio;
    case HubModuleObd:
    case HubModuleCan:
    case HubModuleMikey2:
        return HubResUart;
    default:
        return HubResNone;
    }
}

const char* hub_module_label(HubModule m) {
    switch(m) {
    case HubModuleObd:
        return "OBD Gauges";
    case HubModuleCan:
        return "CAN Switches";
    case HubModuleKey:
        return "Key Backup";
    case HubModuleMikey2:
        return "Mikey2 / Add Key";
    case HubModuleExit:
        return "Exit";
    default:
        return "?";
    }
}

bool hub_enter_module(HubState* s, HubModule m) {
    if(s == NULL) return false;
    if(s->active != HubModuleNone) return false; /* one module at a time */
    if(m <= HubModuleNone || m >= HubModuleExit) return false;
    s->active = m;
    s->resource = hub_module_resource(m);
    return true;
}

void hub_exit_module(HubState* s) {
    if(s == NULL) return;
    s->active = HubModuleNone;
    s->resource = HubResNone;
}
