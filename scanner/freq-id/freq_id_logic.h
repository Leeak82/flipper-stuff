/*
 * freq_id_logic.h — pure logic for FreqID (no Flipper includes).
 *
 * Kept separate from freq_id.c so it can be host-tested with plain
 * gcc (see tests/host_test.c). Frequencies in Hz, RSSI in dBm,
 * times in ms, bandwidth in kHz.
 *
 * HONEST LIMITS, baked into the classifier itself:
 *  - The stock CC1101 only covers ~300-928 MHz. VHF (138-174 MHz)
 *    and 2.4 GHz are OUT OF RANGE and are not in the table.
 *  - RSSI + frequency + burst pattern CANNOT definitively identify
 *    a device. The same frequency is shared by many device types
 *    (315 MHz alone is key fobs, garage remotes, TPMS, alarms...).
 *  - 470-520 MHz (UHF T-band) IS in the band table, but stock
 *    firmware's HAL only accepts 300-348 / 387-464 / 779-928 MHz,
 *    so on stock firmware those steps are refused by
 *    is_frequency_valid and counted as skipped — the app shows
 *    SKIP n on the scan screen. On Unleashed / wider HAL they
 *    scan. The app never pretends stock scans them.
 *    Every result is a BEST GUESS with a confidence, never a fact.
 *    The UI says LIKELY / GUESS and shows the confidence.
 *  - No demodulation, no decoding, no content is read. The app
 *    only measures received energy over time: how strong, how
 *    long, how often, how wide. That is all the classifier sees.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FREQ_SCAN_STEP_HZ 200000u

#define FREQ_TUNE_MIN_HZ     300000000u
#define FREQ_TUNE_MAX_HZ     928000000u
#define FREQ_TUNE_DEFAULT_HZ 433920000u
#define FREQ_TUNE_STEP_COUNT 4

#define FREQ_THRESHOLD_DEFAULT_DBM (-85)
#define FREQ_THRESHOLD_MIN_DBM     (-95)
#define FREQ_THRESHOLD_MAX_DBM     (-55)

#define FREQ_HOLD_RSSI_DBM (-60.0f)

#define FREQ_RSSI_FLOOR_DBM (-100.0f)
#define FREQ_RSSI_CEIL_DBM  (-30.0f)

#define FREQ_MAX_STEPS 3200 /* 868 band steps; a full 300-928 MHz custom range needs 3141 */
#define FREQ_MAX_IDS   10

/* Analyse window: a sample is one 30 ms timer tick. */
#define FREQ_SAMPLE_MS     30u
/* Continuous = present (above threshold) for at least this long. */
#define FREQ_CONTINUOUS_MS 2000u
/* Burst = a single short presence, under this long, then gone. */
#define FREQ_BURST_MAX_MS  500u

typedef enum {
    FreqGroupAll,
    FreqGroupFed,
    FreqGroupPubSafe,
    FreqGroupIsm,
    FreqGroupCount,
} FreqGroup;

typedef enum {
    FreqScanModeSweep,
    FreqScanModeHop,
    FreqScanModeCount,
} FreqScanMode;

typedef enum {
    FreqLevelCold,
    FreqLevelSignal,
    FreqLevelWarm,
    FreqLevelHot,
    FreqLevelVeryClose,
    FreqLevelCount,
} FreqLevel;

/* Signal pattern over the analyse window. */
typedef enum {
    FreqPatternNone, /* nothing seen above threshold yet */
    FreqPatternBurst, /* one short burst (<500 ms) then gone */
    FreqPatternIntermittent, /* repeating short bursts */
    FreqPatternContinuous, /* steady, present >= 2 s */
    FreqPatternCount,
} FreqPattern;

typedef enum {
    FreqConfLow,
    FreqConfMed,
    FreqConfHigh,
    FreqConfCount,
} FreqConfidence;

typedef struct {
    uint32_t start_hz;
    uint32_t stop_hz;
    uint32_t step_hz;
    const char* name;
    const char* short_name;
    FreqGroup group;
    bool uhf_band;
} FreqBand;

const FreqBand* freq_bands(size_t* count);
const FreqBand* freq_band_for_freq(uint32_t freq_hz);
const char* freq_group_label(FreqGroup group);
const char* freq_mode_label(FreqScanMode mode);

/* Beep menu label (v1.1): "ON" when beeps are enabled, "OFF" when
 * muted. The menu item reads "Beep: ON" / "Beep: OFF". The same
 * muted flag is toggled by Long OK in Scan/Analyze, so the menu
 * and the Long OK shortcut can never disagree. */
const char* freq_beep_label(bool muted);
FreqLevel freq_proximity_level(float rssi_dbm);
const char* freq_level_label(FreqLevel level);
uint32_t freq_beep_interval_ms(FreqLevel level);
uint8_t freq_rssi_to_bar(float rssi_dbm, uint8_t width);
void freq_fmt_freq(char* dst, size_t size, uint32_t freq_hz);
void freq_fmt_rssi(char* dst, size_t size, float rssi_dbm);
size_t freq_build_steps(
    FreqGroup group,
    bool uhf_enabled,
    uint32_t* out,
    size_t max,
    bool (*valid)(uint32_t freq_hz, void* ctx),
    void* ctx,
    size_t* skipped);
void freq_shuffle_steps(uint32_t* steps, size_t count, uint32_t seed);

uint32_t freq_tune_step_hz(size_t step_idx);
const char* freq_tune_step_label(size_t step_idx);
size_t freq_tune_step_cycle(size_t step_idx, int direction);
uint32_t freq_tune_step_freq(uint32_t freq_hz, uint32_t step_hz, int direction);

/* --- Scan range selection (user-pickable) --- */

/* One toggle per band group in the UI. The two 700 MHz bands
 * (764-776 and 794-806) share one toggle, so there are 9 toggles
 * for the 10 table bands. Bit n = toggle n. The old 450-512 band
 * is split at 470 MHz: toggle 4 = 450-470, toggle 5 = 470-520
 * (UHF T-band), so 513-520 — missing before v1.2 — is covered. */
#define FREQ_RANGE_TOGGLE_COUNT 9
#define FREQ_RANGE_ALL_MASK     0x1FFu
#define FREQ_RANGE_FED_MASK     0x06u /* 380-400 + 406-420 */
#define FREQ_RANGE_PUBSAFE_MASK 0xF0u /* 450-470 + 470-520 + 700 + 800 */
#define FREQ_RANGE_ISM_MASK     0x109u /* 315 + 433.92 + 902-928 */

typedef struct {
    uint16_t band_mask; /* bit per toggle, see FREQ_RANGE_*_MASK */
    bool custom_enabled; /* true: sweep the custom range only */
    uint32_t custom_start_hz;
    uint32_t custom_end_hz;
} FreqRangeSel;

void freq_range_sel_init(FreqRangeSel* sel);
uint16_t freq_preset_mask(FreqGroup group);
const char* freq_range_toggle_label(size_t toggle_idx);
uint8_t freq_range_enabled_count(const FreqRangeSel* sel);
/* Short on-screen summary: "ALL", "FED", "PUBSAFE", "ISM",
 * "3 bands", or "CUSTOM 400-420". */
void freq_range_summary(char* dst, size_t size, const FreqRangeSel* sel);
/* Build the sweep list from the selection: custom range only
 * when custom_enabled, otherwise only the toggled-on bands.
 * Same valid-predicate / skipped counting as freq_build_steps. */
size_t freq_build_steps_sel(
    const FreqRangeSel* sel,
    uint32_t* out,
    size_t max,
    bool (*valid)(uint32_t freq_hz, void* ctx),
    void* ctx,
    size_t* skipped);

/* --- Frequency analysis (live, per frequency) --- */

/* Duty cycle: share of the window the signal was present, 0-100%. */
uint8_t freq_duty_cycle(uint32_t present_ms, uint32_t window_ms);

/* Pattern from the window totals. burst_count counts distinct
 * present-episodes (absent -> present transitions). */
FreqPattern freq_classify_pattern(uint32_t present_ms, uint32_t window_ms, uint32_t burst_count);
const char* freq_pattern_label(FreqPattern pattern);

/* Bandwidth estimate from neighbour RSSI probes. Each neighbour
 * RSSI is the reading 100 / 200 kHz off centre (or -120 if the
 * probe never ran). Returns 0 (unknown / no probe yet), 50, 100,
 * 200 or 400+ kHz. A neighbour within 6 dB of centre means the
 * signal is still strong there, so it is at least that wide. */
uint32_t freq_bandwidth_estimate(
    float centre_rssi,
    float rssi_m100,
    float rssi_p100,
    float rssi_m200,
    float rssi_p200);

/* Stability from the RSSI spread (max - min) seen while present:
 * <= 3 dB STEADY, <= 10 dB VARIES, else UNSTABLE. */
const char* freq_stability_label(float spread_db);

/* Rolling analyser: feed one RSSI sample per 30 ms tick. */
typedef struct {
    uint32_t window_ms; /* total time observed */
    uint32_t present_ms; /* time above threshold */
    uint32_t burst_count; /* distinct present-episodes */
    uint32_t cur_burst_ms; /* length of the current episode */
    uint32_t longest_burst_ms;
    bool was_present;
    float peak_rssi;
    float min_rssi; /* min while present */
    float max_rssi; /* max while present */
    uint32_t samples;
    /* Neighbour probes for the bandwidth estimate. -120 = not run. */
    float rssi_m100;
    float rssi_p100;
    float rssi_m200;
    float rssi_p200;
} FreqAnalyzer;

void freq_analyzer_init(FreqAnalyzer* a);
void freq_analyzer_sample(FreqAnalyzer* a, float rssi_dbm, float threshold_dbm);
FreqPattern freq_analyzer_pattern(const FreqAnalyzer* a);
uint8_t freq_analyzer_duty(const FreqAnalyzer* a);
uint32_t freq_analyzer_bandwidth(const FreqAnalyzer* a);
float freq_analyzer_spread(const FreqAnalyzer* a);

/* --- Device-type classifier (best guess, never certain) --- */

typedef struct {
    const char* type; /* long label, for Recent IDs + SD log */
    const char* short_type; /* short label, fits the 128 px screen */
    FreqConfidence confidence;
    const char* reason; /* why this guess, short */
} FreqGuess;

FreqGuess freq_classify(
    uint32_t freq_hz,
    FreqPattern pattern,
    uint32_t present_ms,
    uint8_t duty_pct,
    uint32_t bw_khz,
    float peak_rssi);
const char* freq_conf_label(FreqConfidence conf);

#ifdef __cplusplus
}
#endif
