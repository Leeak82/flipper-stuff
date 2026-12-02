/*
 * can_logic.h — pure logic for CAN Switches (no Flipper includes).
 *
 * Kept separate from can_switches.c so it can be host-tested with
 * plain gcc (see tests/host_test.c). All safety gates live here and
 * are unit-tested: an unconfigured switch, a disabled TX, or Demo
 * mode can never produce a frame, no matter what the UI does.
 *
 * HONEST LIMITS, baked in:
 *  - The Flipper Zero has NO native CAN transceiver. This app talks
 *    to an external CAN adapter over the Flipper USART (GPIO pins
 *    13 TX / 14 RX, 3.3 V TTL) using the documented ELM327/STN
 *    AT-command set: ATSPn selects the CAN protocol, ATSH sets the
 *    transmit header (CAN ID), and the data bytes that follow are
 *    sent as one CAN frame. That is the standard, verifiable path.
 *  - The Rabbit-Labs CAN Commander has its own Flipper app and
 *    firmware, and no documented command protocol for a third-party
 *    .fap to send arbitrary CAN frames through it was found in the
 *    workspace (its docs list Flipper UART 921600 / USB CLI 115200 /
 *    WiFi TCP 7777, but no send-frame command set). This app does
 *    NOT claim CAN Commander integration.
 *  - ELM327 protocols top out at 500 kbit/s (SP6/SP7/SP8, SPA/SPB/
 *    SPC). 1 Mbit/s has no ELM327 protocol number, so selecting
 *    1M refuses every send — it needs a native CAN board.
 *  - Anthony's 2003 Dodge Ram 1500 has no CAN on its OBD2 port
 *    (Chrysler PCI / J1850 VPW, pin 2). CAN switches only work on
 *    2006+ CAN vehicles. The app shows NO DATA on that truck.
 *  - Comfort functions ONLY. No brakes, steering, throttle,
 *    airbags, transmission, or anything that moves the vehicle —
 *    those switches do not exist in this app, by design.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Comfort switches only — never safety-critical. */
#define CAN_SWITCH_COUNT 8

/* CAN frame limits. */
#define CAN_ID_11BIT_MAX 0x7FFu
#define CAN_ID_29BIT_MAX 0x1FFFFFFFu
#define CAN_DATA_MAX     8u

/* Bitrates the ELM327 transport supports. 1000 is listed so the
 * UI can show it and refuse it honestly (no ELM327 protocol). */
#define CAN_BITRATE_125     125
#define CAN_BITRATE_250     250
#define CAN_BITRATE_500     500
#define CAN_BITRATE_1000    1000
#define CAN_BITRATE_DEFAULT CAN_BITRATE_500

/* Comfort functions a switch can be. Custom is the free-form slot. */
typedef enum {
    CanFuncLock = 0,
    CanFuncUnlock,
    CanFuncWindows,
    CanFuncLights,
    CanFuncTrunk,
    CanFuncHorn,
    CanFuncCustom,
    CanFuncCount,
} CanFunction;

/* One switch: a comfort function + the CAN frame it sends.
 * configured == false means "NOT SET": the switch does nothing.
 * name is the live-edited label (empty = use the fixed name). */
typedef struct {
    uint32_t id;
    bool ext; /* true = 29-bit ID, false = 11-bit ID */
    uint8_t dlc;
    uint8_t data[CAN_DATA_MAX];
    bool configured;
    char name[16];
    CanFunction function;
} CanSwitchCfg;

/* Window Motor Test windows. */
typedef enum {
    CanWindowDriver = 0,
    CanWindowPassenger,
    CanWindowRearL,
    CanWindowRearR,
    CanWindowCount,
} CanWindow;

/* A window frame is a switch config (reused: id/ext/dlc/data). */
typedef CanSwitchCfg CanWindowFrame;

typedef struct {
    CanSwitchCfg sw[CAN_SWITCH_COUNT];
    CanSwitchCfg win_up[CanWindowCount]; /* window motor test frames */
    CanSwitchCfg win_down[CanWindowCount];
    bool tx_enabled; /* Allow Send — default OFF, LISTEN-ONLY */
    bool sound; /* beep on/off — default ON */
    bool demo; /* Demo mode — default OFF */
    int bitrate_kbps; /* 125 / 250 / 500 / 1000 */
} CanConfig;

/* --- Safety gates --- */

typedef enum {
    CanSendOk,
    CanSendNotConfigured, /* switch has no ID set */
    CanSendTxDisabled, /* Allow Send is OFF (LISTEN-ONLY) */
    CanSendDemo, /* Demo mode: nothing is ever sent */
    CanSendNotArmed, /* needs the confirm (second OK) press */
    CanSendBitrateUnsupported, /* 1M on the ELM327 transport */
} CanSendReason;

/* Display name for a switch index (0..CAN_SWITCH_COUNT-1). */
const char* can_switch_name(int idx);

/* Label for a function, for the edit screen. */
const char* can_function_label(CanFunction f);

/* Display name: the live-edited name when set, else the fixed name. */
void can_switch_display_name(const CanSwitchCfg* sw, int idx, char* dst, size_t size);

/* Label for a window, for the Window Motor Test screen. */
const char* can_window_label(CanWindow w);

/* True when id fits the address size (11-bit <= 0x7FF,
 * 29-bit <= 0x1FFFFFFF). */
bool can_id_valid(uint32_t id, bool ext);

/* ELM327 protocol-select command for (bitrate, ext):
 * 11-bit: 500->ATSP6, 250->ATSP7, 125->ATSP8.
 * 29-bit: 500->ATSPA, 250->ATSPB, 125->ATSPC.
 * Returns false (and writes nothing) for 1000 kbit/s or any
 * other bitrate — no ELM327 protocol exists for it. */
bool can_bitrate_sp_cmd(int bitrate_kbps, bool ext, char* out, size_t out_size);

/* Build the two ELM327 commands that send one frame:
 *   header_cmd: "ATSH<id>" (3 hex digits 11-bit, 8 hex digits 29-bit)
 *   data_cmd:   data bytes as hex, e.g. "0100" (no spaces)
 * Returns false when the switch is unconfigured, the ID is out
 * of range, or dlc is 0..8 outside range. */
bool can_frame_build(
    const CanSwitchCfg* sw,
    char* header_cmd,
    size_t header_size,
    char* data_cmd,
    size_t data_size);

/* The single gate the UI must call before any send. Returns true
 * only when every condition holds: configured, TX enabled, not
 * demo, armed (confirm press), bitrate supported. Fills reason
 * when it returns false (reason may be NULL). */
bool can_send_allowed(const CanConfig* cfg, int idx, bool armed, CanSendReason* reason);

/* The single gate for sending ANY frame (switch or window):
 * configured, TX enabled, not demo, armed, bitrate supported. */
bool can_frame_send_allowed(
    const CanConfig* cfg,
    const CanSwitchCfg* frame,
    bool armed,
    CanSendReason* reason);

/* Short label for a send refusal, for the status line. */
const char* can_send_reason_label(CanSendReason reason);

/* --- Live editing --- */

/* Live-edit validation errors. */
typedef enum {
    CanEditOk = 0,
    CanEditBadId, /* ID 0, or out of range for 11/29-bit */
    CanEditBadDlc, /* DLC outside 1..8 while configured */
    CanEditDupName, /* name already used by another switch */
    CanEditBadFunction, /* function outside 0..CanFuncCount-1 */
} CanEditError;

const char* can_edit_error_label(CanEditError e);

/* Validate one switch for saving. A switch with DLC 0 is saved as
 * NOT SET (no error). Returns CanEditOk or the first problem. */
CanEditError can_edit_validate(const CanConfig* cfg, int idx);

/* Reset one switch to its default (NOT SET, fixed name/function). */
void can_switch_reset(CanConfig* cfg, int idx);

/* Switch Test: find the configured switch whose frame matches a
 * seen bus frame (same ID + ext + same data bytes for the
 * configured DLC). Returns the switch index, or -1. */
int can_switch_match(const CanConfig* cfg, uint32_t id, bool ext, const uint8_t* data, uint8_t dlc);

/* --- Hex helpers --- */

/* Parse a hex string (optional "0x" prefix, upper/lower case,
 * spaces tolerated) into *out. Empty string fails. */
bool can_hex_parse(const char* s, uint32_t* out);

/* Format an ID as "0x123" (11-bit) or "0x18DB33F1" (29-bit). */
void can_fmt_id(char* dst, size_t size, uint32_t id, bool ext);

/* Format data bytes as "01 00" (space-separated, upper hex).
 * dlc 0 writes an empty string. */
void can_fmt_data(char* dst, size_t size, const uint8_t* data, uint8_t dlc);

/* Parse space-separated hex bytes ("01 00" or "0100") into out,
 * returns byte count, or -1 on bad input / overflow. */
int can_parse_data_bytes(const char* s, uint8_t* out, size_t max);

/* --- Config file (SD: /ext/apps_data/can_switches/config.txt) --- */

/* Defaults: everything NOT SET, TX OFF, sound ON, demo OFF, 500k. */
void can_config_defaults(CanConfig* cfg);

/* Serialize to the file format (see can_logic.c header comment).
 * Returns false when the buffer is too small. */
bool can_config_serialize(const CanConfig* cfg, char* out, size_t out_size);

/* Parse the file format back. Tolerant: unknown lines ignored,
 * missing lines keep defaults, bad values keep defaults.
 * Returns false only when text is NULL. */
bool can_config_parse(const char* text, CanConfig* cfg);

/* --- Listen / monitor line parsing (ELM327 ATMA output) --- */

/* Parse one ATMA monitor line, e.g. "7E8 03 41 0C 1A F8" or
 * "18DB33F1 02 01 00". Fills id/ext/data/dlc. Returns false on
 * a prompt, echo, error word, or malformed line. */
bool can_parse_monitor_line(const char* line, uint32_t* id, bool* ext, uint8_t* data, uint8_t* dlc);

/* True when a response line is an ELM327 failure word
 * ("NO DATA", "UNABLE TO CONNECT", "STOPPED", "?", "ERROR",
 * "BUFFER FULL"). */
bool can_resp_is_error(const char* line);

#ifdef __cplusplus
}
#endif
