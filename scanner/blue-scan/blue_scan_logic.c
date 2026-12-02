/*
 * blue_scan_logic.c — pure logic for BlueScan. See blue_scan_logic.h
 * for the honest-limits note: CC1101 range is ~300-928 MHz only.
 */
#include "blue_scan_logic.h"

#include <stdio.h>
#include <string.h>

/* Band table. Order matters: blue_build_steps emits in table order,
 * which is ascending frequency. Keep it sorted. */
static const GovBand blue_band_table[] = {
    /* 315 MHz — generic sub-GHz activity check (key fobs, sensors). */
    {315000000u, 315000000u, 0, "315 MHz sub-GHz", "315MHz", GovGroupIsm, false},
    /* 380-400 MHz — DoD / federal P25 trunking. */
    {380000000u,
     400000000u,
     BLUE_SCAN_STEP_HZ,
     "DoD / Fed P25 380-400",
     "DoD P25",
     GovGroupFed,
     false},
    /* 406.1-420 MHz — federal. */
    {406100000u, 420000000u, BLUE_SCAN_STEP_HZ, "Federal 406-420", "Federal", GovGroupFed, false},
    /* 433.92 MHz — generic sub-GHz activity check. */
    {433920000u, 433920000u, 0, "433.92 MHz sub-GHz", "433MHz", GovGroupIsm, false},
    /* 450-520 MHz — UHF public safety / federal (incl. T-band).
     * Split at 470 MHz (v1.5): 450-512 was one band, so 513-520
     * was in NO band and never scanned. Now 450-470 (100 steps)
     * + 470-520 (251 steps) = 351 UHF steps, no overlap, no gap.
     * Both are uhf_band, so the menu UHF toggle covers both.
     * NOTE: stock firmware's HAL only accepts 450-464 of this
     * (its RF-path ranges are 300-348 / 387-464 / 779-928 MHz),
     * so on stock the rest — including all of 470-520 — is
     * skipped at runtime by the `valid` predicate and counted;
     * Unleashed may accept more. The step list is built through
     * that predicate either way, never assumed. */
    {450000000u,
     469800000u,
     BLUE_SCAN_STEP_HZ,
     "UHF PubSafe/Fed 450-470",
     "UHF 450",
     GovGroupPubSafe,
     true},
    {470000000u,
     520000000u,
     BLUE_SCAN_STEP_HZ,
     "UHF T-Band 470-520",
     "UHF 470",
     GovGroupPubSafe,
     true},
    /* 764-776 MHz — 700 MHz public safety. NOTE: also outside
     * the stock HAL path ranges (779-928 starts at 779), so on
     * stock this whole band is skipped at runtime. */
    {764000000u,
     776000000u,
     BLUE_SCAN_STEP_HZ,
     "700MHz PubSafe 764-776",
     "700 PS",
     GovGroupPubSafe,
     false},
    /* 794-806 MHz — 700 MHz public safety. */
    {794000000u,
     806000000u,
     BLUE_SCAN_STEP_HZ,
     "700MHz PubSafe 794-806",
     "700 PS",
     GovGroupPubSafe,
     false},
    /* 851-869 MHz — 800 MHz public safety trunking. */
    {851000000u,
     869000000u,
     BLUE_SCAN_STEP_HZ,
     "800MHz Trunk 851-869",
     "800 Trk",
     GovGroupPubSafe,
     false},
    /* 902-928 MHz — ISM / sub-GHz activity. */
    {902000000u, 928000000u, BLUE_SCAN_STEP_HZ, "ISM 900 902-928", "ISM 900", GovGroupIsm, false},
};
#define BLUE_BAND_COUNT (sizeof(blue_band_table) / sizeof(blue_band_table[0]))

const GovBand* blue_bands(size_t* count) {
    if(count) *count = BLUE_BAND_COUNT;
    return blue_band_table;
}

const GovBand* blue_band_for_freq(uint32_t freq_hz) {
    for(size_t i = 0; i < BLUE_BAND_COUNT; i++) {
        if(freq_hz >= blue_band_table[i].start_hz && freq_hz <= blue_band_table[i].stop_hz) {
            return &blue_band_table[i];
        }
    }
    return NULL;
}

const char* blue_group_label(GovGroup group) {
    switch(group) {
    case GovGroupAll:
        return "ALL";
    case GovGroupFed:
        return "FED";
    case GovGroupPubSafe:
        return "PUBSAFE";
    case GovGroupIsm:
        return "ISM";
    default:
        return "ALL";
    }
}

const char* blue_mode_label(BlueScanMode mode) {
    switch(mode) {
    case BlueScanModeSweep:
        return "SWEEP";
    case BlueScanModeHop:
        return "HOP";
    default:
        return "SWEEP";
    }
}

const char* blue_beep_label(bool muted) {
    return muted ? "OFF" : "ON";
}

GovLevel blue_proximity_level(float rssi_dbm) {
    if(rssi_dbm > -45.0f) return GovLevelVeryClose;
    if(rssi_dbm >= -60.0f) return GovLevelHot;
    if(rssi_dbm >= -75.0f) return GovLevelWarm;
    if(rssi_dbm >= -90.0f) return GovLevelSignal;
    return GovLevelCold;
}

const char* blue_level_label(GovLevel level) {
    switch(level) {
    case GovLevelCold:
        return "FAR / COLD";
    case GovLevelSignal:
        return "SIGNAL";
    case GovLevelWarm:
        return "WARM";
    case GovLevelHot:
        return "HOT";
    case GovLevelVeryClose:
        return "VERY CLOSE";
    default:
        return "FAR / COLD";
    }
}

uint32_t blue_beep_interval_ms(GovLevel level) {
    switch(level) {
    case GovLevelSignal:
        return 1000;
    case GovLevelWarm:
        return 500;
    case GovLevelHot:
        return 250;
    case GovLevelVeryClose:
        return 120;
    case GovLevelCold:
    default:
        return 0;
    }
}

void blue_range_estimate(char* dst, size_t size, float rssi_dbm, bool antenna_ext) {
    if(dst == NULL || size == 0) return;
    /* Brackets follow the proximity levels exactly: > -45 VC,
     * -60..-45 HOT, -75..-60 WARM, -90..-75 SIGNAL, < -90 COLD.
     * Feet close, miles far — imperial only, no metres on screen.
     * EXT is ~3x INT (about +10 dB). Reference: a strong 5 W
     * handheld; a weak 10 mW fob/sensor reads the same RSSI at a
     * fraction of these distances (see the README range tables). */
    const char* est;
    if(antenna_ext) {
        if(rssi_dbm > -45.0f) {
            est = "<300ft";
        } else if(rssi_dbm >= -60.0f) {
            est = "300ft-0.3mi";
        } else if(rssi_dbm >= -75.0f) {
            est = "0.3-2mi";
        } else if(rssi_dbm >= -90.0f) {
            est = "2-6mi";
        } else {
            est = "6+mi";
        }
    } else {
        if(rssi_dbm > -45.0f) {
            est = "<100ft";
        } else if(rssi_dbm >= -60.0f) {
            est = "100-500ft";
        } else if(rssi_dbm >= -75.0f) {
            est = "500ft-0.6mi";
        } else if(rssi_dbm >= -90.0f) {
            est = "0.6-3mi";
        } else {
            est = "3+mi";
        }
    }
    snprintf(dst, size, "%s", est);
}

uint8_t blue_rssi_to_bar(float rssi_dbm, uint8_t width) {
    if(rssi_dbm <= BLUE_RSSI_FLOOR_DBM) return 0;
    if(rssi_dbm >= BLUE_RSSI_CEIL_DBM) return width;
    float frac = (rssi_dbm - BLUE_RSSI_FLOOR_DBM) / (BLUE_RSSI_CEIL_DBM - BLUE_RSSI_FLOOR_DBM);
    return (uint8_t)(frac * (float)width);
}

void blue_fmt_freq(char* dst, size_t size, uint32_t freq_hz) {
    if(dst == NULL || size == 0) return;
    uint32_t mhz = freq_hz / 1000000u;
    uint32_t khz = (freq_hz % 1000000u) / 1000u;
    snprintf(dst, size, "%lu.%03lu MHz", (unsigned long)mhz, (unsigned long)khz);
}

void blue_fmt_rssi(char* dst, size_t size, float rssi_dbm) {
    if(dst == NULL || size == 0) return;
    int v = (int)(rssi_dbm < 0.0f ? rssi_dbm - 0.5f : rssi_dbm + 0.5f);
    snprintf(dst, size, "%d dBm", v);
}

size_t blue_build_steps(
    GovGroup group,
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
    for(size_t b = 0; b < BLUE_BAND_COUNT; b++) {
        const GovBand* band = &blue_band_table[b];
        if(group != GovGroupAll && band->group != group) continue;
        if(band->uhf_band && !uhf_enabled) continue;
        if(band->step_hz == 0) {
            /* Spot frequency. */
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
                /* Guard against overflow on the last step. */
                if(f > band->stop_hz - band->step_hz) break;
            }
        }
    }
    if(skipped) *skipped = skip;
    return count;
}

/* xorshift32 — small, deterministic, no libc rand() state. */
static uint32_t blue_prng_next(uint32_t* state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

void blue_shuffle_steps(uint32_t* steps, size_t count, uint32_t seed) {
    if(steps == NULL || count < 2) return;
    uint32_t state = (seed != 0) ? seed : 0x9E3779B9u;
    /* Fisher-Yates: for i from the end down, swap steps[i] with a
     * random earlier-or-equal entry. Every permutation is equally
     * likely and every step appears exactly once. */
    for(size_t i = count - 1; i > 0; i--) {
        size_t j = (size_t)(blue_prng_next(&state) % (uint32_t)(i + 1));
        uint32_t tmp = steps[i];
        steps[i] = steps[j];
        steps[j] = tmp;
    }
}

/* --- Manual tune helpers (v1.3) --- */

static const uint32_t blue_tune_step_table[BLUE_TUNE_STEP_COUNT] = {
    10000u, /* 10 kHz — fine */
    100000u, /* 100 kHz — default */
    1000000u, /* 1 MHz */
    10000000u, /* 10 MHz — coarse */
};

static const char* blue_tune_step_labels[BLUE_TUNE_STEP_COUNT] = {
    "10 kHz",
    "100 kHz",
    "1 MHz",
    "10 MHz",
};

uint32_t blue_tune_step_hz(size_t step_idx) {
    if(step_idx >= BLUE_TUNE_STEP_COUNT) return 100000u;
    return blue_tune_step_table[step_idx];
}

const char* blue_tune_step_label(size_t step_idx) {
    if(step_idx >= BLUE_TUNE_STEP_COUNT) return "100 kHz";
    return blue_tune_step_labels[step_idx];
}

size_t blue_tune_step_cycle(size_t step_idx, int direction) {
    /* Normalise the index first so a stale value can never
     * escape the cycle. */
    size_t idx = (step_idx < BLUE_TUNE_STEP_COUNT) ? step_idx : 1;
    if(direction > 0) {
        return (idx + 1) % BLUE_TUNE_STEP_COUNT;
    }
    if(direction < 0) {
        return (idx + BLUE_TUNE_STEP_COUNT - 1) % BLUE_TUNE_STEP_COUNT;
    }
    return idx;
}

uint32_t blue_tune_step_freq(uint32_t freq_hz, uint32_t step_hz, int direction) {
    /* Clamp the input first: a frequency already outside the
     * range (e.g. a stale held value) steps from the nearest
     * edge instead of from out of range. */
    uint32_t freq = freq_hz;
    if(freq < BLUE_TUNE_MIN_HZ) freq = BLUE_TUNE_MIN_HZ;
    if(freq > BLUE_TUNE_MAX_HZ) freq = BLUE_TUNE_MAX_HZ;
    if(direction > 0) {
        /* 64-bit math: freq + step can exceed 32 bits in theory,
         * and the clamp must win over any wrap. */
        uint64_t next = (uint64_t)freq + (uint64_t)step_hz;
        return (next > BLUE_TUNE_MAX_HZ) ? BLUE_TUNE_MAX_HZ : (uint32_t)next;
    }
    if(direction < 0) {
        if(step_hz >= freq - BLUE_TUNE_MIN_HZ) return BLUE_TUNE_MIN_HZ;
        return freq - step_hz;
    }
    return freq;
}
