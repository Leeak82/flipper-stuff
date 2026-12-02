/*
 * freq_id_logic.c — pure logic for FreqID. See freq_id_logic.h
 * for the honest-limits note: frequency + RSSI + pattern is a
 * best guess, never a definitive identification.
 */
#include "freq_id_logic.h"

#include <stdio.h>
#include <string.h>

static const FreqBand freq_band_table[] = {
    {315000000u, 315000000u, 0, "315 MHz sub-GHz", "315MHz", FreqGroupIsm, false},
    {380000000u,
     400000000u,
     FREQ_SCAN_STEP_HZ,
     "DoD / Fed P25 380-400",
     "DoD P25",
     FreqGroupFed,
     false},
    {406100000u, 420000000u, FREQ_SCAN_STEP_HZ, "Federal 406-420", "Federal", FreqGroupFed, false},
    {433920000u, 433920000u, 0, "433.92 MHz sub-GHz", "433MHz", FreqGroupIsm, false},
    /* 450-512 was one band before v1.2: 513-520 was in NO band
     * at all, and stock HAL refuses 464-779 anyway, so 470-512
     * was skipped at runtime too. Split at 470 MHz: 450-470
     * (100 steps, 450.0-469.8) + 470-520 (251 steps, 470.0-
     * 520.0) = 351 UHF steps, no overlap, no gap. Both are
     * uhf_band, so the UHF toggle / PUBSAFE preset cover both. */
    {450000000u,
     469800000u,
     FREQ_SCAN_STEP_HZ,
     "UHF PubSafe/Fed 450-470",
     "UHF 450",
     FreqGroupPubSafe,
     true},
    {470000000u,
     520000000u,
     FREQ_SCAN_STEP_HZ,
     "UHF T-Band 470-520",
     "UHF 470",
     FreqGroupPubSafe,
     true},
    {764000000u,
     776000000u,
     FREQ_SCAN_STEP_HZ,
     "700MHz PubSafe 764-776",
     "700 PS",
     FreqGroupPubSafe,
     false},
    {794000000u,
     806000000u,
     FREQ_SCAN_STEP_HZ,
     "700MHz PubSafe 794-806",
     "700 PS",
     FreqGroupPubSafe,
     false},
    {851000000u,
     869000000u,
     FREQ_SCAN_STEP_HZ,
     "800MHz Trunk 851-869",
     "800 Trk",
     FreqGroupPubSafe,
     false},
    {902000000u, 928000000u, FREQ_SCAN_STEP_HZ, "ISM 900 902-928", "ISM 900", FreqGroupIsm, false},
};
#define FREQ_BAND_COUNT (sizeof(freq_band_table) / sizeof(freq_band_table[0]))

const FreqBand* freq_bands(size_t* count) {
    if(count) *count = FREQ_BAND_COUNT;
    return freq_band_table;
}

const FreqBand* freq_band_for_freq(uint32_t freq_hz) {
    for(size_t i = 0; i < FREQ_BAND_COUNT; i++) {
        if(freq_hz >= freq_band_table[i].start_hz && freq_hz <= freq_band_table[i].stop_hz) {
            return &freq_band_table[i];
        }
    }
    return NULL;
}

const char* freq_group_label(FreqGroup group) {
    switch(group) {
    case FreqGroupAll:
        return "ALL";
    case FreqGroupFed:
        return "FED";
    case FreqGroupPubSafe:
        return "PUBSAFE";
    case FreqGroupIsm:
        return "ISM";
    default:
        return "ALL";
    }
}

const char* freq_mode_label(FreqScanMode mode) {
    switch(mode) {
    case FreqScanModeSweep:
        return "SWEEP";
    case FreqScanModeHop:
        return "HOP";
    default:
        return "SWEEP";
    }
}

const char* freq_beep_label(bool muted) {
    return muted ? "OFF" : "ON";
}

FreqLevel freq_proximity_level(float rssi_dbm) {
    if(rssi_dbm > -45.0f) return FreqLevelVeryClose;
    if(rssi_dbm >= -60.0f) return FreqLevelHot;
    if(rssi_dbm >= -75.0f) return FreqLevelWarm;
    if(rssi_dbm >= -90.0f) return FreqLevelSignal;
    return FreqLevelCold;
}

const char* freq_level_label(FreqLevel level) {
    switch(level) {
    case FreqLevelCold:
        return "FAR / COLD";
    case FreqLevelSignal:
        return "SIGNAL";
    case FreqLevelWarm:
        return "WARM";
    case FreqLevelHot:
        return "HOT";
    case FreqLevelVeryClose:
        return "VERY CLOSE";
    default:
        return "FAR / COLD";
    }
}

uint32_t freq_beep_interval_ms(FreqLevel level) {
    switch(level) {
    case FreqLevelSignal:
        return 1000;
    case FreqLevelWarm:
        return 500;
    case FreqLevelHot:
        return 250;
    case FreqLevelVeryClose:
        return 120;
    case FreqLevelCold:
    default:
        return 0;
    }
}

uint8_t freq_rssi_to_bar(float rssi_dbm, uint8_t width) {
    if(rssi_dbm <= FREQ_RSSI_FLOOR_DBM) return 0;
    if(rssi_dbm >= FREQ_RSSI_CEIL_DBM) return width;
    float frac = (rssi_dbm - FREQ_RSSI_FLOOR_DBM) / (FREQ_RSSI_CEIL_DBM - FREQ_RSSI_FLOOR_DBM);
    return (uint8_t)(frac * (float)width);
}

void freq_fmt_freq(char* dst, size_t size, uint32_t freq_hz) {
    if(dst == NULL || size == 0) return;
    uint32_t mhz = freq_hz / 1000000u;
    uint32_t khz = (freq_hz % 1000000u) / 1000u;
    snprintf(dst, size, "%lu.%03lu MHz", (unsigned long)mhz, (unsigned long)khz);
}

void freq_fmt_rssi(char* dst, size_t size, float rssi_dbm) {
    if(dst == NULL || size == 0) return;
    int v = (int)(rssi_dbm < 0.0f ? rssi_dbm - 0.5f : rssi_dbm + 0.5f);
    snprintf(dst, size, "%d dBm", v);
}

size_t freq_build_steps(
    FreqGroup group,
    bool uhf_enabled,
    uint32_t* out,
    size_t max,
    bool (*valid)(uint32_t freq_hz, void* ctx),
    void* ctx,
    size_t* skipped) {
    size_t count = 0;
    size_t skip = 0;
    if(out == NULL || max == 0) {
        if(skipped) *skipped = 0;
        return 0;
    }
    for(size_t b = 0; b < FREQ_BAND_COUNT; b++) {
        const FreqBand* band = &freq_band_table[b];
        if(group != FreqGroupAll && band->group != group) continue;
        if(band->uhf_band && !uhf_enabled) continue;
        if(band->step_hz == 0) {
            if(valid && !valid(band->start_hz, ctx)) {
                skip++;
                continue;
            }
            if(count < max) out[count++] = band->start_hz;
        } else {
            for(uint32_t f = band->start_hz; f <= band->stop_hz; f += band->step_hz) {
                if(valid && !valid(f, ctx)) {
                    skip++;
                    continue;
                }
                if(count < max) {
                    out[count++] = f;
                } else {
                    break;
                }
                if(f > band->stop_hz - band->step_hz) break;
            }
        }
    }
    if(skipped) *skipped = skip;
    return count;
}

static uint32_t freq_prng_next(uint32_t* state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

void freq_shuffle_steps(uint32_t* steps, size_t count, uint32_t seed) {
    if(steps == NULL || count < 2) return;
    uint32_t state = (seed != 0) ? seed : 0x9E3779B9u;
    for(size_t i = count - 1; i > 0; i--) {
        size_t j = (size_t)(freq_prng_next(&state) % (uint32_t)(i + 1));
        uint32_t tmp = steps[i];
        steps[i] = steps[j];
        steps[j] = tmp;
    }
}

static const uint32_t freq_tune_step_table[FREQ_TUNE_STEP_COUNT] =
    {10000u, 100000u, 1000000u, 10000000u};
static const char* freq_tune_step_labels[FREQ_TUNE_STEP_COUNT] =
    {"10 kHz", "100 kHz", "1 MHz", "10 MHz"};

uint32_t freq_tune_step_hz(size_t step_idx) {
    if(step_idx >= FREQ_TUNE_STEP_COUNT) return 100000u;
    return freq_tune_step_table[step_idx];
}

const char* freq_tune_step_label(size_t step_idx) {
    if(step_idx >= FREQ_TUNE_STEP_COUNT) return "100 kHz";
    return freq_tune_step_labels[step_idx];
}

size_t freq_tune_step_cycle(size_t step_idx, int direction) {
    size_t idx = (step_idx < FREQ_TUNE_STEP_COUNT) ? step_idx : 1;
    if(direction > 0) return (idx + 1) % FREQ_TUNE_STEP_COUNT;
    if(direction < 0) return (idx + FREQ_TUNE_STEP_COUNT - 1) % FREQ_TUNE_STEP_COUNT;
    return idx;
}

uint32_t freq_tune_step_freq(uint32_t freq_hz, uint32_t step_hz, int direction) {
    uint32_t freq = freq_hz;
    if(freq < FREQ_TUNE_MIN_HZ) freq = FREQ_TUNE_MIN_HZ;
    if(freq > FREQ_TUNE_MAX_HZ) freq = FREQ_TUNE_MAX_HZ;
    if(direction > 0) {
        uint64_t next = (uint64_t)freq + (uint64_t)step_hz;
        return (next > FREQ_TUNE_MAX_HZ) ? FREQ_TUNE_MAX_HZ : (uint32_t)next;
    }
    if(direction < 0) {
        if(step_hz >= freq - FREQ_TUNE_MIN_HZ) return FREQ_TUNE_MIN_HZ;
        return freq - step_hz;
    }
    return freq;
}

/* --- Scan range selection --- */

/* Band-table index -> toggle bit. Bands 6 and 7 (the two 700 MHz
 * bands) share toggle bit 6. */
static uint16_t freq_band_toggle_bit(size_t band_idx) {
    static const uint16_t bits[FREQ_BAND_COUNT] = {
        0x01u, /* 315 */
        0x02u, /* 380-400 */
        0x04u, /* 406-420 */
        0x08u, /* 433.92 */
        0x10u, /* 450-470 */
        0x20u, /* 470-520 */
        0x40u, /* 764-776 (700) */
        0x40u, /* 794-806 (700) */
        0x80u, /* 851-869 (800) */
        0x100u, /* 902-928 */
    };
    if(band_idx >= FREQ_BAND_COUNT) return 0;
    return bits[band_idx];
}

void freq_range_sel_init(FreqRangeSel* sel) {
    if(sel == NULL) return;
    sel->band_mask = FREQ_RANGE_ALL_MASK;
    sel->custom_enabled = false;
    sel->custom_start_hz = 400000000u;
    sel->custom_end_hz = 420000000u;
}

uint16_t freq_preset_mask(FreqGroup group) {
    switch(group) {
    case FreqGroupFed:
        return FREQ_RANGE_FED_MASK;
    case FreqGroupPubSafe:
        return FREQ_RANGE_PUBSAFE_MASK;
    case FreqGroupIsm:
        return FREQ_RANGE_ISM_MASK;
    case FreqGroupAll:
    default:
        return FREQ_RANGE_ALL_MASK;
    }
}

const char* freq_range_toggle_label(size_t toggle_idx) {
    static const char* labels[FREQ_RANGE_TOGGLE_COUNT] = {
        "315 MHz",
        "380-400 MHz",
        "406-420 MHz",
        "433.92 MHz",
        "450-470 MHz",
        "470-520 MHz",
        "700 MHz",
        "800 MHz",
        "902-928 MHz",
    };
    if(toggle_idx >= FREQ_RANGE_TOGGLE_COUNT) return "?";
    return labels[toggle_idx];
}

uint8_t freq_range_enabled_count(const FreqRangeSel* sel) {
    if(sel == NULL) return 0;
    uint8_t n = 0;
    for(size_t i = 0; i < FREQ_RANGE_TOGGLE_COUNT; i++) {
        if(sel->band_mask & (1u << i)) n++;
    }
    return n;
}

void freq_range_summary(char* dst, size_t size, const FreqRangeSel* sel) {
    if(dst == NULL || size == 0) return;
    if(sel == NULL) {
        snprintf(dst, size, "ALL");
        return;
    }
    if(sel->custom_enabled) {
        snprintf(
            dst,
            size,
            "CUSTOM %lu-%lu",
            (unsigned long)(sel->custom_start_hz / 1000000u),
            (unsigned long)(sel->custom_end_hz / 1000000u));
        return;
    }
    if(sel->band_mask == FREQ_RANGE_ALL_MASK) {
        snprintf(dst, size, "ALL");
    } else if(sel->band_mask == FREQ_RANGE_FED_MASK) {
        snprintf(dst, size, "FED");
    } else if(sel->band_mask == FREQ_RANGE_PUBSAFE_MASK) {
        snprintf(dst, size, "PUBSAFE");
    } else if(sel->band_mask == FREQ_RANGE_ISM_MASK) {
        snprintf(dst, size, "ISM");
    } else {
        snprintf(dst, size, "%u bands", freq_range_enabled_count(sel));
    }
}

size_t freq_build_steps_sel(
    const FreqRangeSel* sel,
    uint32_t* out,
    size_t max,
    bool (*valid)(uint32_t freq_hz, void* ctx),
    void* ctx,
    size_t* skipped) {
    size_t count = 0;
    size_t skip = 0;
    if(sel == NULL || out == NULL || max == 0) {
        if(skipped) *skipped = 0;
        return 0;
    }
    if(sel->custom_enabled) {
        /* Custom range only: 200 kHz steps, clamped to the
         * radio's 300-928 MHz range. An inverted range
         * (start > end) sweeps nothing — the app shows
         * NO FREQUENCIES instead of crashing or wrapping. */
        uint32_t start = sel->custom_start_hz;
        uint32_t end = sel->custom_end_hz;
        if(start < FREQ_TUNE_MIN_HZ) start = FREQ_TUNE_MIN_HZ;
        if(end > FREQ_TUNE_MAX_HZ) end = FREQ_TUNE_MAX_HZ;
        if(start > end) {
            if(skipped) *skipped = 0;
            return 0;
        }
        for(uint32_t f = start; f <= end; f += FREQ_SCAN_STEP_HZ) {
            if(valid && !valid(f, ctx)) {
                skip++;
            } else if(count < max) {
                out[count++] = f;
            } else {
                break;
            }
            if(f > end - FREQ_SCAN_STEP_HZ) break;
        }
        if(skipped) *skipped = skip;
        return count;
    }
    for(size_t b = 0; b < FREQ_BAND_COUNT; b++) {
        const FreqBand* band = &freq_band_table[b];
        if(!(sel->band_mask & freq_band_toggle_bit(b))) continue;
        if(band->step_hz == 0) {
            if(valid && !valid(band->start_hz, ctx)) {
                skip++;
                continue;
            }
            if(count < max) out[count++] = band->start_hz;
        } else {
            for(uint32_t f = band->start_hz; f <= band->stop_hz; f += band->step_hz) {
                if(valid && !valid(f, ctx)) {
                    skip++;
                    continue;
                }
                if(count < max) {
                    out[count++] = f;
                } else {
                    break;
                }
                if(f > band->stop_hz - band->step_hz) break;
            }
        }
    }
    if(skipped) *skipped = skip;
    return count;
}

/* --- Analysis --- */

uint8_t freq_duty_cycle(uint32_t present_ms, uint32_t window_ms) {
    if(window_ms == 0) return 0;
    if(present_ms >= window_ms) return 100;
    return (uint8_t)((present_ms * 100u) / window_ms);
}

FreqPattern freq_classify_pattern(uint32_t present_ms, uint32_t window_ms, uint32_t burst_count) {
    if(present_ms == 0 || window_ms == 0) return FreqPatternNone;
    uint8_t duty = freq_duty_cycle(present_ms, window_ms);
    /* Steady for >= 2 s at high duty = continuous, whatever the
     * burst count says (one long episode is still continuous). */
    if(present_ms >= FREQ_CONTINUOUS_MS && duty >= 80) return FreqPatternContinuous;
    if(burst_count >= 2) return FreqPatternIntermittent;
    if(present_ms < FREQ_BURST_MAX_MS) return FreqPatternBurst;
    /* One episode 0.5-2 s, low duty: it came and went — treat as
     * a burst that lasted a while, not a steady carrier. */
    if(duty < 50) return FreqPatternBurst;
    return FreqPatternIntermittent;
}

const char* freq_pattern_label(FreqPattern pattern) {
    switch(pattern) {
    case FreqPatternBurst:
        return "BURST";
    case FreqPatternIntermittent:
        return "INTERMIT";
    case FreqPatternContinuous:
        return "CONTIN";
    case FreqPatternNone:
    default:
        return "NONE";
    }
}

uint32_t freq_bandwidth_estimate(
    float centre_rssi,
    float rssi_m100,
    float rssi_p100,
    float rssi_m200,
    float rssi_p200) {
    /* No probe yet: every neighbour still at the -120 sentinel. */
    if(rssi_m100 <= -119.0f && rssi_p100 <= -119.0f && rssi_m200 <= -119.0f &&
       rssi_p200 <= -119.0f) {
        return 0;
    }
    /* A neighbour within 6 dB of centre means the signal is
     * still strong there, so it is at least that wide. */
    bool wide200 = (rssi_m200 > centre_rssi - 6.0f) || (rssi_p200 > centre_rssi - 6.0f);
    bool wide100 = (rssi_m100 > centre_rssi - 6.0f) || (rssi_p100 > centre_rssi - 6.0f);
    if(wide200) return 400;
    if(wide100) return 200;
    /* Neither neighbour close: narrow signal, under ~100 kHz. */
    return 50;
}

const char* freq_stability_label(float spread_db) {
    if(spread_db <= 3.0f) return "STEADY";
    if(spread_db <= 10.0f) return "VARIES";
    return "UNSTABLE";
}

void freq_analyzer_init(FreqAnalyzer* a) {
    if(a == NULL) return;
    memset(a, 0, sizeof(FreqAnalyzer));
    a->peak_rssi = -120.0f;
    a->min_rssi = 0.0f;
    a->max_rssi = -120.0f;
    a->rssi_m100 = -120.0f;
    a->rssi_p100 = -120.0f;
    a->rssi_m200 = -120.0f;
    a->rssi_p200 = -120.0f;
}

void freq_analyzer_sample(FreqAnalyzer* a, float rssi_dbm, float threshold_dbm) {
    if(a == NULL) return;
    a->window_ms += FREQ_SAMPLE_MS;
    a->samples++;
    bool present = (rssi_dbm >= threshold_dbm);
    if(present) {
        a->present_ms += FREQ_SAMPLE_MS;
        a->cur_burst_ms += FREQ_SAMPLE_MS;
        if(!a->was_present) a->burst_count++;
        if(a->cur_burst_ms > a->longest_burst_ms) a->longest_burst_ms = a->cur_burst_ms;
        if(rssi_dbm > a->peak_rssi) a->peak_rssi = rssi_dbm;
        if(a->min_rssi == 0.0f || rssi_dbm < a->min_rssi) a->min_rssi = rssi_dbm;
        if(rssi_dbm > a->max_rssi) a->max_rssi = rssi_dbm;
    } else {
        a->cur_burst_ms = 0;
    }
    a->was_present = present;
}

FreqPattern freq_analyzer_pattern(const FreqAnalyzer* a) {
    if(a == NULL) return FreqPatternNone;
    return freq_classify_pattern(a->present_ms, a->window_ms, a->burst_count);
}

uint8_t freq_analyzer_duty(const FreqAnalyzer* a) {
    if(a == NULL) return 0;
    return freq_duty_cycle(a->present_ms, a->window_ms);
}

uint32_t freq_analyzer_bandwidth(const FreqAnalyzer* a) {
    if(a == NULL) return 0;
    float centre = (a->peak_rssi > -120.0f) ? a->peak_rssi : -120.0f;
    return freq_bandwidth_estimate(centre, a->rssi_m100, a->rssi_p100, a->rssi_m200, a->rssi_p200);
}

float freq_analyzer_spread(const FreqAnalyzer* a) {
    if(a == NULL || a->present_ms == 0 || a->min_rssi == 0.0f) return 0.0f;
    return a->max_rssi - a->min_rssi;
}

/* --- Classifier --- */

const char* freq_conf_label(FreqConfidence conf) {
    switch(conf) {
    case FreqConfLow:
        return "LOW";
    case FreqConfMed:
        return "MED";
    case FreqConfHigh:
        return "HIGH";
    default:
        return "LOW";
    }
}

static FreqGuess
    freq_guess(const char* type, const char* short_type, FreqConfidence conf, const char* reason) {
    FreqGuess g;
    g.type = type;
    g.short_type = short_type;
    g.confidence = conf;
    g.reason = reason;
    return g;
}

FreqGuess freq_classify(
    uint32_t freq_hz,
    FreqPattern pattern,
    uint32_t present_ms,
    uint8_t duty_pct,
    uint32_t bw_khz,
    float peak_rssi) {
    (void)present_ms;
    (void)duty_pct;
    (void)bw_khz;
    /* Weak signal: not enough evidence for any guess. */
    if(peak_rssi < -90.0f || pattern == FreqPatternNone) {
        return freq_guess("Unknown device", "Unknown", FreqConfLow, "too weak / nothing seen");
    }
    bool strong = (peak_rssi >= -60.0f);
    FreqConfidence med = strong ? FreqConfMed : FreqConfLow;

    /* 863-870 MHz is the EU ISM slice inside the 851-869 band:
     * check it before the trunking rule below. */
    if(freq_hz >= 863000000u && freq_hz <= 870000000u) {
        return freq_guess(
            "ISM sensor / LoRa device", "ISM / LoRa", med, "863-870 ISM, burst/intermit");
    }
    /* 315 MHz: the shared fob / sensor band. */
    if(freq_hz >= 314000000u && freq_hz <= 316000000u) {
        if(pattern == FreqPatternBurst) {
            return freq_guess(
                "Car key fob / garage remote", "Key fob", med, "315 MHz short burst");
        }
        if(pattern == FreqPatternIntermittent) {
            return freq_guess(
                "TPMS / tire sensor / weather sensor", "TPMS sensor", med, "315 MHz repeat bursts");
        }
        return freq_guess(
            "Sensor / alarm (steady)", "Sensor", FreqConfLow, "315 MHz steady, unusual");
    }
    /* 433.92 MHz: the other shared fob / sensor band. */
    if(freq_hz >= 433000000u && freq_hz <= 434500000u) {
        if(pattern == FreqPatternBurst) {
            return freq_guess(
                "Garage remote / key fob / alarm sensor",
                "Garage remote",
                med,
                "433.92 MHz short burst");
        }
        if(pattern == FreqPatternIntermittent) {
            return freq_guess(
                "Weather station / wireless sensor",
                "Weather sensor",
                med,
                "433.92 MHz repeat bursts");
        }
        return freq_guess(
            "Sensor / alarm (steady)", "Sensor", FreqConfLow, "433.92 MHz steady, unusual");
    }
    /* 470-520 MHz UHF T-band: checked BEFORE the generic pubsafe
     * rule below. Continuous = likely a T-band public-safety
     * radio; burst / intermittent = a UHF sensor or GMRS-type
     * device. Confidence is capped at MED here — never HIGH on
     * frequency alone, T-band shares the band with too many
     * other users (GMRS, business, sensors) for a HIGH call. */
    if(freq_hz >= 470000000u && freq_hz <= 520000000u) {
        if(pattern == FreqPatternContinuous) {
            return freq_guess(
                "Public safety / UHF T-band radio",
                "UHF T-Band",
                strong ? FreqConfMed : FreqConfLow,
                "470-520 T-band, steady carrier");
        }
        if(pattern == FreqPatternIntermittent) {
            return freq_guess(
                "UHF sensor / GMRS-type device", "UHF sensor", med, "470-520, repeat bursts");
        }
        return freq_guess(
            "UHF sensor / GMRS-type device", "UHF sensor", FreqConfLow, "470-520 short burst");
    }
    /* Public safety: federal / DoD / 700 / 800 MHz, and UHF. */
    bool pubsafe = (freq_hz >= 380000000u && freq_hz <= 420000000u) ||
                   (freq_hz >= 450000000u && freq_hz <= 520000000u) ||
                   (freq_hz >= 764000000u && freq_hz <= 806000000u) ||
                   (freq_hz >= 851000000u && freq_hz <= 869000000u);
    if(pubsafe) {
        if(pattern == FreqPatternContinuous) {
            /* Steady carrier on a public-safety band is the
             * strongest match this classifier can make. */
            return freq_guess(
                "Public safety radio / P25 trunking",
                "PubSafe / P25",
                strong ? FreqConfHigh : FreqConfMed,
                "pubsafe band, steady carrier");
        }
        if(pattern == FreqPatternIntermittent) {
            return freq_guess(
                "Public safety radio / P25 trunking",
                "PubSafe / P25",
                med,
                "pubsafe band, repeat bursts");
        }
        return freq_guess(
            "UHF / public safety handheld", "UHF radio", FreqConfLow, "pubsafe band, short burst");
    }
    /* 902-928 MHz ISM. */
    if(freq_hz >= 902000000u && freq_hz <= 928000000u) {
        return freq_guess("ISM sensor / LoRa device", "ISM / LoRa", med, "902-928 ISM band");
    }
    /* In a band but no rule matched, or between bands. */
    return freq_guess("Unknown device", "Unknown", FreqConfLow, "no match for this freq");
}
