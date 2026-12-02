/*
 * key_logic.h — pure logic for Key Backup (no Flipper includes).
 *
 * Host-testable with plain gcc (see tests/host_test.c).
 *
 * HONEST LIMITS, baked into the classification itself:
 *  - This backs up the REMOTE (lock/unlock/trunk/garage buttons).
 *    It does NOT back up a car immobilizer transponder — that chip
 *    is separate from the remote buttons and needs the dealer PIN /
 *    manufacturer tool to program. A saved remote alone will not
 *    start a car whose immobilizer does not already recognise a key.
 *  - Rolling-code remotes (most modern cars, most garage openers):
 *    a single captured code will NOT work twice. The stock decoder
 *    names the protocol and its type (Static = fixed code,
 *    Dynamic = rolling code); only Fixed replays reliably.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KEY_NAME_MAX     20
#define KEY_FILENAME_MAX 32
#define KEY_PROTO_MAX    32

typedef enum {
    KeyKindCar,
    KeyKindGarage,
    KeyKindOther,
    KeyKindCount,
} KeyKind;

typedef enum {
    KeyClassFixed, /* static code: replays reliably */
    KeyClassRolling, /* dynamic / rolling code: one capture will not work twice */
    KeyClassUnknown,
    KeyClassCount,
} KeyClass;

typedef struct {
    KeyClass cls;
    bool replay_reliable; /* true only for Fixed */
    const char* label; /* "FIXED" / "ROLLING" / "UNKNOWN" */
    const char* warning; /* one-line warning for the screen */
} KeyClassification;

/* Frequency presets for the read screen. */
#define KEY_FREQ_COUNT 4
uint32_t key_preset_freq(size_t idx); /* 0=315, 1=390 garage, 2=433.92, 3=868.35 */
const char* key_preset_label(size_t idx); /* "315.00" etc. */
size_t key_preset_next(size_t idx, int direction);

/* Classify a decoded signal. is_dynamic is the stock decoder's
 * protocol type (SubGhzProtocolTypeDynamic). protocol_name is the
 * stock decoder name (may be NULL/empty). */
KeyClassification key_classify(const char* protocol_name, bool is_dynamic);

/* Short label for a kind, for the list + sidecar. */
const char* key_kind_label(KeyKind kind);
const char* key_kind_short(KeyKind kind); /* "CAR" / "GARAGE" / "OTHER" */

/* Sanitize a user-entered name into a display name: keep letters,
 * digits, space, '-' and '_', collapse runs of spaces, trim ends.
 * Returns false when nothing usable is left. */
bool key_sanitize_name(const char* in, char* out, size_t out_size);

/* "<sanitized name with spaces -> _>.sub", max KEY_FILENAME_MAX.
 * Returns false when the name sanitizes to nothing. */
bool key_build_filename(const char* name, char* out, size_t out_size);

/* Sidecar filename for a .sub filename: same stem + ".txt". */
bool key_sidecar_filename(const char* sub_filename, char* out, size_t out_size);

/* Rename filename: the ".sub" filename a new display name maps to
 * (same rule as key_build_filename). Returns false when the name
 * sanitizes to nothing. The caller must check the result against
 * the old filename (same name = no change) and against other
 * saved backups (duplicate = reject). */
bool key_rename_filename(const char* new_name, char* out, size_t out_size);

/* "433.920 MHz" — integer math only. */
void key_fmt_freq(char* dst, size_t size, uint32_t freq_hz);

/* "-72 dBm" — integer math only. */
void key_fmt_rssi(char* dst, size_t size, float rssi_dbm);

/* One saved backup, as read back from its .txt sidecar. */
typedef struct {
    char name[KEY_NAME_MAX + 1];
    char filename[KEY_FILENAME_MAX + 1];
    KeyKind kind;
    char protocol[KEY_PROTO_MAX + 1];
    uint32_t freq_hz;
    KeyClass cls;
    char date[12]; /* "12-02" — month-day, may be empty */
} KeyMeta;

/* Parse a sidecar text block ("Name=...\nKind=CAR\nProtocol=...\n"
 * "Freq=433920000\nClass=FIXED\nDate=12-02\n"). Unknown/missing
 * fields get safe defaults (kind Other, class Unknown, freq 0).
 * Returns false only when no Name= line was found. */
bool key_parse_meta(const char* text, KeyMeta* out);

/* Render a sidecar text block for a backup. */
void key_render_meta(
    char* dst,
    size_t size,
    const char* name,
    KeyKind kind,
    const char* protocol,
    uint32_t freq_hz,
    KeyClass cls,
    const char* date);

#ifdef __cplusplus
}
#endif
