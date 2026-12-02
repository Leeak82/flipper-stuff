/*
 * hub_logic.h — pure logic for the UR2EZ Hub (no Flipper includes).
 *
 * Host-testable with plain gcc (see tests/test_hub.c). The hub is a
 * menu: it owns no radio and no UART itself. Exactly one module runs
 * at a time, and the module owns its resource (SubGHz CC1101 or
 * Flipper USART) from its alloc until its free — the hub never holds
 * either, and a module is never left running in the background when
 * the user returns to the hub menu.
 *
 * Beep is ONE global setting owned here: every module reads
 * beep_muted on entry and writes it back on exit, so toggling Beep
 * in the hub, in a module menu, or with Long OK all stay in sync.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HubModuleNone = 0,
    HubModuleObd,
    HubModuleCan,
    HubModuleKey,
    HubModuleImmo,
    HubModuleExit,
    HubModuleCount,
} HubModule;

/* Which hardware resource a module owns while it runs. */
typedef enum {
    HubResNone = 0,
    HubResRadio, /* SubGHz CC1101: Key Backup (remote read/emulate) */
    HubResUart, /* Flipper USART (GPIO 13/14): OBD / CAN / Immobilizer */
} HubResource;

/* Shared hub state, owned by the hub app and passed to each module
 * while it runs. */
typedef struct {
    bool beep_muted; /* global beep: false = beeps on */
    bool splash_shown; /* hub splash shows once per launch */
    bool immo_enabled; /* Immobilizer module unlocked (default OFF) */
    HubModule active; /* module currently running, or HubModuleNone */
    HubResource resource; /* resource the active module owns */
} HubState;

void hub_state_init(HubState* s);

/* Hub settings file (/ext/apps_data/ur2ez_hub/hub_settings.txt),
 * one line: "immo=1" or "immo=0". Only the Immobilizer toggle is
 * persisted; beep is session-only. */
void hub_settings_serialize(char* dst, size_t size, const HubState* s);
/* Parse settings text; unknown keys are ignored. Returns true if
 * an immo= line was found. A missing/corrupt file leaves the
 * default (immo OFF). */
bool hub_settings_parse(const char* text, HubState* s);

/* Which resource a module needs while it runs. */
HubResource hub_module_resource(HubModule m);

/* Short label for a module, for the hub menu. */
const char* hub_module_label(HubModule m);

/* Enter a module: succeeds only when no module is active and the
 * module is a real runnable module (not None / Exit / Count).
 * Records the active module + its resource. */
bool hub_enter_module(HubState* s, HubModule m);

/* Leave the active module: releases the resource. Safe to call
 * when no module is active. */
void hub_exit_module(HubState* s);

#ifdef __cplusplus
}
#endif
