/*
 * modules.h — entry points of the hub's modules.
 *
 * Vehicle-only hub: OBD Gauges, CAN Switches, Key Backup and
 * Immobilizer / Add Key. (GovScan and FreqID are NOT in this app —
 * they stay as their own separate .faps.)
 *
 * Each module runs its own ViewDispatcher until the user picks
 * "Back to Hub" (or Back on its menu), then returns. The module
 * allocates its own dispatcher/views, owns its radio or UART
 * while it runs, and releases everything in its free path before
 * returning — the hub never holds a resource, and no module runs
 * in the background. The shared HubState carries the global beep
 * setting and the Immobilizer ON/OFF toggle in and out.
 */
#pragma once

#include "hub_logic.h"

int32_t obd_gauges_run(HubState* hub);
int32_t can_switches_run(HubState* hub);
int32_t key_backup_run(HubState* hub);
int32_t immo_run(HubState* hub);
