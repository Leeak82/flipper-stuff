/*
 * host_test.c — host tests for freq_id_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I. -o /tmp/freq_id_logic_test tests/host_test.c freq_id_logic.c
 *   /tmp/freq_id_logic_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freq_id_logic.h"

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

/* Stock firmware HAL ranges: 300-348 / 387-464 / 779-928 MHz.
 * Everything in 464-779 MHz — including all of 470-520 — is refused. */
static bool stock_hal(uint32_t freq_hz, void* ctx) {
    (void)ctx;
    return (freq_hz >= 300000000u && freq_hz <= 348000000u) ||
           (freq_hz >= 387000000u && freq_hz <= 464000000u) ||
           (freq_hz >= 779000000u && freq_hz <= 928000000u);
}

static void feed(FreqAnalyzer* a, int present_ticks, int absent_ticks, float rssi) {
    for(int i = 0; i < present_ticks; i++)
        freq_analyzer_sample(a, rssi, -85.0f);
    for(int i = 0; i < absent_ticks; i++)
        freq_analyzer_sample(a, -110.0f, -85.0f);
}

int main(void) {
    /* Bands: 10, ascending (v1.2: 450-512 split into 450-470 +
     * 470-520, so 513-520 is covered). */
    size_t count = 0;
    const FreqBand* bands = freq_bands(&count);
    CHECK(count == 10, "10 bands");
    CHECK(freq_band_for_freq(515000000u) != NULL, "515 in 470-520 band");
    CHECK(strcmp(freq_band_for_freq(515000000u)->short_name, "UHF 470") == 0, "515 band name");
    CHECK(freq_band_for_freq(520000000u) != NULL, "520 top edge in band");
    CHECK(freq_band_for_freq(469800000u) != NULL, "469.8 in 450-470 band");
    CHECK(strcmp(freq_band_for_freq(469800000u)->short_name, "UHF 450") == 0, "469.8 band name");
    for(size_t i = 1; i < count; i++)
        CHECK(bands[i].start_hz > bands[i - 1].start_hz, "bands ascending");
    CHECK(freq_band_for_freq(315000000u) != NULL, "315 in a band");
    CHECK(freq_band_for_freq(600000000u) == NULL, "600 gap NULL");
    CHECK(freq_band_for_freq(2400000000u) == NULL, "2.4 GHz NULL");

    /* Levels / beeps / bar / formatting. */
    CHECK(freq_proximity_level(-80.0f) == FreqLevelSignal, "-80 signal");
    CHECK(freq_proximity_level(-70.0f) == FreqLevelWarm, "-70 warm");
    CHECK(freq_proximity_level(-44.0f) == FreqLevelVeryClose, "-44 very close");
    CHECK(freq_beep_interval_ms(FreqLevelHot) == 250, "hot beep 250");
    CHECK(freq_beep_interval_ms(FreqLevelCold) == 0, "cold silent");
    /* v1.1: beep menu label reads the muted flag. */
    CHECK(strcmp(freq_beep_label(false), "ON") == 0, "beep label ON");
    CHECK(strcmp(freq_beep_label(true), "OFF") == 0, "beep label OFF");
    CHECK(freq_rssi_to_bar(-65.0f, 122) == 61, "bar half at -65");
    char buf[32];
    freq_fmt_freq(buf, sizeof(buf), 433920000u);
    CHECK(strcmp(buf, "433.920 MHz") == 0, "fmt 433.920");
    freq_fmt_rssi(buf, sizeof(buf), -72.4f);
    CHECK(strcmp(buf, "-72 dBm") == 0, "fmt -72");

    /* Step list: 868 all-bands, 517 UHF off. */
    uint32_t steps[FREQ_MAX_STEPS];
    size_t skipped = 0;
    size_t n =
        freq_build_steps(FreqGroupAll, true, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 868, "868 steps all bands (828 + 40 for 513-520)");
    CHECK(steps[0] == 315000000u && steps[n - 1] == 928000000u, "first/last step");
    n = freq_build_steps(FreqGroupAll, false, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 517, "517 steps UHF off");

    /* Tune helpers. */
    CHECK(freq_tune_step_hz(1) == 100000u, "tune 100 kHz");
    CHECK(freq_tune_step_freq(928000000u, 100000u, 1) == 928000000u, "tune clamps top");
    CHECK(freq_tune_step_freq(300000000u, 100000u, -1) == 300000000u, "tune clamps bottom");
    CHECK(freq_tune_step_cycle(3, 1) == 0, "tune cycle wraps");

    /* Duty cycle. */
    CHECK(freq_duty_cycle(0, 0) == 0, "duty 0/0");
    CHECK(freq_duty_cycle(500, 1000) == 50, "duty 50%");
    CHECK(freq_duty_cycle(1000, 1000) == 100, "duty 100%");
    CHECK(freq_duty_cycle(2000, 1000) == 100, "duty clamps 100");

    /* Pattern classification. */
    CHECK(freq_classify_pattern(0, 1000, 0) == FreqPatternNone, "pattern none");
    CHECK(freq_classify_pattern(300, 3000, 1) == FreqPatternBurst, "300ms burst");
    CHECK(freq_classify_pattern(499, 5000, 1) == FreqPatternBurst, "499ms burst");
    CHECK(freq_classify_pattern(300, 3000, 3) == FreqPatternIntermittent, "3 bursts intermittent");
    CHECK(freq_classify_pattern(3000, 3000, 1) == FreqPatternContinuous, "3s steady continuous");
    CHECK(freq_classify_pattern(2000, 2000, 1) == FreqPatternContinuous, "2s continuous boundary");
    CHECK(freq_classify_pattern(1500, 5000, 1) == FreqPatternBurst, "1.5s low-duty burst");
    CHECK(strcmp(freq_pattern_label(FreqPatternBurst), "BURST") == 0, "burst label");
    CHECK(strcmp(freq_pattern_label(FreqPatternContinuous), "CONTIN") == 0, "continuous label");
    CHECK(
        strcmp(freq_pattern_label(FreqPatternIntermittent), "INTERMIT") == 0,
        "intermittent label");

    /* Bandwidth estimate: neighbours within 6 dB = wide. */
    CHECK(
        freq_bandwidth_estimate(-70.0f, -120.0f, -120.0f, -120.0f, -120.0f) == 0, "bw 0 no probe");
    CHECK(
        freq_bandwidth_estimate(-70.0f, -110.0f, -110.0f, -110.0f, -110.0f) == 50, "bw 50 narrow");
    CHECK(
        freq_bandwidth_estimate(-70.0f, -72.0f, -110.0f, -110.0f, -110.0f) == 200,
        "bw 200 one side 100k");
    CHECK(
        freq_bandwidth_estimate(-70.0f, -110.0f, -110.0f, -71.0f, -110.0f) == 400,
        "bw 400 one side 200k");
    CHECK(
        freq_bandwidth_estimate(-70.0f, -75.0f, -75.0f, -75.0f, -75.0f) == 400,
        "bw 400 both wide");
    /* Exactly 6 dB down is NOT within 6 dB (strict > centre-6). */
    CHECK(
        freq_bandwidth_estimate(-70.0f, -76.0f, -110.0f, -110.0f, -110.0f) == 50,
        "bw -76 is narrow");

    /* Stability labels. */
    CHECK(strcmp(freq_stability_label(2.0f), "STEADY") == 0, "steady <=3dB");
    CHECK(strcmp(freq_stability_label(3.0f), "STEADY") == 0, "steady boundary 3dB");
    CHECK(strcmp(freq_stability_label(7.0f), "VARIES") == 0, "varies 7dB");
    CHECK(strcmp(freq_stability_label(20.0f), "UNSTABLE") == 0, "unstable 20dB");

    /* Analyzer: feed samples, check totals. */
    FreqAnalyzer a;
    freq_analyzer_init(&a);
    CHECK(a.peak_rssi == -120.0f, "analyzer init peak -120");
    CHECK(freq_analyzer_pattern(&a) == FreqPatternNone, "analyzer init none");
    feed(&a, 10, 0, -70.0f); /* 300 ms present */
    CHECK(a.present_ms == 300, "analyzer 300ms present");
    CHECK(a.burst_count == 1, "analyzer 1 burst");
    CHECK(freq_analyzer_pattern(&a) == FreqPatternBurst, "analyzer burst");
    CHECK(freq_analyzer_duty(&a) == 100, "analyzer duty 100 while only present");
    feed(&a, 0, 90, -110.0f); /* 2.7 s absent */
    CHECK(a.window_ms == 3000, "analyzer window 3s");
    CHECK(freq_analyzer_duty(&a) == 10, "analyzer duty 10%");
    CHECK(freq_analyzer_pattern(&a) == FreqPatternBurst, "analyzer still burst after gap");
    feed(&a, 10, 0, -65.0f); /* second burst */
    CHECK(a.burst_count == 2, "analyzer 2 bursts");
    CHECK(freq_analyzer_pattern(&a) == FreqPatternIntermittent, "analyzer intermittent");
    CHECK(a.peak_rssi == -65.0f, "analyzer peak -65");
    CHECK(freq_analyzer_spread(&a) == 5.0f, "analyzer spread 5dB");
    /* Continuous: fresh analyzer, 70 ticks present = 2.1 s. */
    FreqAnalyzer b;
    freq_analyzer_init(&b);
    feed(&b, 70, 0, -55.0f);
    CHECK(freq_analyzer_pattern(&b) == FreqPatternContinuous, "analyzer continuous 2.1s");
    CHECK(freq_analyzer_duty(&b) == 100, "analyzer continuous duty 100");
    /* Bandwidth via analyzer: no probe yet = 0. */
    CHECK(freq_analyzer_bandwidth(&b) == 0, "analyzer bw 0 before probe");
    b.rssi_m100 = -57.0f;
    CHECK(freq_analyzer_bandwidth(&b) == 200, "analyzer bw 200 after probe");

    /* Classifier table — the core mapping. */
    FreqGuess g;
    g = freq_classify(315000000u, FreqPatternBurst, 300, 10, 50, -55.0f);
    CHECK(strstr(g.type, "key fob") != NULL, "315 burst = key fob");
    CHECK(g.confidence == FreqConfMed, "315 burst strong = MED");
    g = freq_classify(315000000u, FreqPatternBurst, 300, 10, 50, -80.0f);
    CHECK(g.confidence == FreqConfLow, "315 burst weak = LOW");
    g = freq_classify(315000000u, FreqPatternIntermittent, 900, 30, 50, -60.0f);
    CHECK(strstr(g.type, "TPMS") != NULL, "315 intermittent = TPMS");
    g = freq_classify(433920000u, FreqPatternBurst, 300, 10, 50, -55.0f);
    CHECK(strstr(g.type, "Garage remote") != NULL, "433 burst = garage remote");
    g = freq_classify(433920000u, FreqPatternIntermittent, 900, 30, 50, -60.0f);
    CHECK(strstr(g.type, "Weather station") != NULL, "433 intermittent = weather");
    g = freq_classify(390000000u, FreqPatternContinuous, 3000, 100, 200, -55.0f);
    CHECK(strstr(g.type, "Public safety") != NULL, "390 continuous = pubsafe");
    CHECK(g.confidence == FreqConfHigh, "390 continuous strong = HIGH");
    g = freq_classify(390000000u, FreqPatternContinuous, 3000, 100, 200, -75.0f);
    CHECK(g.confidence == FreqConfMed, "390 continuous weaker = MED");
    g = freq_classify(860000000u, FreqPatternBurst, 300, 10, 50, -55.0f);
    CHECK(
        strstr(g.type, "UHF") != NULL || strstr(g.type, "public safety") != NULL,
        "860 burst = UHF/pubsafe");
    /* 470-520 T-band classifier (v1.2): continuous = T-band radio,
     * capped at MED even when strong — never HIGH on freq alone;
     * intermittent / burst = UHF sensor / GMRS-type device. */
    g = freq_classify(480000000u, FreqPatternContinuous, 3000, 100, 200, -55.0f);
    CHECK(strstr(g.type, "T-band") != NULL, "480 continuous = T-band radio");
    CHECK(g.confidence == FreqConfMed, "480 continuous strong = MED, never HIGH");
    g = freq_classify(515000000u, FreqPatternContinuous, 3000, 100, 200, -55.0f);
    CHECK(strstr(g.type, "T-band") != NULL, "515 continuous = T-band radio");
    CHECK(g.confidence == FreqConfMed, "515 continuous strong = MED");
    g = freq_classify(480000000u, FreqPatternIntermittent, 900, 30, 50, -60.0f);
    CHECK(strstr(g.type, "GMRS") != NULL, "480 intermittent = GMRS-type");
    g = freq_classify(480000000u, FreqPatternBurst, 300, 10, 50, -55.0f);
    CHECK(strstr(g.type, "GMRS") != NULL, "480 burst = GMRS-type");
    CHECK(g.confidence == FreqConfLow, "480 burst = LOW");
    g = freq_classify(460000000u, FreqPatternContinuous, 3000, 100, 200, -55.0f);
    CHECK(strstr(g.type, "Public safety") != NULL, "460 continuous still pubsafe");
    CHECK(g.confidence == FreqConfHigh, "460 continuous strong = HIGH (not T-band)");
    g = freq_classify(915000000u, FreqPatternIntermittent, 900, 30, 50, -60.0f);
    CHECK(strstr(g.type, "LoRa") != NULL, "915 intermittent = LoRa");
    g = freq_classify(868000000u, FreqPatternBurst, 300, 10, 50, -60.0f);
    CHECK(strstr(g.type, "LoRa") != NULL, "868 burst = ISM LoRa (not trunk)");
    g = freq_classify(600000000u, FreqPatternBurst, 300, 10, 50, -55.0f);
    CHECK(strcmp(g.type, "Unknown device") == 0, "600 MHz gap = unknown");
    g = freq_classify(315000000u, FreqPatternBurst, 300, 10, 50, -95.0f);
    CHECK(strcmp(g.type, "Unknown device") == 0, "weak -95 = unknown");
    CHECK(g.confidence == FreqConfLow, "weak = LOW");
    g = freq_classify(433920000u, FreqPatternNone, 0, 0, 0, -120.0f);
    CHECK(strcmp(g.type, "Unknown device") == 0, "nothing seen = unknown");
    /* Short labels fit the 128 px screen (FontPrimary ~7 px/char,
     * so keep them <= 14 chars). */
    const uint32_t freqs[] = {
        315000000u, 433920000u, 390000000u, 480000000u, 860000000u, 915000000u, 600000000u};
    const FreqPattern pats[] = {FreqPatternBurst, FreqPatternIntermittent, FreqPatternContinuous};
    for(size_t i = 0; i < sizeof(freqs) / sizeof(freqs[0]); i++) {
        for(size_t j = 0; j < sizeof(pats) / sizeof(pats[0]); j++) {
            g = freq_classify(freqs[i], pats[j], 1000, 50, 100, -60.0f);
            CHECK(strlen(g.short_type) <= 14, "short label fits screen");
            CHECK(g.type != NULL && g.reason != NULL, "guess has type + reason");
        }
    }
    CHECK(strcmp(freq_conf_label(FreqConfLow), "LOW") == 0, "conf LOW label");
    CHECK(strcmp(freq_conf_label(FreqConfHigh), "HIGH") == 0, "conf HIGH label");

    /* --- Scan range selection --- */
    CHECK(freq_preset_mask(FreqGroupAll) == 0x1FFu, "preset ALL mask");
    CHECK(freq_preset_mask(FreqGroupFed) == 0x06u, "preset FED mask");
    CHECK(freq_preset_mask(FreqGroupPubSafe) == 0xF0u, "preset PUBSAFE mask");
    CHECK(freq_preset_mask(FreqGroupIsm) == 0x109u, "preset ISM mask");
    CHECK(strcmp(freq_range_toggle_label(0), "315 MHz") == 0, "toggle 0 is 315");
    CHECK(strcmp(freq_range_toggle_label(4), "450-470 MHz") == 0, "toggle 4 is 450-470");
    CHECK(strcmp(freq_range_toggle_label(5), "470-520 MHz") == 0, "toggle 5 is 470-520");
    CHECK(strcmp(freq_range_toggle_label(6), "700 MHz") == 0, "toggle 6 is 700");
    CHECK(strcmp(freq_range_toggle_label(8), "902-928 MHz") == 0, "toggle 8 is 902-928");
    CHECK(strcmp(freq_range_toggle_label(99), "?") == 0, "toggle out of range");

    FreqRangeSel sel;
    freq_range_sel_init(&sel);
    CHECK(sel.band_mask == 0x1FFu, "sel init ALL");
    CHECK(!sel.custom_enabled, "sel init custom off");
    CHECK(
        sel.custom_start_hz == 400000000u && sel.custom_end_hz == 420000000u,
        "sel init custom 400-420");
    CHECK(freq_range_enabled_count(&sel) == 9, "sel init 9 toggles on");
    freq_range_summary(buf, sizeof(buf), &sel);
    CHECK(strcmp(buf, "ALL") == 0, "summary ALL");

    /* Preset sweeps match the old group step counts. */
    sel.band_mask = freq_preset_mask(FreqGroupFed);
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 171, "FED preset 171 steps");
    sel.band_mask = freq_preset_mask(FreqGroupPubSafe);
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 564, "PUBSAFE preset 564 steps (524 + 40 for 513-520)");
    sel.band_mask = freq_preset_mask(FreqGroupIsm);
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 133, "ISM preset 133 steps");
    freq_range_summary(buf, sizeof(buf), &sel);
    CHECK(strcmp(buf, "ISM") == 0, "summary ISM");

    /* Single toggle: 315 only = 1 step; 700 toggle = both 700 bands. */
    sel.band_mask = 0x01u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 1 && steps[0] == 315000000u, "315 only 1 step");
    freq_range_summary(buf, sizeof(buf), &sel);
    CHECK(strcmp(buf, "1 bands") == 0, "summary 1 bands");
    sel.band_mask = 0x40u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 122, "700 toggle covers both 700 bands (61+61)");
    for(size_t i = 0; i < n; i++) {
        CHECK(
            (steps[i] >= 764000000u && steps[i] <= 776000000u) ||
                (steps[i] >= 794000000u && steps[i] <= 806000000u),
            "700 toggle only emits 700 freqs");
    }
    /* 470-520 toggle on its own: 251 steps, 470.0-520.0, and
     * nothing outside that range. 450-470 on its own: 100 steps. */
    sel.band_mask = 0x20u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 251, "470-520 toggle = 251 steps");
    CHECK(steps[0] == 470000000u && steps[n - 1] == 520000000u, "470-520 first/last");
    for(size_t i = 0; i < n; i++)
        CHECK(
            steps[i] >= 470000000u && steps[i] <= 520000000u,
            "470-520 toggle only emits 470-520 freqs");
    sel.band_mask = 0x10u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 100, "450-470 toggle = 100 steps");
    CHECK(steps[0] == 450000000u && steps[n - 1] == 469800000u, "450-470 first/last");
    /* Nothing toggled on = nothing swept. */
    sel.band_mask = 0;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 0, "no toggles = 0 steps");
    /* NULL sel / NULL out must not crash. */
    CHECK(
        freq_build_steps_sel(NULL, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped) == 0,
        "NULL sel 0 steps");
    CHECK(freq_range_enabled_count(NULL) == 0, "NULL sel 0 toggles");
    freq_range_summary(buf, sizeof(buf), NULL);
    CHECK(strcmp(buf, "ALL") == 0, "NULL sel summary ALL");

    /* Custom range: 400-420 MHz at 200 kHz = 101 steps. */
    sel.custom_enabled = true;
    sel.custom_start_hz = 400000000u;
    sel.custom_end_hz = 420000000u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 101, "custom 400-420 = 101 steps");
    CHECK(steps[0] == 400000000u && steps[n - 1] == 420000000u, "custom first/last");
    freq_range_summary(buf, sizeof(buf), &sel);
    CHECK(strcmp(buf, "CUSTOM 400-420") == 0, "summary CUSTOM 400-420");
    /* Custom beats the band mask: mask says 315 only, custom
     * still sweeps only the custom range. */
    sel.band_mask = 0x01u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 101 && steps[0] == 400000000u, "custom overrides band mask");
    /* Inverted custom range sweeps nothing. */
    sel.custom_start_hz = 420000000u;
    sel.custom_end_hz = 400000000u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 0, "inverted custom = 0 steps");
    /* Custom range clamps to 300-928 MHz. */
    sel.custom_start_hz = 200000000u;
    sel.custom_end_hz = 950000000u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(
        n > 0 && steps[0] == 300000000u && steps[n - 1] == 928000000u, "custom clamps to 300-928");
    /* Custom with the valid predicate still filters. */
    sel.custom_start_hz = 380000000u;
    sel.custom_end_hz = 390000000u;
    /* reject_below_387 equivalent: reuse accept_all with a local
     * check — count steps >= 387 MHz only (51 steps: 387-390). */
    {
        /* 380-390 at 200 kHz = 51 steps; those below 387 MHz are
         * 35 steps (380.0-386.8), leaving 16 steps 387-390. */
        sel.custom_enabled = true;
        /* Simulate the stock HAL filter with a manual count. */
        size_t total =
            freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
        CHECK(total == 51, "custom 380-390 = 51 steps unfiltered");
        size_t above = 0;
        for(size_t i = 0; i < total; i++)
            if(steps[i] >= 387000000u) above++;
        CHECK(above == 16, "custom 380-390 has 16 steps >= 387 MHz");
    }

    /* Custom 470-520: the steps ARE emitted (251), and the
     * stock-HAL predicate is the only thing that can drop them:
     * with stock_hal every one of the 251 is refused/skipped. */
    sel.custom_enabled = true;
    sel.custom_start_hz = 470000000u;
    sel.custom_end_hz = 520000000u;
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, accept_all, NULL, &skipped);
    CHECK(n == 251 && skipped == 0, "custom 470-520 = 251 steps unfiltered");
    CHECK(steps[0] == 470000000u && steps[n - 1] == 520000000u, "custom 470-520 first/last");
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, stock_hal, NULL, &skipped);
    CHECK(n == 0 && skipped == 251, "custom 470-520: stock HAL refuses all 251");
    /* Full ALL sweep under the stock HAL: 492 steps pass, 376
     * are skipped — including every 470-520 step. */
    sel.custom_enabled = false;
    sel.band_mask = freq_preset_mask(FreqGroupAll);
    n = freq_build_steps_sel(&sel, steps, FREQ_MAX_STEPS, stock_hal, NULL, &skipped);
    CHECK(n == 492 && skipped == 376, "ALL under stock HAL: 492 pass, 376 skipped");
    for(size_t i = 0; i < n; i++)
        CHECK(
            steps[i] < 470000000u || steps[i] > 520000000u, "no 470-520 step survives stock HAL");

    if(failures == 0) {
        printf("All FreqID logic tests passed.\n");
        return 0;
    }
    printf("%d test(s) FAILED.\n", failures);
    return 1;
}
