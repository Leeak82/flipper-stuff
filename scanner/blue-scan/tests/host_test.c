/*
 * host_test.c — host tests for blue_scan_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I.. -o /tmp/blue_scan_logic_test tests/host_test.c ../blue_scan_logic.c
 *   /tmp/blue_scan_logic_test
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blue_scan_logic.h"

static int failures = 0;

#define CHECK(cond, msg)                                   \
    do {                                                   \
        if(!(cond)) {                                      \
            printf("FAIL: %s (line %d)\n", msg, __LINE__); \
            failures++;                                    \
        }                                                  \
    } while(0)

static bool accept_all(uint32_t freq_hz, void* ctx) {
    (void)freq_hz;
    (void)ctx;
    return true;
}

static bool reject_below_387(uint32_t freq_hz, void* ctx) {
    (void)ctx;
    return freq_hz >= 387000000u;
}

/* Stock firmware HAL ranges: 300-348 / 387-464 / 779-928 MHz.
 * Everything in 464-779 MHz — including all of 470-520 — is refused. */
static bool stock_hal(uint32_t freq_hz, void* ctx) {
    (void)ctx;
    return (freq_hz >= 300000000u && freq_hz <= 348000000u) ||
           (freq_hz >= 387000000u && freq_hz <= 464000000u) ||
           (freq_hz >= 779000000u && freq_hz <= 928000000u);
}

static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a;
    uint32_t y = *(const uint32_t*)b;
    return (x > y) - (x < y);
}

int main(void) {
    /* Band table: 9 entries, ascending. */
    size_t count = 0;
    const GovBand* bands = blue_bands(&count);
    CHECK(count == 10, "10 bands in table");
    for(size_t i = 1; i < count; i++) {
        CHECK(bands[i].start_hz > bands[i - 1].start_hz, "bands ascending");
    }

    /* Mode labels. */
    CHECK(strcmp(blue_mode_label(BlueScanModeSweep), "SWEEP") == 0, "sweep label");
    CHECK(strcmp(blue_mode_label(BlueScanModeHop), "HOP") == 0, "hop label");

    /* Beep menu label (v1.4): same `muted` flag Long OK toggles,
     * so menu and Long OK can never disagree. Unmuted = ON. */
    CHECK(strcmp(blue_beep_label(false), "ON") == 0, "beep label ON when unmuted");
    CHECK(strcmp(blue_beep_label(true), "OFF") == 0, "beep label OFF when muted");

    /* Band lookup. */
    CHECK(blue_band_for_freq(315000000u) != NULL, "315 in a band");
    CHECK(strcmp(blue_band_for_freq(315000000u)->short_name, "315MHz") == 0, "315 short name");
    CHECK(blue_band_for_freq(385000000u) != NULL, "385 in DoD band");
    CHECK(strcmp(blue_band_for_freq(385000000u)->short_name, "DoD P25") == 0, "385 band name");
    CHECK(blue_band_for_freq(410000000u) != NULL, "410 in Federal band");
    CHECK(blue_band_for_freq(433920000u) != NULL, "433.92 in a band");
    CHECK(blue_band_for_freq(460000000u) != NULL, "460 in UHF band");
    CHECK(strcmp(blue_band_for_freq(460000000u)->short_name, "UHF 450") == 0, "460 band name");
    CHECK(blue_band_for_freq(500000000u) != NULL, "500 in UHF band");
    CHECK(strcmp(blue_band_for_freq(500000000u)->short_name, "UHF 470") == 0, "500 band name");
    CHECK(blue_band_for_freq(515000000u) != NULL, "515 in 470-520 band");
    CHECK(blue_band_for_freq(520000000u) != NULL, "520 top edge in band");
    CHECK(strcmp(blue_band_for_freq(460000000u)->short_name, "UHF 450") == 0, "460 band name");
    CHECK(blue_band_for_freq(770000000u) != NULL, "770 in 700 PS band");
    CHECK(blue_band_for_freq(800000000u) != NULL, "800 in 700 PS band");
    CHECK(blue_band_for_freq(860000000u) != NULL, "860 in 800 Trk band");
    CHECK(blue_band_for_freq(915000000u) != NULL, "915 in ISM band");
    /* Gaps and out-of-range return NULL. */
    CHECK(blue_band_for_freq(200000000u) == NULL, "200 MHz (VHF) not in any band");
    CHECK(blue_band_for_freq(150000000u) == NULL, "150 MHz VHF gov not in any band");
    CHECK(blue_band_for_freq(600000000u) == NULL, "600 MHz gap is NULL");
    CHECK(blue_band_for_freq(2400000000u) == NULL, "2.4 GHz not in any band");

    /* Proximity levels, incl. boundaries. */
    CHECK(blue_proximity_level(-120.0f) == GovLevelCold, "-120 cold");
    CHECK(blue_proximity_level(-91.0f) == GovLevelCold, "-91 cold");
    CHECK(blue_proximity_level(-90.0f) == GovLevelSignal, "-90 signal");
    CHECK(blue_proximity_level(-75.0f) == GovLevelWarm, "-75 warm");
    CHECK(blue_proximity_level(-60.0f) == GovLevelHot, "-60 hot");
    CHECK(blue_proximity_level(-45.0f) == GovLevelHot, "-45 hot");
    CHECK(blue_proximity_level(-44.0f) == GovLevelVeryClose, "-44 very close");
    CHECK(blue_proximity_level(-30.0f) == GovLevelVeryClose, "-30 very close");
    CHECK(strcmp(blue_level_label(GovLevelVeryClose), "VERY CLOSE") == 0, "label very close");
    CHECK(strcmp(blue_level_label(GovLevelCold), "FAR / COLD") == 0, "label cold");

    /* Beep intervals get faster as the signal gets stronger. */
    CHECK(blue_beep_interval_ms(GovLevelCold) == 0, "cold silent");
    CHECK(blue_beep_interval_ms(GovLevelSignal) == 1000, "signal 1000 ms");
    CHECK(blue_beep_interval_ms(GovLevelWarm) == 500, "warm 500 ms");
    CHECK(blue_beep_interval_ms(GovLevelHot) == 250, "hot 250 ms");
    CHECK(blue_beep_interval_ms(GovLevelVeryClose) == 120, "very close 120 ms");

    /* Range estimate — imperial only, feet close / miles far,
     * 5 W handheld reference. The live v1.1 photo was -80 dBm:
     * INT "0.6-3mi", EXT "2-6mi". */
    char range[16];
    blue_range_estimate(range, sizeof(range), -80.0f, false);
    CHECK(strcmp(range, "0.6-3mi") == 0, "-80 INT is 0.6-3mi");
    blue_range_estimate(range, sizeof(range), -80.0f, true);
    CHECK(strcmp(range, "2-6mi") == 0, "-80 EXT is 2-6mi");
    /* Boundaries follow the proximity levels exactly. */
    blue_range_estimate(range, sizeof(range), -44.0f, false);
    CHECK(strcmp(range, "<100ft") == 0, "-44 INT <100ft");
    blue_range_estimate(range, sizeof(range), -44.0f, true);
    CHECK(strcmp(range, "<300ft") == 0, "-44 EXT <300ft");
    blue_range_estimate(range, sizeof(range), -45.0f, false);
    CHECK(strcmp(range, "100-500ft") == 0, "-45 INT 100-500ft");
    blue_range_estimate(range, sizeof(range), -45.0f, true);
    CHECK(strcmp(range, "300ft-0.3mi") == 0, "-45 EXT 300ft-0.3mi");
    blue_range_estimate(range, sizeof(range), -60.0f, false);
    CHECK(strcmp(range, "100-500ft") == 0, "-60 INT 100-500ft");
    blue_range_estimate(range, sizeof(range), -61.0f, false);
    CHECK(strcmp(range, "500ft-0.6mi") == 0, "-61 INT 500ft-0.6mi");
    blue_range_estimate(range, sizeof(range), -61.0f, true);
    CHECK(strcmp(range, "0.3-2mi") == 0, "-61 EXT 0.3-2mi");
    blue_range_estimate(range, sizeof(range), -75.0f, false);
    CHECK(strcmp(range, "500ft-0.6mi") == 0, "-75 INT 500ft-0.6mi");
    blue_range_estimate(range, sizeof(range), -76.0f, false);
    CHECK(strcmp(range, "0.6-3mi") == 0, "-76 INT 0.6-3mi");
    blue_range_estimate(range, sizeof(range), -90.0f, false);
    CHECK(strcmp(range, "0.6-3mi") == 0, "-90 INT 0.6-3mi");
    blue_range_estimate(range, sizeof(range), -91.0f, false);
    CHECK(strcmp(range, "3+mi") == 0, "-91 INT 3+mi");
    blue_range_estimate(range, sizeof(range), -91.0f, true);
    CHECK(strcmp(range, "6+mi") == 0, "-91 EXT 6+mi");
    /* EXT is always the farther bracket for the same RSSI, and
     * every string is short enough for the 128 px scan screen
     * (longest is 11 chars: "500ft-0.6mi" / "300ft-0.3mi";
     * the full status line is 25 chars, the same width as
     * v1.1's line that fit on the live photo). */
    {
        const float rssis[] = {-30.0f, -45.0f, -60.0f, -75.0f, -90.0f, -120.0f};
        for(size_t i = 0; i < sizeof(rssis) / sizeof(rssis[0]); i++) {
            char in[16], ex[16];
            blue_range_estimate(in, sizeof(in), rssis[i], false);
            blue_range_estimate(ex, sizeof(ex), rssis[i], true);
            CHECK(strcmp(in, ex) != 0, "EXT bracket differs from INT");
            CHECK(strlen(in) <= 11, "INT range string fits screen");
            CHECK(strlen(ex) <= 11, "EXT range string fits screen");
            CHECK(strstr(in, "m") == NULL || strstr(in, "mi") != NULL, "INT has no metres");
            CHECK(strstr(ex, "m") == NULL || strstr(ex, "mi") != NULL, "EXT has no metres");
        }
    }
    /* NULL / zero-size destination must not crash. */
    blue_range_estimate(NULL, 0, -80.0f, false);
    blue_range_estimate(range, 0, -80.0f, false);

    /* Bar mapping. */
    CHECK(blue_rssi_to_bar(-120.0f, 122) == 0, "bar empty below floor");
    CHECK(blue_rssi_to_bar(-100.0f, 122) == 0, "bar empty at floor");
    CHECK(blue_rssi_to_bar(-30.0f, 122) == 122, "bar full at ceiling");
    CHECK(blue_rssi_to_bar(-20.0f, 122) == 122, "bar full above ceiling");
    uint8_t mid = blue_rssi_to_bar(-65.0f, 122);
    CHECK(mid == 61, "bar half at -65 dBm");

    /* Formatting (no %f — integer math only). */
    char buf[32];
    blue_fmt_freq(buf, sizeof(buf), 385125000u);
    CHECK(strcmp(buf, "385.125 MHz") == 0, "fmt 385.125");
    blue_fmt_freq(buf, sizeof(buf), 315000000u);
    CHECK(strcmp(buf, "315.000 MHz") == 0, "fmt 315.000");
    blue_fmt_freq(buf, sizeof(buf), 433920000u);
    CHECK(strcmp(buf, "433.920 MHz") == 0, "fmt 433.920");
    blue_fmt_rssi(buf, sizeof(buf), -72.4f);
    CHECK(strcmp(buf, "-72 dBm") == 0, "fmt -72 dBm");
    blue_fmt_rssi(buf, sizeof(buf), -45.0f);
    CHECK(strcmp(buf, "-45 dBm") == 0, "fmt -45 dBm");

    /* Step list, all bands, UHF on, no filter: 517 + 351 UHF = 868
     * (v1.5: 450-512 split into 450-470 + 470-520, +40 steps). */
    uint32_t steps[BLUE_MAX_STEPS];
    size_t skipped = 0;
    size_t n =
        blue_build_steps(GovGroupAll, true, steps, BLUE_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 868, "all-bands step count 868 (517 + 351 UHF)");
    CHECK(skipped == 0, "no skips with accept-all");
    CHECK(steps[0] == 315000000u, "first step 315 MHz");
    CHECK(steps[n - 1] == 928000000u, "last step 928 MHz");
    for(size_t i = 1; i < n; i++) {
        CHECK(steps[i] > steps[i - 1], "steps ascending");
    }

    /* UHF toggle OFF: the 450-520 steps drop out of ALL and PUBSAFE. */
    n = blue_build_steps(GovGroupAll, false, steps, BLUE_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 517, "all-bands UHF off 517 steps");
    for(size_t i = 0; i < n; i++) {
        CHECK(steps[i] < 450000000u || steps[i] > 520000000u, "no UHF step when off");
    }
    n = blue_build_steps(GovGroupPubSafe, true, steps, BLUE_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 564, "pubsafe UHF on 564 steps (213 + 351)");
    n = blue_build_steps(GovGroupPubSafe, false, steps, BLUE_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 213, "pubsafe UHF off 213 steps");

    /* Group filters. */
    n = blue_build_steps(GovGroupFed, true, steps, BLUE_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 171, "fed group 171 steps (101 + 70)");
    n = blue_build_steps(GovGroupIsm, true, steps, BLUE_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 133, "ism group 133 steps (2 spots + 131)");
    CHECK(steps[0] == 315000000u, "ism first step 315");
    CHECK(steps[1] == 433920000u, "ism second step 433.92");

    /* Region-lock simulation: reject below 387 MHz (stock firmware
     * refuses 380-386). 380-386.8 is 35 steps of the 380-400 band,
     * plus the 315 MHz spot also falls below 387. */
    n = blue_build_steps(GovGroupAll, true, steps, BLUE_MAX_STEPS, reject_below_387, NULL, &skipped);
    CHECK(n == 868 - 36, "region lock drops 36 steps");
    CHECK(skipped == 36, "36 skipped reported");
    CHECK(steps[0] == 387000000u, "first step after lock is 387 MHz");

    /* Stock HAL simulation (v1.5): 492 steps pass, 376 skipped —
     * including every one of the 251 470-520 steps. This is why
     * 470-520 looked missing on stock firmware. */
    n = blue_build_steps(GovGroupAll, true, steps, BLUE_MAX_STEPS, stock_hal, NULL, &skipped);
    CHECK(n == 492, "stock HAL: 492 steps pass");
    CHECK(skipped == 376, "stock HAL: 376 skipped");
    for(size_t i = 0; i < n; i++) {
        CHECK(
            steps[i] < 470000000u || steps[i] > 520000000u, "no 470-520 step survives stock HAL");
    }

    /* NULL predicate = accept everything. */
    n = blue_build_steps(GovGroupAll, true, steps, BLUE_MAX_STEPS, NULL, NULL, &skipped);
    CHECK(n == 868, "NULL predicate accepts all");

    /* Hop mode: shuffle visits every step exactly once, in a
     * different order than sequential, deterministically per seed. */
    uint32_t seq[BLUE_MAX_STEPS];
    uint32_t hop1[BLUE_MAX_STEPS];
    uint32_t hop2[BLUE_MAX_STEPS];
    size_t hn = blue_build_steps(GovGroupAll, true, seq, BLUE_MAX_STEPS, accept_all, NULL, &skipped);
    memcpy(hop1, seq, hn * sizeof(uint32_t));
    memcpy(hop2, seq, hn * sizeof(uint32_t));
    blue_shuffle_steps(hop1, hn, 12345u);
    blue_shuffle_steps(hop2, hn, 12345u);
    CHECK(memcmp(hop1, hop2, hn * sizeof(uint32_t)) == 0, "same seed, same hop order");
    CHECK(memcmp(hop1, seq, hn * sizeof(uint32_t)) != 0, "hop order differs from sweep");
    /* Same multiset: sort a copy and compare against sequential. */
    uint32_t sorted[BLUE_MAX_STEPS];
    memcpy(sorted, hop1, hn * sizeof(uint32_t));
    qsort(sorted, hn, sizeof(uint32_t), cmp_u32);
    CHECK(memcmp(sorted, seq, hn * sizeof(uint32_t)) == 0, "hop is a permutation of sweep");
    blue_shuffle_steps(hop2, hn, 999u);
    CHECK(memcmp(hop1, hop2, hn * sizeof(uint32_t)) != 0, "different seed, different order");
    /* Edge cases: NULL/0 steps and seed 0 must not crash, and a
     * seed-0 shuffle is still a permutation. */
    blue_shuffle_steps(NULL, 0, 1u);
    uint32_t one = seq[0];
    blue_shuffle_steps(&one, 1, 0u);
    CHECK(one == seq[0], "single-step shuffle leaves the step alone");
    memcpy(hop2, seq, hn * sizeof(uint32_t));
    blue_shuffle_steps(hop2, hn, 0u);
    memcpy(sorted, hop2, hn * sizeof(uint32_t));
    qsort(sorted, hn, sizeof(uint32_t), cmp_u32);
    CHECK(memcmp(sorted, seq, hn * sizeof(uint32_t)) == 0, "seed-0 shuffle is a permutation");

    /* --- Manual tune helpers (v1.3) --- */

    /* Step sizes and labels. */
    CHECK(blue_tune_step_hz(0) == 10000u, "tune step 0 is 10 kHz");
    CHECK(blue_tune_step_hz(1) == 100000u, "tune step 1 is 100 kHz");
    CHECK(blue_tune_step_hz(2) == 1000000u, "tune step 2 is 1 MHz");
    CHECK(blue_tune_step_hz(3) == 10000000u, "tune step 3 is 10 MHz");
    CHECK(blue_tune_step_hz(99) == 100000u, "tune step out of range defaults 100 kHz");
    CHECK(strcmp(blue_tune_step_label(0), "10 kHz") == 0, "tune label 10 kHz");
    CHECK(strcmp(blue_tune_step_label(1), "100 kHz") == 0, "tune label 100 kHz");
    CHECK(strcmp(blue_tune_step_label(2), "1 MHz") == 0, "tune label 1 MHz");
    CHECK(strcmp(blue_tune_step_label(3), "10 MHz") == 0, "tune label 10 MHz");
    CHECK(strcmp(blue_tune_step_label(99), "100 kHz") == 0, "tune label out of range");

    /* Step-size cycling wraps around the 4 sizes. */
    CHECK(blue_tune_step_cycle(0, 1) == 1, "cycle 10k -> 100k");
    CHECK(blue_tune_step_cycle(1, 1) == 2, "cycle 100k -> 1M");
    CHECK(blue_tune_step_cycle(2, 1) == 3, "cycle 1M -> 10M");
    CHECK(blue_tune_step_cycle(3, 1) == 0, "cycle 10M wraps to 10k");
    CHECK(blue_tune_step_cycle(0, -1) == 3, "cycle 10k back wraps to 10M");
    CHECK(blue_tune_step_cycle(3, -1) == 2, "cycle 10M -> 1M");
    CHECK(blue_tune_step_cycle(1, 0) == 1, "cycle no direction keeps size");
    CHECK(blue_tune_step_cycle(99, 1) == 2, "cycle stale index normalises first");

    /* Stepping up / down by one step. */
    CHECK(blue_tune_step_freq(433920000u, 100000u, 1) == 434020000u, "tune up 100 kHz from 433.92");
    CHECK(
        blue_tune_step_freq(433920000u, 100000u, -1) == 433820000u,
        "tune down 100 kHz from 433.92");
    CHECK(
        blue_tune_step_freq(413099000u, 10000u, 1) == 413109000u,
        "tune up 10 kHz from 413.099 (live photo freq)");
    CHECK(blue_tune_step_freq(400000000u, 10000000u, 1) == 410000000u, "tune up 10 MHz from 400");
    CHECK(blue_tune_step_freq(433920000u, 100000u, 0) == 433920000u, "tune no direction");

    /* Clamping at the band edges — never wraps around. */
    CHECK(
        blue_tune_step_freq(928000000u, 100000u, 1) == 928000000u,
        "tune up at 928 MHz stays at 928");
    CHECK(
        blue_tune_step_freq(927000000u, 10000000u, 1) == 928000000u,
        "tune up past 928 clamps to 928");
    CHECK(
        blue_tune_step_freq(300000000u, 100000u, -1) == 300000000u,
        "tune down at 300 MHz stays at 300");
    CHECK(
        blue_tune_step_freq(305000000u, 10000000u, -1) == 300000000u,
        "tune down past 300 clamps to 300");
    CHECK(
        blue_tune_step_freq(928000000u, 10000000u, -1) == 918000000u,
        "tune down 10 MHz from top edge");
    CHECK(
        blue_tune_step_freq(300000000u, 10000000u, 1) == 310000000u,
        "tune up 10 MHz from bottom edge");
    /* Out-of-range inputs step from the nearest edge. */
    CHECK(
        blue_tune_step_freq(200000000u, 100000u, -1) == 300000000u,
        "tune down from below range clamps to 300");
    CHECK(
        blue_tune_step_freq(2400000000u, 100000u, 1) == 928000000u,
        "tune up from above range clamps to 928");
    /* Default tune frequency is in range. */
    CHECK(
        BLUE_TUNE_DEFAULT_HZ >= BLUE_TUNE_MIN_HZ && BLUE_TUNE_DEFAULT_HZ <= BLUE_TUNE_MAX_HZ,
        "tune default 433.92 MHz in range");
    CHECK(BLUE_TUNE_MIN_HZ == 300000000u, "tune min 300 MHz");
    CHECK(BLUE_TUNE_MAX_HZ == 928000000u, "tune max 928 MHz");

    if(failures == 0) {
        printf("All BlueScan logic tests passed.\n");
        return 0;
    }
    printf("%d test(s) FAILED.\n", failures);
    return 1;
}
