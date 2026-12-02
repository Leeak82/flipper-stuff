/*
 * blue_scan_logic.h — pure logic for BlueScan (no Flipper includes).
 *
 * Kept separate from blue_scan.c so it can be host-tested with plain
 * gcc (see tests/host_test.c). Frequencies are in Hz, RSSI in dBm.
 *
 * HONEST LIMITS, baked into the band table itself:
 *  - The stock CC1101 in the Flipper Zero only covers ~300-928 MHz.
 *    The VHF government band (138-174 MHz) is OUT OF RANGE for this
 *    radio and is NOT in the table — this app cannot see it, and it
 *    does not pretend to.
 *  - 2.4 GHz is also out of range for the CC1101 (needs the WiFi
 *    devboard, which this app does not use).
 *  - RSSI measures received energy at one frequency. It says
 *    "something is transmitting here, roughly this strong". It does
 *    NOT identify who is transmitting, what they are saying, or
 *    which direction they are in. Walls, terrain, antennas and
 *    transmit power all move the numbers.
 *  - 470-520 MHz (UHF T-band) IS in the band table, but stock
 *    firmware's HAL only accepts 300-348 / 387-464 / 779-928 MHz,
 *    so on stock firmware those steps are refused by
 *    is_frequency_valid and counted as skipped — the scan screen
 *    shows SKIP n. On Unleashed / wider HAL they scan. The app
 *    never pretends stock scans them.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Coarse sweep step. 200 kHz keeps a full sweep of all bands fast
 * enough to be useful (~15 s) while still catching any signal wider
 * than a couple hundred kHz. Narrowband signals between steps can
 * be missed — that is the speed/coverage trade-off, stated here. */
#define BLUE_SCAN_STEP_HZ 200000u

/* Manual tune (v1.3): any frequency in the CC1101's range, not
 * just the predefined band steps. Clamped at both ends — no
 * wrap-around. Default start is 433.92 MHz (or the last
 * swept/held frequency, if there is one). */
#define BLUE_TUNE_MIN_HZ     300000000u
#define BLUE_TUNE_MAX_HZ     928000000u
#define BLUE_TUNE_DEFAULT_HZ 433920000u

/* Tune step sizes, cycled with Left/Right in Tune mode:
 * 10 kHz (fine) / 100 kHz / 1 MHz / 10 MHz (coarse). */
#define BLUE_TUNE_STEP_COUNT 4

/* Hit threshold: RSSI at/above this counts as a signal worth
 * showing and logging. Default -85 dBm; adjustable on the Flipper
 * with Up/Down in 5 dB steps. */
#define BLUE_THRESHOLD_DEFAULT_DBM (-85)
#define BLUE_THRESHOLD_MIN_DBM     (-95)
#define BLUE_THRESHOLD_MAX_DBM     (-55)

/* RSSI at/above this auto-holds the sweep (Hot and above). */
#define BLUE_HOLD_RSSI_DBM (-60.0f)

/* Bar mapping: -100 dBm = empty, -30 dBm = full. */
#define BLUE_RSSI_FLOOR_DBM (-100.0f)
#define BLUE_RSSI_CEIL_DBM  (-30.0f)

#define BLUE_MAX_STEPS 900 /* 868 steps with UHF 450-520 on, 517 with it off */
#define BLUE_MAX_HITS  10

typedef enum {
    GovGroupAll, /* sweep every band */
    GovGroupFed, /* 380-420 MHz federal */
    GovGroupPubSafe, /* 450-520 UHF + 700/800 MHz public safety */
    GovGroupIsm, /* 315 / 433 / 902-928 MHz */
    GovGroupCount,
} GovGroup;

/* Visit order for a pass. Sweep walks the steps in ascending
 * frequency; Hop visits the same steps in a shuffled order. */
typedef enum {
    BlueScanModeSweep,
    BlueScanModeHop,
    BlueScanModeCount,
} BlueScanMode;

typedef enum {
    GovLevelCold, /* < -90 dBm: nothing / far */
    GovLevelSignal, /* -90..-75 dBm */
    GovLevelWarm, /* -75..-60 dBm */
    GovLevelHot, /* -60..-45 dBm */
    GovLevelVeryClose, /* > -45 dBm */
    GovLevelCount,
} GovLevel;

/* One scannable band. step_hz == 0 means a single spot frequency
 * (start_hz == stop_hz). */
typedef struct {
    uint32_t start_hz;
    uint32_t stop_hz;
    uint32_t step_hz;
    const char* name; /* full name, for the log + Hits screen */
    const char* short_name; /* short name, fits the scan screen */
    GovGroup group;
    bool uhf_band; /* true only for the 450-520 MHz bands: they can be
                     * toggled off from the menu without rebuilding */
} GovBand;

/* The full band table. */
const GovBand* blue_bands(size_t* count);

/* Band containing freq_hz, or NULL if none (e.g. a gap between
 * bands, or a frequency the radio cannot reach). */
const GovBand* blue_band_for_freq(uint32_t freq_hz);

/* Short label for a band group, for the status line. */
const char* blue_group_label(GovGroup group);

/* "SWEEP" / "HOP" — label for a scan mode, for the menu + scan screen. */
const char* blue_mode_label(BlueScanMode mode);

/* Beep menu label (v1.4): "ON" when beeps are enabled, "OFF" when
 * muted. The menu item reads "Beep: ON" / "Beep: OFF". The same
 * muted flag is toggled by Long OK in Scan/Tune, so the menu and
 * the Long OK shortcut can never disagree. */
const char* blue_beep_label(bool muted);

/* Radar-detector proximity level for an RSSI reading. */
GovLevel blue_proximity_level(float rssi_dbm);

/* Big display label for a level. */
const char* blue_level_label(GovLevel level);

/* Beep interval for a level in ms. 0 = silent (Cold). Faster beep
 * = stronger signal, like a radar detector. */
uint32_t blue_beep_interval_ms(GovLevel level);

/* Bar fill, 0..width, for an RSSI reading. */
uint8_t blue_rssi_to_bar(float rssi_dbm, uint8_t width);

/* Estimated range, as a SHORT on-screen string — feet for close
 * ranges, miles for far ones, never meters/kilometres on screen:
 *   INT: "<100ft", "100-500ft", "500ft-0.6mi", "0.6-3mi", "3+mi"
 *   EXT: "<300ft", "300ft-0.3mi", "0.3-2mi", "2-6mi", "6+mi"
 * Reference transmitter: a strong 5 W handheld on the gov bands
 * (the use case this app is for). EXT is ~3x INT (~+10 dB from
 * an external CC1101 + real antenna). These are ROUGH BRACKETS,
 * not distance: the transmitter's power is unknown, so the same
 * RSSI could be a weak transmitter close by or a strong one far
 * away; walls, terrain and antennas move the numbers too. The
 * brackets line up with blue_proximity_level() (> -45 / -60 /
 * -75 / -90 dBm). Longest string is 11 chars, so the status
 * line stays at 25 chars — the same width as v1.1's line that
 * fit on the live photo. */
void blue_range_estimate(char* dst, size_t size, float rssi_dbm, bool antenna_ext);

/* "385.125 MHz" — integer math only, no %f (the firmware build
 * rejects float in variadic calls). */
void blue_fmt_freq(char* dst, size_t size, uint32_t freq_hz);

/* "-72 dBm" — integer math only. */
void blue_fmt_rssi(char* dst, size_t size, float rssi_dbm);

/* Build the flat sweep list for a group, in ascending frequency
 * order. `valid` is a predicate for frequencies the radio/region
 * actually allows (pass NULL to accept everything — the host test
 * does this; the app passes subghz_devices_is_frequency_valid).
 * When `uhf_enabled` is false the 450-520 MHz bands are left out.
 * Returns the step count; *skipped counts frequencies rejected by
 * `valid` (e.g. stock-HAL path ranges: only 450-464 of the UHF
 * band, and no 764-776, pass is_frequency_valid on stock).
 * Never writes more than max entries. */
size_t blue_build_steps(
    GovGroup group,
    bool uhf_enabled,
    uint32_t* out,
    size_t max,
    bool (*valid)(uint32_t freq_hz, void* ctx),
    void* ctx,
    size_t* skipped);

/* Fisher-Yates shuffle of a step list, in place, driven by a
 * xorshift32 PRNG seeded with `seed` (seed 0 is replaced with a
 * fixed non-zero value, so the shuffle is still defined). Same
 * seed + same input = same output, so Hop mode is host-testable.
 * Every step appears exactly once — only the order changes. */
void blue_shuffle_steps(uint32_t* steps, size_t count, uint32_t seed);

/* --- Manual tune helpers (v1.3, pure logic, host-testable) --- */

/* Step size in Hz for a tune-step index (0..BLUE_TUNE_STEP_COUNT-1):
 * 0 = 10 kHz, 1 = 100 kHz, 2 = 1 MHz, 3 = 10 MHz. Out-of-range
 * index returns the 100 kHz default. */
uint32_t blue_tune_step_hz(size_t step_idx);

/* Display label for a tune-step index: "10 kHz" / "100 kHz" /
 * "1 MHz" / "10 MHz". Out-of-range index returns "100 kHz". */
const char* blue_tune_step_label(size_t step_idx);

/* Cycle a tune-step index by direction (+1 = next, -1 = previous),
 * wrapping around the 4 sizes (10 kHz -> 100 kHz -> 1 MHz ->
 * 10 MHz -> 10 kHz). */
size_t blue_tune_step_cycle(size_t step_idx, int direction);

/* Step a frequency by one tune step in a direction (+1 = up,
 * -1 = down, anything else = no change). Clamped to
 * BLUE_TUNE_MIN_HZ..BLUE_TUNE_MAX_HZ — at the top edge stepping
 * up stays at 928 MHz, at the bottom edge stepping down stays
 * at 300 MHz. Never wraps around. */
uint32_t blue_tune_step_freq(uint32_t freq_hz, uint32_t step_hz, int direction);

#ifdef __cplusplus
}
#endif
