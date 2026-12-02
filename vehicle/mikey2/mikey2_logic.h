/*
 * mikey2_logic.h — pure logic for the Mikey2 / Add-Key module
 * (no Flipper includes). Host-tested in tests/test_mikey2.c.
 *
 * HONESTY, baked into the support table itself — this module is NOT
 * a universal programmer, and it never pretends to be one:
 *
 *  - Chrysler/Dodge/Ram SKIM (PCI bus, ~1998-2004, incl. the 2003
 *    Ram): the DRB-III procedure is documented (Theft Alarm -> SKIM
 *    -> Miscellaneous -> Program New Key, 4-digit PIN, Secured
 *    Access lasts 60 s, 3 wrong PINs = 1-hour lockout), but the raw
 *    PCI-bus command bytes the DRB-III sends are NOT public. There
 *    is no verifiable raw sequence to send from the Flipper, so
 *    LIVE programming is NOT SUPPORTED. What IS fully documented
 *    (owner's manual / service manual) is Customer Learn: with TWO
 *    valid Sentry Keys, a blank key can be added with no tool at
 *    all. The app guides that procedure, step by step.
 *  - Chrysler/Dodge/Ram WIN / RFH FOBIK (CAN, ~2005-2017): AlfaOBD
 *    / wiTECH do "Program Ignition FOBIKs" with the 4-digit PIN,
 *    but the routine IDs and the seed/key algorithm are NOT public,
 *    so LIVE programming is NOT SUPPORTED here either. Customer
 *    Learn (two valid FOBIKs) is documented and guided. 2018+
 *    vehicles have a Secure Gateway (SGW) that blocks diagnostics
 *    without a bypass — not supported at all.
 *  - GM Passkey III / Passlock (keyed ignition): the 30-minute
 *    relearn (3 x 10-min cycles) is fully documented in GM service
 *    manuals, needs NO tool and NO PIN. The app guides it.
 *    It erases all previously learned keys. Not available on
 *    Z49 / BAE option vehicles.
 *  - Generic UDS (any make, CAN): the TRANSPORT is standard
 *    ISO 14229 (0x10 session, 0x27 seed/key, 0x31 routine) and is
 *    implemented — the app can run the diagnostic conversation,
 *    show the exact seed and every exact response. But the
 *    seed->key algorithm is OEM-proprietary for every make, so the
 *    app CANNOT compute a key. It sends a key only if the user
 *    types one in (computed with their own licensed tool), after a
 *    double-confirm, once per session. No brute force, no retry
 *    loop, no cracking.
 *
 * PIN rules, enforced here and in the UI:
 *  - 4-6 digits, dealer-issued, for a vehicle the user owns.
 *  - NEVER hardcoded, NEVER a default PIN. There is no default.
 *  - Stored only in the vehicle profile file on SD, never in the
 *    result log, never in any on-screen log line. The result
 *    record builder takes no PIN and its output is tested to not
 *    contain the PIN.
 *  - Shown as **** after entry. One key-send attempt per session.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIKEY2_PIN_MIN_LEN 4
#define MIKEY2_PIN_MAX_LEN 6
#define MIKEY2_MODEL_MAX   24
#define MIKEY2_NAME_MAX    24

/* Vehicle families the module knows about. */
typedef enum {
    Mikey2MakeChryslerSkim, /* Chrysler/Dodge/Ram SKIM, PCI bus, ~1998-2004 */
    Mikey2MakeChryslerWin, /* Chrysler/Dodge/Ram WIN/RFH FOBIK, CAN, ~2005-2017 */
    Mikey2MakeGmPasskey, /* GM Passkey III / Passlock, keyed ignition */
    Mikey2MakeGenericUds, /* Generic UDS over CAN (any make) */
    Mikey2MakeCount,
} Mikey2Make;

/* What the app can actually do for a make. */
typedef enum {
    Mikey2LiveNo, /* live programming NOT supported (see note) */
    Mikey2LiveDiag, /* diagnostic conversation only (Generic UDS) */
} Mikey2LiveSupport;

typedef enum {
    Mikey2GuideNone,
    Mikey2GuideCustomerLearn, /* Chrysler: 2 valid keys, no tool */
    Mikey2GuideGmRelearn30, /* GM: 30-min relearn, no tool, no PIN */
} Mikey2Guide;

/* How the PIN can be obtained for a make WITHOUT the dealer
 * counter. None of these is a live function of THIS app:
 *  - ObdTool: a commercial OBD tool reads it (Chrysler PIN
 *    Puller app, Autel, AlfaOBD, ...). Their read command is
 *    proprietary — no public sequence exists — so this app
 *    cannot do it. It is listed so the user knows it exists.
 *  - Bench: bench EEPROM dump read — module out of the car,
 *    programmer reads the chip, the tool shows the PIN. Not an
 *    OBD function and not something a Flipper does.
 * "Entry only" means: the only way this app gets a PIN is the
 * user typing in a dealer-issued one. If there is no PIN and no
 * read for a make, the app says "Need dealer PIN" and stops. */
typedef enum {
    Mikey2PinReadNone, /* no PIN-read method exists for this make */
    Mikey2PinReadObdTool, /* commercial OBD tool reads it (proprietary) */
    Mikey2PinReadBench, /* bench EEPROM dump read (module out + programmer) */
} Mikey2PinRead;

typedef struct {
    Mikey2Make make;
    Mikey2LiveSupport live;
    Mikey2Guide guide;
    Mikey2PinRead pin_read;
    const char* label; /* short, for menus */
    const char* note; /* why live is / is not possible */
    const char* pin_note; /* how the PIN can be obtained */
} Mikey2Support;

const Mikey2Support* mikey2_support(Mikey2Make make);
const char* mikey2_make_label(Mikey2Make make);

/* --- PIN handling --- */

/* True only for 4-6 ASCII digits. Empty, short, long, or
 * non-digit input is rejected. There is no default PIN. */
bool mikey2_pin_valid(const char* pin);

/* Masked display: "****" for a 4-digit PIN, "******" for 6. The
 * output never contains a PIN digit. */
void mikey2_pin_mask(char* dst, size_t size, size_t pin_len);

/* --- Vehicle profile (SD file, PIN included by design) --- */

typedef struct {
    Mikey2Make make;
    char model[MIKEY2_MODEL_MAX]; /* e.g. "Ram 1500" */
    uint16_t year; /* e.g. 2012 */
    char pin[MIKEY2_PIN_MAX_LEN + 1]; /* dealer-issued, 4-6 digits */
    char name[MIKEY2_NAME_MAX]; /* profile name, also the file name */
    bool has_pin;
} Mikey2Profile;

void mikey2_profile_init(Mikey2Profile* p);
bool mikey2_profile_complete(const Mikey2Profile* p);
/* "Ram 1500 2012" — for screens and the result log. No PIN. */
void mikey2_profile_title(char* dst, size_t size, const Mikey2Profile* p);
/* File-safe name: alphanumerics, '-', '_'; anything else becomes
 * '_'. Empty input becomes "vehicle". */
void mikey2_build_filename(const char* name, char* out, size_t out_size);
/* Serialize a profile to key=value text (PIN included — this is
 * the profile file, not the log). Parse reads it back. */
bool mikey2_profile_serialize(const Mikey2Profile* p, char* out, size_t out_size);
bool mikey2_profile_parse(const char* text, Mikey2Profile* out);

/* --- Result record (SD log, NEVER contains the PIN) --- */

typedef enum {
    Mikey2ResultSuccess,
    Mikey2ResultFailed,
    Mikey2ResultNotSupported,
    Mikey2ResultAborted,
    Mikey2ResultDemoSuccess,
    Mikey2ResultDemoFail,
} Mikey2Result;

const char* mikey2_result_label(Mikey2Result r);
/* One log line: "MM-DD HH:MM | <title> | <flow> | <result> | <detail>".
 * Takes no PIN. `detail` must already be PIN-free (the UI only
 * ever passes response hex / NRC labels here). */
void mikey2_result_record(
    char* dst,
    size_t size,
    const char* date_str,
    const Mikey2Profile* p,
    const char* flow,
    Mikey2Result result,
    const char* detail);

/* Short label for a make's PIN-read method, for the support table. */
const char* mikey2_pin_read_label(Mikey2PinRead r);

/* --- Why guessing the PIN does not work (shown in the app) --- */

/* Wrong PINs before the SKIM locks out (service manual: 3). */
#define MIKEY2_PIN_LOCKOUT_ATTEMPTS 3
/* Lockout length in minutes (ignition on RUN to clear). */
#define MIKEY2_PIN_LOCKOUT_MIN      60

/* Number of possible PINs of a length: 10^len (10,000 for 4). */
uint32_t mikey2_pin_combos(size_t pin_len);

/* The exact "why guessing does not work" text shown in the app:
 * 10,000 combos, 3-strike lockout, seconds per OBD attempt, no
 * public VIN->PIN formula, and the cheaper legitimate routes
 * (commercial PIN read, bench EEPROM read, locksmith / VIN PIN
 * service — information only, no endorsement). */
void mikey2_no_guess_text(char* dst, size_t size);

/* --- UDS (ISO 14229) frame builders: standard transport, no OEM --- */

/* 10 03 — extended diagnostic session. */
size_t mikey2_uds_session_ext(uint8_t* out, size_t out_size);
/* 3E 00 — tester present. */
size_t mikey2_uds_tester_present(uint8_t* out, size_t out_size);
/* 27 01 — request seed, security level 1. */
size_t mikey2_uds_request_seed(uint8_t* out, size_t out_size);
/* 27 02 <key...> — send key. key_len 1..8. */
size_t mikey2_uds_send_key(uint8_t* out, size_t out_size, const uint8_t* key, size_t key_len);
/* 31 01 <routine 2 bytes> <params...> — start routine. */
size_t mikey2_uds_routine_start(
    uint8_t* out,
    size_t out_size,
    uint16_t routine_id,
    const uint8_t* params,
    size_t params_len);

/* Response parsing. Positive = SID+0x40; negative = 7F SID NRC. */
typedef enum {
    Mikey2RespPositive,
    Mikey2RespNegative,
    Mikey2RespPending, /* 7F xx 78: response pending, keep waiting */
    Mikey2RespGarbage, /* not a UDS response at all */
} Mikey2RespKind;

typedef struct {
    Mikey2RespKind kind;
    uint8_t sid; /* request SID the response answers */
    uint8_t nrc; /* valid when kind == Negative or Pending */
    uint8_t seed[8]; /* valid for 67 01 positive */
    size_t seed_len;
} Mikey2Resp;

Mikey2Resp mikey2_uds_parse(const uint8_t* resp, size_t len);

/* Negative Response Code label, e.g. 0x35 -> "invalidKey". */
const char* mikey2_nrc_label(uint8_t nrc);

/* ISO 15765-4 convention: physical response ID = request ID + 8
 * (e.g. 0x7E0 -> 0x7E8). The user can override the RX filter. */
uint32_t mikey2_uds_resp_id(uint32_t req_id);

/* --- ELM327 init (shared with the OBD/CAN modules' transport) --- */

/* AT command strings for the UDS link, in order. */
const char* mikey2_elm_init_cmd(size_t step, size_t* count);
/* "ATSH 7E0" / "ATCRA 7E8" — header + RX filter for a target ID. */
void mikey2_elm_set_header(char* dst, size_t size, uint32_t can_id);
void mikey2_elm_set_rx_filter(char* dst, size_t size, uint32_t can_id);

/* Parse an ELM327 reply with headers on ("7E8 06 67 01 AA BB ..")
 * into raw UDS payload bytes: drops the leading CAN-ID token and
 * the single-frame PCI length byte, returns the payload length
 * (0 for "NO DATA", "?", empty, or a multi-frame first frame
 * starting 0x10 — this app does not reassemble multi-frame).
 * Bytes after the PCI byte are the UDS response as mikey2_uds_parse
 * expects it. */
size_t mikey2_elm_parse_hex(const char* text, uint8_t* out, size_t out_size);

/* Hex helpers for user-entered CAN IDs / keys / routine IDs. */
bool mikey2_hex_parse(const char* s, uint32_t* out);
void mikey2_hex_format(char* dst, size_t size, const uint8_t* data, size_t len);

/* Parse space-separated hex bytes ("DE AD BE EF" or "DEADBEEF")
 * into out. Returns the byte count, or -1 on bad input, odd
 * digits, or overflow (max caps the count). */
int mikey2_parse_hex_bytes(const char* s, uint8_t* out, size_t max);

/* --- Guided procedures (timers + steps, no car needed to test) --- */

/* Chrysler Customer Learn (owner's manual): needs 2 valid keys.
 * KEY1_ON 3-15 s -> KEY2_ON within 15 s, learn mode after 10 s
 * (chime + light flashes) -> BLANK_ON within 60 s, programmed
 * after 10 s (chime, light solid 3 s, off). Up to 8 keys. */
#define MIKEY2_LEARN_KEY1_MIN_S     3
#define MIKEY2_LEARN_KEY1_MAX_S     15
#define MIKEY2_LEARN_KEY2_WITHIN_S  15
#define MIKEY2_LEARN_WAIT_S         10
#define MIKEY2_LEARN_BLANK_WITHIN_S 60
#define MIKEY2_LEARN_LIGHT_SOLID_S  3

typedef enum {
    Mikey2LearnKey1On,
    Mikey2LearnKey2On,
    Mikey2LearnBlankOn,
    Mikey2LearnDone,
    Mikey2LearnCount,
} Mikey2LearnStep;

Mikey2LearnStep mikey2_learn_next(Mikey2LearnStep step);
const char* mikey2_learn_step_text(Mikey2LearnStep step);
/* Seconds the user may spend on this step before it times out
 * (0 = wait for the user to press OK, no timeout). */
uint32_t mikey2_learn_step_timeout_s(Mikey2LearnStep step);

/* GM 30-minute relearn (service manual): 3 cycles of key ON
 * ~10 min until the SECURITY telltale goes off, then OFF 5 s,
 * then start. Erases all previously learned keys. */
#define MIKEY2_GM_CYCLES     3
#define MIKEY2_GM_CYCLE_ON_S 600 /* ~10 minutes per cycle */
#define MIKEY2_GM_OFF_S      5

typedef enum {
    Mikey2GmCycleOn, /* one 10-min ON cycle (cycles 1..3) */
    Mikey2GmCycleOff, /* 5 s OFF between cycles */
    Mikey2GmStart, /* turn OFF, then start the vehicle */
    Mikey2GmDone,
    Mikey2GmCount,
} Mikey2GmStep;

Mikey2GmStep mikey2_gm_next(Mikey2GmStep step, int cycle);
const char* mikey2_gm_step_text(Mikey2GmStep step, int cycle);

/* --- Live-session safety: one key send per session, no retry --- */

typedef struct {
    bool key_sent; /* a key has been sent this session */
    bool session_open; /* UDS session + seed received */
} Mikey2Session;

void mikey2_session_init(Mikey2Session* s);
bool mikey2_key_send_allowed(const Mikey2Session* s);

#ifdef __cplusplus
}
#endif
