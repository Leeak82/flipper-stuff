/*
 * freq_id.c — "FreqID" Flipper Zero app (.fap, uFBT).
 *
 * PASSIVE frequency analysis: it sweeps the CC1101 across the
 * sub-GHz bands, reads RSSI over time on each frequency, and
 * shows a LIVE best guess of what kind of device is transmitting
 * — key fob, garage remote, TPMS, weather sensor, public-safety
 * radio, ISM / LoRa — with a confidence and the pattern behind
 * the guess (BURST / INTERMITTENT / CONTINUOUS, duty cycle,
 * bandwidth estimate). Hold on a strong signal (or open Analyze
 * Frequency) and it parks on that frequency and keeps analysing
 * live as more samples arrive.
 *
 * PASSIVE ONLY. Receive / RSSI only. NEVER transmits: no TX call
 * exists anywhere in it, no jamming, no decryption, no decoding
 * of any content. It measures received energy over time only.
 *
 * HONEST LIMITS (also in the README and the About screen):
 *  - A guess is a GUESS. Frequency + RSSI + burst pattern cannot
 *    definitively identify a device: 315 MHz alone is key fobs,
 *    garage remotes, TPMS, alarms and more. The UI says LIKELY,
 *    shows LOW / MED / HIGH confidence, and never states a type
 *    as fact. HIGH is only ever given for a steady carrier on a
 *    public-safety band.
 *  - Stock CC1101 covers ~300-928 MHz. VHF (138-174 MHz) and
 *    2.4 GHz are OUT OF RANGE and are not scanned.
 *  - RSSI is NOT distance, NOT direction, NOT content.
 *  - 200 kHz sweep steps can miss a narrowband signal between
 *    steps. The bandwidth probe samples +/-100 / +/-200 kHz
 *    neighbours once every ~2 s while analysing; BW 0 means the
 *    probe has not run yet, not that the signal is narrow.
 *
 * Built on BlueScan v1.3's proven radio/UI patterns: the v1.1
 * begin() fix (call subghz_devices_begin() and IGNORE its return
 * for the internal CC1101), reset/idle/load OOK 650 kHz preset,
 * per-step idle -> set frequency -> flush RX -> enter RX, stop
 * idle/sleep/end, is_frequency_valid filtering, and the same
 * RADIO BUSY / NO RADIO / NO FREQUENCIES error screens.
 *
 * v1.0 — first release. NOT yet tested on real hardware: run it
 * on the Flipper first, that is the real test.
 *
 * v1.2 — 470-520 MHz fix. 513-520 was in NO band before, so it
 * was never scanned at all, and stock firmware's HAL refuses
 * 464-779 MHz, so 470-512 was refused at runtime too. The old
 * 450-512 band is split into 450-470 + 470-520 (own Scan Ranges
 * toggle, "UHF 470"), the classifier adds a T-band rule (MED
 * max, never HIGH on frequency alone), and the scan screen now
 * shows SKIP n when the HAL refuses steps — on stock firmware
 * 470-520 will show as skipped, on Unleashed it scans.
 *
 * v1.1 — explicit Beep ON/OFF menu item. The beep could already
 * be muted with Long OK in Scan/Analyze; the menu item toggles
 * the SAME `muted` flag, so the two can never disagree. Beep OFF
 * silences every beep in Scan and Analyze, on any level,
 * including auto-hold. Vibration on HOT+ is untouched (the beep
 * gate in freq_beep_and_vibro() only covers the beep). Scan and
 * Analyze screens show MUTE top-right while off. Default is
 * Beep ON.
 */
#include <furi.h>
#include <furi_hal_rtc.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_box.h>
#include <gui/canvas.h>
#include <lib/datetime/datetime.h>
#include <lib/subghz/devices/cc1101_int/cc1101_int_interconnect.h>
#include <lib/subghz/devices/devices.h>
#include <lib/subghz/devices/preset.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <power/power_service/power.h>
#include <storage/storage.h>
#include <string.h>

#include "freq_id_logic.h"

#define TAG                       "FreqID"
#define FREQ_TIMER_MS             30
#define FREQ_LOG_DIR              "/ext/apps_data/freq_id"
#define FREQ_LOG_PATH             "/ext/apps_data/freq_id/hits.log"
#define FREQ_RELOG_TICKS          (60 * 1000 / FREQ_TIMER_MS)
/* Neighbour probe: run once every ~2 s while analysing. */
#define FREQ_PROBE_INTERVAL_TICKS 60

typedef enum {
    FreqViewSplash,
    FreqViewMenu,
    FreqViewScan,
    FreqViewTune,
    FreqViewRanges,
    FreqViewInfo,
} FreqView;

typedef enum {
    FreqRadioOk,
    FreqRadioNoDevice,
    FreqRadioBeginFailed,
    FreqRadioNoFrequencies,
} FreqRadioError;

/* Main-menu item indices — keep in sync with the submenu setup in
 * freq_id_app_alloc(), freq_update_menu_labels() and
 * freq_submenu_callback(). */
#define FREQ_MENU_SCAN   0
#define FREQ_MENU_TUNE   1
#define FREQ_MENU_RANGES 2
#define FREQ_MENU_BEEP   3
#define FREQ_MENU_IDS    4
#define FREQ_MENU_ABOUT  5
#define FREQ_MENU_EXIT   6

/* Scan Ranges view rows. */
#define FREQ_RANGES_ROWS       14 /* preset + 9 toggles + custom + start + end + step */
#define FREQ_RANGES_ROW_PRESET 0
#define FREQ_RANGES_ROW_CUSTOM 10
#define FREQ_RANGES_ROW_START  11
#define FREQ_RANGES_ROW_END    12
#define FREQ_RANGES_ROW_STEP   13

typedef struct {
    uint32_t freq_hz;
    float peak_dbm;
    char time_str[20];
    char type[40];
    char conf[8];
    char pattern[10];
    uint8_t duty_pct;
    uint32_t bw_khz;
    uint32_t burst_ms;
} FreqId;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    TextBox* text_box;
    View* splash_view;
    View* scan_view;
    View* tune_view;
    View* ranges_view;
    FuriTimer* timer;
    NotificationApp* notification;
    Storage* storage;

    int8_t threshold_dbm;
    bool muted;
    bool hold;
    bool radio_on;
    bool radio_ok;
    FreqRadioError radio_error;
    bool antenna_ext;
    bool ext_detected;
    char device_name[16];
    const SubGhzDevice* radio_dev;

    /* User-pickable scan ranges (menu -> Scan Ranges). */
    FreqRangeSel ranges;
    size_t custom_step_idx; /* step size for Custom start/end */

    uint32_t steps[FREQ_MAX_STEPS];
    size_t step_count;
    size_t step_idx;
    size_t skipped;
    uint32_t sweep_count;

    uint32_t cur_freq_hz;
    float cur_rssi;
    float peak_rssi;
    uint32_t hold_freq_hz;
    FreqLevel level;
    FreqLevel prev_level;

    /* Live analysis. While analysing (hold in the sweep, or the
     * Tune/Analyze view) the timer feeds every RSSI sample into
     * the analyser and the guess updates in real time. While
     * sweeping, the guess is only a preliminary frequency-based
     * one at LOW confidence — the pattern is unknown until a
     * hold parks on the frequency. */
    FreqAnalyzer analyzer;
    FreqGuess guess;
    bool analyzing;
    bool id_recorded; /* this analyse episode already logged */
    uint32_t analyze_freq_hz;
    /* Bandwidth neighbour probe state machine (see the timer). */
    uint8_t probe_phase; /* 0 idle, 1..5 probing */
    uint32_t last_probe_tick;

    bool tune_active;
    uint32_t tune_freq_hz;
    uint32_t tune_target_hz;
    size_t tune_step_idx;
    bool tune_locked;
    bool tune_invalid;

    uint32_t tick;
    uint32_t last_beep_tick;
    uint32_t last_vibro_tick;

    FreqId ids[FREQ_MAX_IDS];
    uint8_t id_count;
    uint8_t id_next;
    uint32_t last_id_freq;
    float last_id_peak;
    uint32_t last_id_tick;

    char ids_text[1800];
    FreqView info_return_view;
} FreqIdApp;

typedef struct {
    FreqIdApp* app;
    uint32_t freq_hz;
    float rssi;
    float peak;
    FreqLevel level;
    bool hold;
    bool muted;
    bool radio_ok;
    FreqRadioError radio_error;
    int8_t threshold;
    uint32_t sweeps;
    bool analyzing;
    char guess[16];
    char conf[8];
    char pattern[10];
    uint8_t duty_pct;
    uint32_t bw_khz;
    uint32_t burst_ms;
    char ranges[20];
    size_t skipped; /* steps refused by the firmware HAL (stock
                      * refuses 464-779 MHz, so 470-520 shows
                      * here as skipped on stock) */
} FreqScanModel;

typedef struct {
    FreqIdApp* app;
    uint32_t freq_hz;
    uint32_t target_hz;
    size_t step_idx;
    bool locked;
    bool invalid;
    float rssi;
    float peak;
    FreqLevel level;
    bool muted;
    bool radio_ok;
    FreqRadioError radio_error;
    int8_t threshold;
    char guess[16];
    char conf[8];
    char pattern[10];
    uint8_t duty_pct;
    uint32_t bw_khz;
    uint32_t burst_ms;
} FreqTuneModel;

typedef struct {
    size_t cursor;
    size_t step_idx;
    uint16_t band_mask;
    bool custom_enabled;
    uint32_t custom_start_hz;
    uint32_t custom_end_hz;
    char preset[16];
    size_t skipped; /* steps refused by the HAL on the last sweep */
} FreqRangesModel;

static const NotificationSequence freq_seq_beep = {
    &message_note_c6,
    &message_delay_50,
    &message_sound_off,
    NULL,
};

/* ------------------------------------------------------------------ */
/* Radio helpers (BlueScan v1.1 patterns, renamed)                      */
/* ------------------------------------------------------------------ */

static bool freq_freq_valid(uint32_t freq_hz, void* ctx) {
    FreqIdApp* app = ctx;
    if(app == NULL || app->radio_dev == NULL) return false;
    return subghz_devices_is_frequency_valid(app->radio_dev, freq_hz);
}

static void freq_probe_external(FreqIdApp* app) {
    app->ext_detected = false;
    Power* power = furi_record_open(RECORD_POWER);
    bool was_otg = power_is_otg_enabled(power);
    if(!was_otg) power_enable_otg(power, true);
    const SubGhzDevice* ext = subghz_devices_get_by_name("cc1101_ext");
    if(ext != NULL) {
        app->ext_detected = subghz_devices_is_connect(ext);
    }
    if(!was_otg) power_enable_otg(power, false);
    furi_record_close(RECORD_POWER);
}

static bool freq_radio_start(FreqIdApp* app) {
    app->radio_error = FreqRadioOk;
    app->radio_dev = NULL;
    freq_probe_external(app);
    app->radio_dev = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
    if(app->radio_dev == NULL) {
        FURI_LOG_W(TAG, "No internal CC1101 in device registry");
        app->radio_error = FreqRadioNoDevice;
        return false;
    }
    snprintf(
        app->device_name, sizeof(app->device_name), "%s", subghz_devices_get_name(app->radio_dev));
    const SubGhzDevice* dev = app->radio_dev;
    /* DO NOT treat begin()'s return as a failure for the internal
     * device: its interconnect .begin is NULL, so begin() ALWAYS
     * returns false for it (BlueScan v1.0 bug). Call and ignore. */
    (void)subghz_devices_begin(dev);
    subghz_devices_reset(dev);
    subghz_devices_idle(dev);
    subghz_devices_load_preset(dev, FuriHalSubGhzPresetOok650Async, NULL);
    app->radio_on = true;
    return true;
}

static void freq_radio_stop(FreqIdApp* app) {
    if(app->radio_on && app->radio_dev != NULL) {
        subghz_devices_idle(app->radio_dev);
        subghz_devices_sleep(app->radio_dev);
        subghz_devices_end(app->radio_dev);
        app->radio_on = false;
    }
    app->radio_dev = NULL;
}

static void freq_set_freq(FreqIdApp* app, uint32_t freq_hz) {
    subghz_devices_idle(app->radio_dev);
    uint32_t actual = subghz_devices_set_frequency(app->radio_dev, freq_hz);
    subghz_devices_flush_rx(app->radio_dev);
    subghz_devices_set_rx(app->radio_dev);
    app->cur_freq_hz = actual;
}

static void freq_rebuild_steps(FreqIdApp* app) {
    app->step_count = freq_build_steps_sel(
        &app->ranges, app->steps, FREQ_MAX_STEPS, freq_freq_valid, app, &app->skipped);
    app->step_idx = 0;
    app->sweep_count = 0;
    app->peak_rssi = -120.0f;
    if(app->step_count > 0) {
        freq_set_freq(app, app->steps[0]);
    }
}

static void freq_advance(FreqIdApp* app) {
    if(app->step_count == 0) return;
    app->step_idx++;
    if(app->step_idx >= app->step_count) {
        app->step_idx = 0;
        app->sweep_count++;
        app->peak_rssi = -120.0f;
    }
    freq_set_freq(app, app->steps[app->step_idx]);
}

/* ------------------------------------------------------------------ */
/* Live guess + ID recording + SD log                                  */
/* ------------------------------------------------------------------ */

/* Refresh app->guess from the current state. While analysing, the
 * guess comes from the analyser (pattern, duty, bandwidth, peak);
 * while sweeping, it is only a preliminary frequency-based guess
 * at LOW confidence — the pattern is unknown until a hold. */
static void freq_refresh_guess(FreqIdApp* app) {
    if(app->analyzing) {
        FreqPattern pattern = freq_analyzer_pattern(&app->analyzer);
        app->guess = freq_classify(
            app->analyze_freq_hz,
            pattern,
            app->analyzer.present_ms,
            freq_analyzer_duty(&app->analyzer),
            freq_analyzer_bandwidth(&app->analyzer),
            app->analyzer.peak_rssi);
    } else if(app->cur_rssi >= (float)app->threshold_dbm) {
        app->guess = freq_classify(app->cur_freq_hz, FreqPatternBurst, 0, 0, 0, app->cur_rssi);
        /* A sweeping guess never earns more than LOW: one 30 ms
         * sample says nothing about the burst pattern. */
        if(app->guess.confidence > FreqConfLow) app->guess.confidence = FreqConfLow;
    } else {
        app->guess = freq_classify(app->cur_freq_hz, FreqPatternNone, 0, 0, 0, -120.0f);
    }
}

static void freq_log_id(FreqIdApp* app, uint32_t freq_hz, float peak_dbm) {
    const FreqBand* band = freq_band_for_freq(freq_hz);
    (void)band;
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    FreqPattern pattern = freq_analyzer_pattern(&app->analyzer);

    FreqId* id = &app->ids[app->id_next];
    id->freq_hz = freq_hz;
    id->peak_dbm = peak_dbm;
    snprintf(
        id->time_str,
        sizeof(id->time_str),
        "%02u-%02u %02u:%02u:%02u",
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second);
    snprintf(id->type, sizeof(id->type), "%s", app->guess.type);
    snprintf(id->conf, sizeof(id->conf), "%s", freq_conf_label(app->guess.confidence));
    snprintf(id->pattern, sizeof(id->pattern), "%s", freq_pattern_label(pattern));
    id->duty_pct = freq_analyzer_duty(&app->analyzer);
    id->bw_khz = freq_analyzer_bandwidth(&app->analyzer);
    id->burst_ms = app->analyzer.longest_burst_ms;
    app->id_next = (uint8_t)((app->id_next + 1) % FREQ_MAX_IDS);
    if(app->id_count < FREQ_MAX_IDS) app->id_count++;

    if(app->storage == NULL) return;
    storage_simply_mkdir(app->storage, FREQ_LOG_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, FREQ_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        char freq_buf[24];
        char rssi_buf[16];
        freq_fmt_freq(freq_buf, sizeof(freq_buf), freq_hz);
        freq_fmt_rssi(rssi_buf, sizeof(rssi_buf), peak_dbm);
        char line[192];
        snprintf(
            line,
            sizeof(line),
            "%s, %s, %s, %s, %s, duty %u%%, BW %lu kHz, burst %lu ms, peak %s\n",
            id->time_str,
            freq_buf,
            id->type,
            id->conf,
            id->pattern,
            id->duty_pct,
            (unsigned long)id->bw_khz,
            (unsigned long)id->burst_ms,
            rssi_buf);
        storage_file_write(file, line, strlen(line));
        storage_file_close(file);
    }
    storage_file_free(file);
}

/* Record the current analyse episode once: enough samples, a
 * real guess, and not already recorded for this episode. */
static void freq_maybe_record_id(FreqIdApp* app) {
    if(app->id_recorded) return;
    if(!app->analyzing) return;
    if(app->analyzer.samples < 10) return;
    if(app->analyzer.present_ms == 0) return;
    bool new_freq = (app->analyze_freq_hz != app->last_id_freq);
    bool peak_better = (app->analyzer.peak_rssi >= app->last_id_peak + 3.0f);
    bool stale = (app->tick - app->last_id_tick >= FREQ_RELOG_TICKS);
    if(new_freq || peak_better || stale) {
        freq_log_id(app, app->analyze_freq_hz, app->analyzer.peak_rssi);
        app->last_id_freq = app->analyze_freq_hz;
        app->last_id_peak = app->analyzer.peak_rssi;
        app->last_id_tick = app->tick;
    }
    app->id_recorded = true;
}

static void freq_analyze_start(FreqIdApp* app, uint32_t freq_hz) {
    freq_analyzer_init(&app->analyzer);
    app->analyzing = true;
    app->analyze_freq_hz = freq_hz;
    app->id_recorded = false;
    app->probe_phase = 0;
    app->last_probe_tick = app->tick;
    app->peak_rssi = app->cur_rssi;
    freq_refresh_guess(app);
}

static void freq_analyze_stop(FreqIdApp* app) {
    freq_maybe_record_id(app);
    app->analyzing = false;
    app->probe_phase = 0;
}

/* ------------------------------------------------------------------ */
/* Beeps / vibration + model push                                      */
/* ------------------------------------------------------------------ */

/* Forward declaration: the menu label refresh is defined with the
 * menu code below, but the Scan/Analyze exit callbacks (above it)
 * call it so a Long OK mute shows up on the menu. */
static void freq_update_menu_labels(FreqIdApp* app);

static void freq_beep_and_vibro(FreqIdApp* app) {
    if(app->level >= FreqLevelSignal) {
        uint32_t interval_ms = freq_beep_interval_ms(app->level);
        uint32_t interval_ticks = interval_ms / FREQ_TIMER_MS;
        if(interval_ticks == 0) interval_ticks = 1;
        if(app->tick - app->last_beep_tick >= interval_ticks) {
            app->last_beep_tick = app->tick;
            if(!app->muted) {
                notification_message(app->notification, &freq_seq_beep);
            }
        }
    }
    if(app->level >= FreqLevelHot) {
        if(app->level > app->prev_level) {
            notification_message(app->notification, &sequence_single_vibro);
            app->last_vibro_tick = app->tick;
        } else if(
            app->level == FreqLevelVeryClose &&
            app->tick - app->last_vibro_tick >= (1000 / FREQ_TIMER_MS)) {
            notification_message(app->notification, &sequence_single_vibro);
            app->last_vibro_tick = app->tick;
        }
    }
    app->prev_level = app->level;
}

static void freq_push_model(FreqIdApp* app) {
    with_view_model(
        app->scan_view,
        FreqScanModel * model,
        {
            model->freq_hz = app->cur_freq_hz;
            model->rssi = app->cur_rssi;
            model->peak = app->peak_rssi;
            model->level = app->level;
            model->hold = app->hold;
            model->muted = app->muted;
            model->radio_ok = app->radio_ok;
            model->radio_error = app->radio_error;
            model->threshold = app->threshold_dbm;
            model->sweeps = app->sweep_count;
            model->analyzing = app->analyzing;
            snprintf(model->guess, sizeof(model->guess), "%s", app->guess.short_type);
            snprintf(
                model->conf, sizeof(model->conf), "%s", freq_conf_label(app->guess.confidence));
            if(app->analyzing) {
                snprintf(
                    model->pattern,
                    sizeof(model->pattern),
                    "%s",
                    freq_pattern_label(freq_analyzer_pattern(&app->analyzer)));
                model->duty_pct = freq_analyzer_duty(&app->analyzer);
                model->bw_khz = freq_analyzer_bandwidth(&app->analyzer);
                model->burst_ms = app->analyzer.longest_burst_ms;
            } else {
                snprintf(model->pattern, sizeof(model->pattern), "---");
                model->duty_pct = 0;
                model->bw_khz = 0;
                model->burst_ms = 0;
            }
            freq_range_summary(model->ranges, sizeof(model->ranges), &app->ranges);
            model->skipped = app->skipped;
        },
        true);
}

static void freq_push_tune_model(FreqIdApp* app);

static void freq_push_tune_model_impl(FreqIdApp* app) {
    with_view_model(
        app->tune_view,
        FreqTuneModel * model,
        {
            model->freq_hz = app->tune_freq_hz;
            model->target_hz = app->tune_target_hz;
            model->step_idx = app->tune_step_idx;
            model->locked = app->tune_locked;
            model->invalid = app->tune_invalid;
            model->rssi = app->cur_rssi;
            model->peak = app->peak_rssi;
            model->level = app->level;
            model->muted = app->muted;
            model->radio_ok = app->radio_ok;
            model->radio_error = app->radio_error;
            model->threshold = app->threshold_dbm;
            snprintf(model->guess, sizeof(model->guess), "%s", app->guess.short_type);
            snprintf(
                model->conf, sizeof(model->conf), "%s", freq_conf_label(app->guess.confidence));
            snprintf(
                model->pattern,
                sizeof(model->pattern),
                "%s",
                freq_pattern_label(freq_analyzer_pattern(&app->analyzer)));
            model->duty_pct = freq_analyzer_duty(&app->analyzer);
            model->bw_khz = freq_analyzer_bandwidth(&app->analyzer);
            model->burst_ms = app->analyzer.longest_burst_ms;
        },
        true);
}

/* ------------------------------------------------------------------ */
/* Sweep timer (30 ms): sample RSSI, step, analyse, probe, beep      */
/* ------------------------------------------------------------------ */

/* One step of the neighbour probe. Called with the RSSI that was
 * just read for the frequency set on the previous tick. Returns
 * true while probing (the timer must not feed the analyser or
 * step the sweep on a probe tick). Phase order: set -200, read
 * -200 + set -100, read -100 + set +100, read +100 + set +200,
 * read +200 + back to centre. A neighbour the firmware refuses
 * is recorded as -120 (no signal there) and skipped. */
/* Neighbour slots in probe order: -200, -100, +100, +200 kHz. */
static float* freq_probe_slot(FreqIdApp* app, uint8_t idx) {
    if(idx == 0) return &app->analyzer.rssi_m200;
    if(idx == 1) return &app->analyzer.rssi_m100;
    if(idx == 2) return &app->analyzer.rssi_p100;
    if(idx == 3) return &app->analyzer.rssi_p200;
    return NULL;
}

/* Set the radio to neighbour idx (0..3), or back to centre when
 * idx is 4+. Returns false when there is no neighbour left to
 * probe (radio returned to centre, probe done). Invalid
 * neighbours are recorded as -120 and skipped in the same tick,
 * so the next read always lands on the neighbour just set. */
static bool freq_probe_set_next(FreqIdApp* app, uint8_t from_idx) {
    static const int32_t offsets[4] = {-200000, -100000, 100000, 200000};
    uint32_t centre = app->analyze_freq_hz;
    for(uint8_t i = from_idx; i < 4; i++) {
        int64_t f = (int64_t)centre + offsets[i];
        if(f < (int64_t)FREQ_TUNE_MIN_HZ || f > (int64_t)FREQ_TUNE_MAX_HZ ||
           !freq_freq_valid((uint32_t)f, app)) {
            float* slot = freq_probe_slot(app, i);
            if(slot != NULL) *slot = -120.0f;
            continue;
        }
        freq_set_freq(app, (uint32_t)f);
        /* Read phase for neighbour i is i + 2 (phase 1 = start). */
        app->probe_phase = i + 2;
        return true;
    }
    freq_set_freq(app, centre);
    app->probe_phase = 0;
    app->last_probe_tick = app->tick;
    return false;
}

static bool freq_probe_tick(FreqIdApp* app, float rssi) {
    if(!app->analyzing || app->probe_phase == 0) return false;
    if(app->probe_phase == 1) {
        /* Start: set the first valid neighbour. */
        freq_probe_set_next(app, 0);
        return true;
    }
    /* Read phases 2..5: store this RSSI in the neighbour slot
     * for the frequency set on the previous tick, then move on. */
    uint8_t read_idx = app->probe_phase - 2; /* 0..3 */
    float* slot = freq_probe_slot(app, read_idx);
    if(slot != NULL) *slot = rssi;
    freq_probe_set_next(app, read_idx + 1);
    return true;
}

static void freq_timer_callback(void* context) {
    FreqIdApp* app = context;
    app->tick++;
    if(!app->radio_ok || !app->radio_on) {
        if(app->tune_active) {
            freq_push_tune_model_impl(app);
        } else {
            freq_push_model(app);
        }
        return;
    }

    float rssi = subghz_devices_get_rssi(app->radio_dev);
    app->cur_rssi = rssi;
    app->level = freq_proximity_level(rssi);

    /* Bandwidth probe, while analysing: it owns the radio for a
     * few ticks, so the analyser is not fed on probe ticks. */
    if(app->analyzing && app->probe_phase != 0) {
        freq_probe_tick(app, rssi);
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        freq_refresh_guess(app);
        freq_beep_and_vibro(app);
        if(app->tune_active) {
            freq_push_tune_model_impl(app);
        } else {
            freq_push_model(app);
        }
        return;
    }
    if(app->analyzing && app->tick - app->last_probe_tick >= FREQ_PROBE_INTERVAL_TICKS) {
        app->probe_phase = 1;
        /* The set happens on the next probe tick; feed this
         * sample to the analyser first. */
        freq_analyzer_sample(&app->analyzer, rssi, (float)app->threshold_dbm);
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        freq_refresh_guess(app);
        freq_beep_and_vibro(app);
        if(app->tune_active) {
            freq_push_tune_model_impl(app);
        } else {
            freq_push_model(app);
        }
        return;
    }

    if(app->tune_active) {
        freq_analyzer_sample(&app->analyzer, rssi, (float)app->threshold_dbm);
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        freq_refresh_guess(app);
        freq_beep_and_vibro(app);
        freq_push_tune_model_impl(app);
        return;
    }

    if(app->hold) {
        freq_analyzer_sample(&app->analyzer, rssi, (float)app->threshold_dbm);
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        freq_refresh_guess(app);
    } else {
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        freq_refresh_guess(app);
        if(rssi >= FREQ_HOLD_RSSI_DBM) {
            app->hold = true;
            app->hold_freq_hz = app->cur_freq_hz;
            freq_analyze_start(app, app->cur_freq_hz);
            notification_message(app->notification, &sequence_single_vibro);
            app->last_vibro_tick = app->tick;
        } else {
            freq_advance(app);
        }
    }

    freq_beep_and_vibro(app);
    freq_push_model(app);
}

/* ------------------------------------------------------------------ */
/* Splash view — FreqID / Built by LeeAK907, any key dismisses       */
/* ------------------------------------------------------------------ */

static void freq_splash_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 38, 22, "FreqID");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 22, 38, "Built by LeeAK907");
    canvas_draw_str(canvas, 28, 50, "Passive freq ID");
    canvas_draw_str(canvas, 24, 62, "Any key to start");
}

static bool freq_splash_input(InputEvent* event, void* context) {
    FreqIdApp* app = context;
    if(event->type == InputTypeShort || event->type == InputTypeLong ||
       event->type == InputTypeRepeat) {
        view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewMenu);
        return true;
    }
    return false;
}

static uint32_t freq_splash_previous(void* context) {
    (void)context;
    return FreqViewMenu;
}

/* ------------------------------------------------------------------ */
/* Scan view                                                           */
/* ------------------------------------------------------------------ */

static void freq_scan_draw(Canvas* canvas, void* context) {
    FreqScanModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    if(!model->radio_ok) {
        switch(model->radio_error) {
        case FreqRadioNoDevice:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO RADIO");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "No CC1101 found in");
            canvas_draw_str(canvas, 2, 36, "the radio registry.");
            canvas_draw_str(canvas, 2, 46, "Reboot the Flipper,");
            canvas_draw_str(canvas, 2, 56, "then try again.");
            break;
        case FreqRadioNoFrequencies:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO FREQUENCIES");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "No ranges enabled,");
            canvas_draw_str(canvas, 2, 36, "or region / HAL");
            canvas_draw_str(canvas, 2, 46, "refused every step.");
            canvas_draw_str(canvas, 2, 56, "Check Scan Ranges.");
            break;
        case FreqRadioBeginFailed:
        case FreqRadioOk:
        default:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "RADIO BUSY");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "Another app holds the");
            canvas_draw_str(canvas, 2, 36, "Sub-GHz radio. Back");
            canvas_draw_str(canvas, 2, 46, "out, close SubGHz");
            canvas_draw_str(canvas, 2, 56, "apps, then retry.");
            break;
        }
        canvas_draw_str(canvas, 2, 64, "OK = retry");
        return;
    }

    /* Line 1: frequency + band. */
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    char freq_buf[24];
    freq_fmt_freq(freq_buf, sizeof(freq_buf), model->freq_hz);
    const FreqBand* band = freq_band_for_freq(model->freq_hz);
    snprintf(buf, sizeof(buf), "%s %s", freq_buf, band ? band->short_name : "?");
    canvas_draw_str(canvas, 2, 9, buf);
    canvas_draw_str(canvas, 104, 9, model->muted ? "MUTE" : (model->analyzing ? "ANLZ" : "SCAN"));

    /* Line 2: live device guess, big. "LIKELY" is in the status
     * line below — the guess itself is never stated as fact. */
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 23, model->guess);

    /* Bar: RSSI -100..-30 dBm mapped to 0..122 px. */
    canvas_draw_frame(canvas, 2, 27, 124, 7);
    uint8_t fill = freq_rssi_to_bar(model->rssi, 122);
    if(fill > 0) canvas_draw_box(canvas, 3, 28, fill, 5);

    /* Line 3: RSSI + peak. */
    canvas_set_font(canvas, FontSecondary);
    char rssi_buf[16], peak_buf[16];
    freq_fmt_rssi(rssi_buf, sizeof(rssi_buf), model->rssi);
    freq_fmt_rssi(peak_buf, sizeof(peak_buf), model->peak);
    snprintf(buf, sizeof(buf), "RSSI %s   Pk %s", rssi_buf, peak_buf);
    canvas_draw_str(canvas, 2, 45, buf);

    /* Line 4: pattern + duty + bandwidth + burst time. While
     * sweeping (not analysing) there is no pattern yet. */
    if(model->analyzing) {
        if(model->bw_khz == 0) {
            snprintf(
                buf,
                sizeof(buf),
                "%s %u%% BW -- %lums",
                model->pattern,
                model->duty_pct,
                (unsigned long)model->burst_ms);
        } else {
            snprintf(
                buf,
                sizeof(buf),
                "%s %u%% BW %luk %lums",
                model->pattern,
                model->duty_pct,
                (unsigned long)model->bw_khz,
                (unsigned long)model->burst_ms);
        }
    } else {
        snprintf(buf, sizeof(buf), "Sweeping - hold to ID");
    }
    canvas_draw_str(canvas, 2, 55, buf);

    /* Line 5: confidence + state + active ranges. When the HAL
     * refused steps (stock firmware refuses 464-779 MHz, so
     * 470-520 is skipped on stock), show the skip count
     * instead of the ranges — the missingness must be visible,
     * not silent. */
    if(model->skipped > 0) {
        snprintf(
            buf,
            sizeof(buf),
            "%s %s SKIP %u",
            model->conf,
            model->hold ? "HOLD" : "SWEEP",
            (unsigned)model->skipped);
    } else {
        snprintf(
            buf,
            sizeof(buf),
            "LIKELY %s %s %s",
            model->conf,
            model->hold ? "HOLD" : "SWEEP",
            model->ranges);
    }
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool freq_scan_start(FreqIdApp* app);

static bool freq_scan_input(InputEvent* event, void* context) {
    FreqIdApp* app = context;
    if(!app->radio_ok) {
        bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
        if(press && event->key == InputKeyOk) {
            freq_scan_start(app);
            return true;
        }
        return false;
    }
    if(event->type == InputTypeLong && event->key == InputKeyOk) {
        app->muted = !app->muted;
        return true;
    }
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        if(app->hold) {
            freq_analyze_stop(app);
            app->hold = false;
        } else {
            app->hold = true;
            app->hold_freq_hz = app->cur_freq_hz;
            freq_analyze_start(app, app->cur_freq_hz);
        }
        return true;
    }
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        if(app->hold) {
            freq_analyze_stop(app);
            app->hold = false;
        }
        if(event->key == InputKeyUp) {
            app->threshold_dbm += 5;
        } else {
            app->threshold_dbm -= 5;
        }
        if(app->threshold_dbm > FREQ_THRESHOLD_MAX_DBM)
            app->threshold_dbm = FREQ_THRESHOLD_MAX_DBM;
        if(app->threshold_dbm < FREQ_THRESHOLD_MIN_DBM)
            app->threshold_dbm = FREQ_THRESHOLD_MIN_DBM;
        return true;
    }
    return false;
}

static bool freq_scan_start(FreqIdApp* app) {
    app->hold = false;
    app->analyzing = false;
    app->probe_phase = 0;
    app->level = FreqLevelCold;
    app->prev_level = FreqLevelCold;
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->radio_ok = false;
    for(int attempt = 0; attempt < 2 && !app->radio_ok; attempt++) {
        if(attempt > 0) furi_delay_ms(200);
        if(freq_radio_start(app)) {
            freq_rebuild_steps(app);
            if(app->step_count == 0) {
                app->radio_error = FreqRadioNoFrequencies;
                freq_radio_stop(app);
                app->radio_ok = false;
            } else {
                app->radio_ok = true;
            }
        }
    }
    freq_refresh_guess(app);
    freq_push_model(app);
    if(app->radio_ok) {
        furi_timer_start(app->timer, furi_ms_to_ticks(FREQ_TIMER_MS));
    }
    return app->radio_ok;
}

static void freq_scan_enter(void* context) {
    freq_scan_start((FreqIdApp*)context);
}

static void freq_scan_exit(void* context) {
    FreqIdApp* app = context;
    if(app->hold) freq_analyze_stop(app);
    app->hold = false;
    furi_timer_stop(app->timer);
    freq_radio_stop(app);
    /* Long OK in Scan toggles `muted` — refresh the menu label
     * so it shows the real state when the user lands back on
     * the menu. */
    freq_update_menu_labels(app);
}

static uint32_t freq_scan_previous(void* context) {
    (void)context;
    return FreqViewMenu;
}

/* ------------------------------------------------------------------ */
/* Tune / Analyze view — park on any frequency, analyse live         */
/* ------------------------------------------------------------------ */

static void freq_push_tune_model(FreqIdApp* app) {
    freq_push_tune_model_impl(app);
}

static void freq_tune_set_freq(FreqIdApp* app, uint32_t freq_hz) {
    subghz_devices_idle(app->radio_dev);
    uint32_t actual = subghz_devices_set_frequency(app->radio_dev, freq_hz);
    subghz_devices_flush_rx(app->radio_dev);
    subghz_devices_set_rx(app->radio_dev);
    app->tune_freq_hz = actual;
    app->tune_target_hz = actual;
    app->cur_freq_hz = actual;
    app->peak_rssi = -120.0f;
    /* New frequency = new analyse episode. */
    freq_analyze_start(app, actual);
}

static bool freq_tune_apply(FreqIdApp* app, uint32_t target_hz, int direction) {
    uint32_t target = target_hz;
    if(target < FREQ_TUNE_MIN_HZ) target = FREQ_TUNE_MIN_HZ;
    if(target > FREQ_TUNE_MAX_HZ) target = FREQ_TUNE_MAX_HZ;
    app->tune_target_hz = target;
    if(freq_freq_valid(target, app)) {
        freq_tune_set_freq(app, target);
        app->tune_invalid = false;
        return true;
    }
    int dir = (direction != 0) ? direction : 1;
    uint32_t step = freq_tune_step_hz(app->tune_step_idx);
    int64_t f = (int64_t)target;
    while(true) {
        f += (int64_t)dir * (int64_t)step;
        if(f < (int64_t)FREQ_TUNE_MIN_HZ || f > (int64_t)FREQ_TUNE_MAX_HZ) break;
        if(freq_freq_valid((uint32_t)f, app)) {
            app->tune_invalid = true;
            freq_tune_set_freq(app, (uint32_t)f);
            app->tune_target_hz = target;
            return true;
        }
    }
    app->tune_invalid = true;
    return false;
}

static void freq_tune_resolve_start(FreqIdApp* app, uint32_t start_hz) {
    uint32_t step = freq_tune_step_hz(app->tune_step_idx);
    if(freq_tune_apply(app, start_hz, 1)) return;
    app->tune_target_hz = start_hz;
    int64_t f = (int64_t)start_hz;
    while(true) {
        f -= (int64_t)step;
        if(f < (int64_t)FREQ_TUNE_MIN_HZ) break;
        if(freq_freq_valid((uint32_t)f, app)) {
            app->tune_invalid = true;
            freq_tune_set_freq(app, (uint32_t)f);
            app->tune_target_hz = start_hz;
            return;
        }
    }
    freq_tune_set_freq(app, FREQ_TUNE_DEFAULT_HZ);
    app->tune_invalid = false;
}

static bool freq_tune_start(FreqIdApp* app) {
    app->level = FreqLevelCold;
    app->prev_level = FreqLevelCold;
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->radio_ok = false;
    app->tune_locked = false;
    app->tune_invalid = false;
    for(int attempt = 0; attempt < 2 && !app->radio_ok; attempt++) {
        if(attempt > 0) furi_delay_ms(200);
        if(freq_radio_start(app)) {
            uint32_t start = FREQ_TUNE_DEFAULT_HZ;
            if(app->hold_freq_hz != 0) {
                start = app->hold_freq_hz;
            } else if(app->cur_freq_hz != 0) {
                start = app->cur_freq_hz;
            }
            freq_tune_resolve_start(app, start);
            app->radio_ok = true;
        }
    }
    freq_push_tune_model(app);
    if(app->radio_ok) {
        furi_timer_start(app->timer, furi_ms_to_ticks(FREQ_TIMER_MS));
    }
    return app->radio_ok;
}

static void freq_tune_draw(Canvas* canvas, void* context) {
    FreqTuneModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    if(!model->radio_ok) {
        switch(model->radio_error) {
        case FreqRadioNoDevice:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO RADIO");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "No CC1101 found in");
            canvas_draw_str(canvas, 2, 36, "the radio registry.");
            canvas_draw_str(canvas, 2, 46, "Reboot the Flipper,");
            canvas_draw_str(canvas, 2, 56, "then try again.");
            break;
        case FreqRadioNoFrequencies:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO FREQUENCIES");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "Region / HAL refused");
            canvas_draw_str(canvas, 2, 36, "every step in this");
            canvas_draw_str(canvas, 2, 46, "group. Try another");
            canvas_draw_str(canvas, 2, 56, "frequency.");
            break;
        case FreqRadioBeginFailed:
        case FreqRadioOk:
        default:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "RADIO BUSY");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "Another app holds the");
            canvas_draw_str(canvas, 2, 36, "Sub-GHz radio. Back");
            canvas_draw_str(canvas, 2, 46, "out, close SubGHz");
            canvas_draw_str(canvas, 2, 56, "apps, then retry.");
            break;
        }
        canvas_draw_str(canvas, 2, 64, "OK = retry");
        return;
    }

    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    char freq_buf[24];
    freq_fmt_freq(freq_buf, sizeof(freq_buf), model->freq_hz);
    const FreqBand* band = freq_band_for_freq(model->freq_hz);
    snprintf(buf, sizeof(buf), "%s %s", freq_buf, band ? band->short_name : "TUNE");
    canvas_draw_str(canvas, 2, 9, buf);
    canvas_draw_str(canvas, 104, 9, model->muted ? "MUTE" : "ANLZ");

    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 23, model->guess);

    canvas_draw_frame(canvas, 2, 27, 124, 7);
    uint8_t fill = freq_rssi_to_bar(model->rssi, 122);
    if(fill > 0) canvas_draw_box(canvas, 3, 28, fill, 5);

    canvas_set_font(canvas, FontSecondary);
    char rssi_buf[16], peak_buf[16];
    freq_fmt_rssi(rssi_buf, sizeof(rssi_buf), model->rssi);
    freq_fmt_rssi(peak_buf, sizeof(peak_buf), model->peak);
    snprintf(buf, sizeof(buf), "RSSI %s   Pk %s", rssi_buf, peak_buf);
    canvas_draw_str(canvas, 2, 45, buf);

    if(model->bw_khz == 0) {
        snprintf(
            buf,
            sizeof(buf),
            "%s %u%% BW -- %lums",
            model->pattern,
            model->duty_pct,
            (unsigned long)model->burst_ms);
    } else {
        snprintf(
            buf,
            sizeof(buf),
            "%s %u%% BW %luk %lums",
            model->pattern,
            model->duty_pct,
            (unsigned long)model->bw_khz,
            (unsigned long)model->burst_ms);
    }
    canvas_draw_str(canvas, 2, 55, buf);

    if(model->invalid) {
        char target_buf[24];
        freq_fmt_freq(target_buf, sizeof(target_buf), model->target_hz);
        snprintf(buf, sizeof(buf), "INVALID %s skipped", target_buf);
        canvas_draw_str(canvas, 2, 64, buf);
    } else if(model->locked) {
        snprintf(buf, sizeof(buf), "LIKELY %s LOCKED", model->conf);
        canvas_draw_str(canvas, 2, 64, buf);
    } else {
        snprintf(
            buf,
            sizeof(buf),
            "LIKELY %s STEP %s",
            model->conf,
            freq_tune_step_label(model->step_idx));
        canvas_draw_str(canvas, 2, 64, buf);
    }
}

static bool freq_tune_input(InputEvent* event, void* context) {
    FreqIdApp* app = context;
    if(!app->radio_ok) {
        bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
        if(press && event->key == InputKeyOk) {
            freq_tune_start(app);
            return true;
        }
        return false;
    }
    if(event->type == InputTypeLong && event->key == InputKeyOk) {
        app->muted = !app->muted;
        return true;
    }
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        app->tune_locked = !app->tune_locked;
        freq_push_tune_model(app);
        return true;
    }
    if(app->tune_locked) return true;
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        int dir = (event->key == InputKeyUp) ? 1 : -1;
        uint32_t target =
            freq_tune_step_freq(app->tune_target_hz, freq_tune_step_hz(app->tune_step_idx), dir);
        freq_tune_apply(app, target, dir);
        freq_push_tune_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        int dir = (event->key == InputKeyRight) ? 1 : -1;
        app->tune_step_idx = freq_tune_step_cycle(app->tune_step_idx, dir);
        freq_push_tune_model(app);
        return true;
    }
    return false;
}

static void freq_tune_enter(void* context) {
    FreqIdApp* app = context;
    app->tune_active = true;
    freq_tune_start(app);
}

static void freq_tune_exit(void* context) {
    FreqIdApp* app = context;
    if(app->analyzing) freq_analyze_stop(app);
    app->tune_active = false;
    furi_timer_stop(app->timer);
    freq_radio_stop(app);
    /* Same as Scan exit: Long OK in Analyze toggles `muted`,
     * so refresh the menu label on the way out. */
    freq_update_menu_labels(app);
}

static uint32_t freq_tune_previous(void* context) {
    (void)context;
    return FreqViewMenu;
}

/* ------------------------------------------------------------------ */
/* Scan Ranges view — pick the bands / preset / custom range         */
/* ------------------------------------------------------------------ */

static void freq_ranges_preset_label(FreqRangeSel* sel, char* dst, size_t size) {
    if(sel->custom_enabled) {
        snprintf(dst, size, "CUSTOM");
    } else if(sel->band_mask == FREQ_RANGE_ALL_MASK) {
        snprintf(dst, size, "ALL");
    } else if(sel->band_mask == FREQ_RANGE_FED_MASK) {
        snprintf(dst, size, "FED");
    } else if(sel->band_mask == FREQ_RANGE_PUBSAFE_MASK) {
        snprintf(dst, size, "PUBSAFE");
    } else if(sel->band_mask == FREQ_RANGE_ISM_MASK) {
        snprintf(dst, size, "ISM");
    } else {
        snprintf(dst, size, "MIXED");
    }
}

static void freq_push_ranges_model(FreqIdApp* app, size_t cursor) {
    with_view_model(
        app->ranges_view,
        FreqRangesModel * model,
        {
            model->cursor = cursor;
            model->step_idx = app->custom_step_idx;
            model->band_mask = app->ranges.band_mask;
            model->custom_enabled = app->ranges.custom_enabled;
            model->custom_start_hz = app->ranges.custom_start_hz;
            model->custom_end_hz = app->ranges.custom_end_hz;
            model->skipped = app->skipped;
            freq_ranges_preset_label(&app->ranges, model->preset, sizeof(model->preset));
        },
        true);
}

static void freq_ranges_row_text(size_t row, FreqRangesModel* model, char* dst, size_t size) {
    if(row == FREQ_RANGES_ROW_PRESET) {
        snprintf(dst, size, "Preset: %s", model->preset);
        return;
    }
    if(row >= 1 && row <= 9) {
        size_t toggle = row - 1;
        bool on = (model->band_mask & (1u << toggle)) != 0;
        snprintf(dst, size, "%s: %s", freq_range_toggle_label(toggle), on ? "ON" : "OFF");
        return;
    }
    if(row == FREQ_RANGES_ROW_CUSTOM) {
        snprintf(dst, size, "Custom: %s", model->custom_enabled ? "ON" : "OFF");
        return;
    }
    if(row == FREQ_RANGES_ROW_START) {
        char f[24];
        freq_fmt_freq(f, sizeof(f), model->custom_start_hz);
        snprintf(dst, size, "Start: %s", f);
        return;
    }
    if(row == FREQ_RANGES_ROW_END) {
        char f[24];
        freq_fmt_freq(f, sizeof(f), model->custom_end_hz);
        snprintf(dst, size, "End: %s", f);
        return;
    }
    if(row == FREQ_RANGES_ROW_STEP) {
        snprintf(dst, size, "Step: %s", freq_tune_step_label(model->step_idx));
        return;
    }
    snprintf(dst, size, "?");
}

static void freq_ranges_draw(Canvas* canvas, void* context) {
    FreqRangesModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "SCAN RANGES");
    /* 5-row window around the cursor. */
    size_t start = 0;
    if(model->cursor > 2) start = model->cursor - 2;
    if(start > FREQ_RANGES_ROWS - 5) start = FREQ_RANGES_ROWS - 5;
    for(size_t i = 0; i < 5; i++) {
        size_t row = start + i;
        char text[32];
        freq_ranges_row_text(row, model, text, sizeof(text));
        char line[36];
        snprintf(line, sizeof(line), "%s %s", row == model->cursor ? ">" : " ", text);
        canvas_draw_str(canvas, 2, 20 + (int)(i * 9), line);
    }
    /* Footer: when the last sweep had HAL-refused steps, say so
     * here too (stock firmware refuses 464-779 MHz, so a
     * 470-520 sweep on stock shows SKIP 251 here). */
    if(model->skipped > 0) {
        char skip_buf[32];
        snprintf(skip_buf, sizeof(skip_buf), "SKIP %u steps (HAL)", (unsigned)model->skipped);
        canvas_draw_str(canvas, 2, 64, skip_buf);
    } else {
        canvas_draw_str(canvas, 2, 64, "OK/L/R change  Back=done");
    }
}

/* Cycle the preset: ALL -> FED -> PUBSAFE -> ISM -> CUSTOM -> ALL. */
static void freq_ranges_cycle_preset(FreqIdApp* app, int direction, size_t* cursor) {
    (void)cursor;
    static const uint16_t masks[4] = {
        FREQ_RANGE_ALL_MASK, FREQ_RANGE_FED_MASK, FREQ_RANGE_PUBSAFE_MASK, FREQ_RANGE_ISM_MASK};
    int current = -1;
    if(app->ranges.custom_enabled) {
        current = 4;
    } else {
        for(int i = 0; i < 4; i++) {
            if(app->ranges.band_mask == masks[i]) current = i;
        }
    }
    int next;
    if(direction > 0) {
        next = (current < 0) ? 0 : (current + 1) % 5;
    } else {
        next = (current < 0) ? 4 : (current + 4) % 5;
    }
    if(next == 4) {
        app->ranges.custom_enabled = true;
    } else {
        app->ranges.custom_enabled = false;
        app->ranges.band_mask = masks[next];
    }
}

static bool freq_ranges_input(InputEvent* event, void* context) {
    FreqIdApp* app = context;
    /* Cursor lives in the model; read it back through the model. */
    size_t cursor = 0;
    with_view_model(app->ranges_view, FreqRangesModel * model, { cursor = model->cursor; }, false);
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;

    if(event->key == InputKeyUp) {
        cursor = (cursor + FREQ_RANGES_ROWS - 1) % FREQ_RANGES_ROWS;
        freq_push_ranges_model(app, cursor);
        return true;
    }
    if(event->key == InputKeyDown) {
        cursor = (cursor + 1) % FREQ_RANGES_ROWS;
        freq_push_ranges_model(app, cursor);
        return true;
    }

    /* Left / Right / OK act on the cursor row. */
    int dir = 0;
    if(event->key == InputKeyLeft) dir = -1;
    if(event->key == InputKeyRight) dir = 1;
    bool ok = (event->key == InputKeyOk);
    if(dir == 0 && !ok) return false;

    if(cursor == FREQ_RANGES_ROW_PRESET) {
        freq_ranges_cycle_preset(app, ok ? 1 : dir, &cursor);
    } else if(cursor >= 1 && cursor <= 9) {
        size_t toggle = cursor - 1;
        app->ranges.custom_enabled = false;
        app->ranges.band_mask ^= (uint16_t)(1u << toggle);
    } else if(cursor == FREQ_RANGES_ROW_CUSTOM) {
        app->ranges.custom_enabled = !app->ranges.custom_enabled;
    } else if(cursor == FREQ_RANGES_ROW_START || cursor == FREQ_RANGES_ROW_END) {
        /* Left/Right steps the frequency; OK steps it up. */
        int step_dir = ok ? 1 : dir;
        uint32_t step = freq_tune_step_hz(app->custom_step_idx);
        if(cursor == FREQ_RANGES_ROW_START) {
            uint32_t next = freq_tune_step_freq(app->ranges.custom_start_hz, step, step_dir);
            app->ranges.custom_start_hz = next;
            if(app->ranges.custom_start_hz > app->ranges.custom_end_hz) {
                app->ranges.custom_end_hz = app->ranges.custom_start_hz;
            }
        } else {
            uint32_t next = freq_tune_step_freq(app->ranges.custom_end_hz, step, step_dir);
            app->ranges.custom_end_hz = next;
            if(app->ranges.custom_end_hz < app->ranges.custom_start_hz) {
                app->ranges.custom_start_hz = app->ranges.custom_end_hz;
            }
        }
    } else if(cursor == FREQ_RANGES_ROW_STEP) {
        int step_dir = ok ? 1 : dir;
        app->custom_step_idx = freq_tune_step_cycle(app->custom_step_idx, step_dir);
    }
    freq_push_ranges_model(app, cursor);
    return true;
}

static void freq_ranges_enter(void* context) {
    freq_push_ranges_model((FreqIdApp*)context, 0);
}

static uint32_t freq_ranges_previous(void* context) {
    (void)context;
    return FreqViewMenu;
}

/* ------------------------------------------------------------------ */
/* Recent IDs + About                                                  */
/* ------------------------------------------------------------------ */

static void freq_show_ids(FreqIdApp* app) {
    char* p = app->ids_text;
    size_t left = sizeof(app->ids_text);
    int n = snprintf(p, left, "Recent IDs (last %d)\n\n", FREQ_MAX_IDS);
    p += n;
    left -= (size_t)n;

    if(app->id_count == 0) {
        snprintf(
            p,
            left,
            "No IDs yet.\n"
            "Start a scan and hold\n"
            "on a strong signal,\n"
            "or open Analyze and\n"
            "park on a frequency.\n"
            "IDs are also logged\n"
            "to SD:\n"
            "/ext/apps_data/\n"
            "freq_id/hits.log\n");
        text_box_reset(app->text_box);
        text_box_set_text(app->text_box, app->ids_text);
        text_box_set_focus(app->text_box, TextBoxFocusStart);
        view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewInfo);
        return;
    }

    for(uint8_t i = 0; i < app->id_count && left > 40; i++) {
        uint8_t idx = (uint8_t)((app->id_next + FREQ_MAX_IDS - 1 - i) % FREQ_MAX_IDS);
        FreqId* id = &app->ids[idx];
        char freq_buf[24];
        char rssi_buf[16];
        freq_fmt_freq(freq_buf, sizeof(freq_buf), id->freq_hz);
        freq_fmt_rssi(rssi_buf, sizeof(rssi_buf), id->peak_dbm);
        n = snprintf(
            p,
            left,
            "%s\n%s\n%s\n%s %s %u%% BW %luk\npeak %s\n\n",
            id->time_str,
            freq_buf,
            id->type,
            id->conf,
            id->pattern,
            id->duty_pct,
            (unsigned long)id->bw_khz,
            rssi_buf);
        if(n < 0) break;
        p += n;
        left -= (size_t)n;
    }

    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->ids_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewInfo);
}

static const char* freq_about_text = "FreqID v1.2\n"
                                     "Built by LeeAK907\n"
                                     "\n"
                                     "PASSIVE ONLY. Receive\n"
                                     "/ RSSI only. NEVER\n"
                                     "transmits. No jamming,\n"
                                     "no decryption, no\n"
                                     "decoding, no content.\n"
                                     "It only measures how\n"
                                     "strong a signal is,\n"
                                     "how long it lasts,\n"
                                     "how often it repeats,\n"
                                     "and how wide it is.\n"
                                     "\n"
                                     "A GUESS IS A GUESS\n"
                                     "Frequency + RSSI +\n"
                                     "pattern CANNOT prove\n"
                                     "what a device is.\n"
                                     "315 MHz alone is key\n"
                                     "fobs, garage remotes,\n"
                                     "TPMS, alarms and\n"
                                     "more. Every ID is a\n"
                                     "best guess with LOW /\n"
                                     "MED / HIGH confidence.\n"
                                     "HIGH is only given\n"
                                     "for a steady carrier\n"
                                     "on a public-safety\n"
                                     "band. Same freq, many\n"
                                     "devices — trust the\n"
                                     "pattern, not the name.\n"
                                     "\n"
                                     "HOW IT GUESSES\n"
                                     "315 burst: key fob /\n"
                                     "  garage remote\n"
                                     "315 repeat: TPMS /\n"
                                     "  tire / weather\n"
                                     "433.92 burst: garage\n"
                                     "  remote / key fob\n"
                                     "433.92 repeat: weather\n"
                                     "  station / sensor\n"
                                     "380-420 / 700 / 800\n"
                                     "  steady: PubSafe/P25\n"
                                     "470-520 steady: UHF\n"
                                     "  T-band radio (MED\n"
                                     "  max, never HIGH)\n"
                                     "470-520 burst/repeat:\n"
                                     "  UHF sensor / GMRS\n"
                                     "902-928 / 868: ISM /\n"
                                     "  LoRa sensor\n"
                                     "BURST <500 ms, CONTIN\n"
                                     ">=2 s steady, else\n"
                                     "INTERMIT. Duty % =\n"
                                     "share of time present.\n"
                                     "BW from +/-100/200\n"
                                     "kHz neighbour probes.\n"
                                     "\n"
                                     "SCAN RANGES\n"
                                     "Menu -> Scan Ranges.\n"
                                     "Preset: ALL / FED /\n"
                                     "PUBSAFE / ISM / CUSTOM.\n"
                                     "Or toggle each band:\n"
                                     "315, 380-400, 406-420,\n"
                                     "433.92, 450-470,\n"
                                     "470-520, 700, 800,\n"
                                     "902-928. Custom:\n"
                                     "turn Custom ON, then\n"
                                     "set Start / End in\n"
                                     "300-928 MHz. On Start\n"
                                     "and End rows Left/Right\n"
                                     "steps the frequency,\n"
                                     "OK steps it up; the\n"
                                     "Step row cycles 10 kHz\n"
                                     "/ 100 kHz / 1 MHz /\n"
                                     "10 MHz. The sweep only\n"
                                     "scans what you picked.\n"
                                     "The scan screen shows\n"
                                     "the active ranges on\n"
                                     "its bottom line.\n"
                                     "\n"
                                     "CONTROLS\n"
                                     "Scan: OK hold/resume\n"
                                     "Long OK: mute beeps\n"
                                     "Menu Beep: ON/OFF\n"
                                     "  turns beeps off in\n"
                                     "  Scan + Analyze.\n"
                                     "  Vibration on HOT+\n"
                                     "  still works.\n"
                                     "Up/Down: threshold\n"
                                     "  -95..-55 dBm, def -85\n"
                                     "Auto-hold at -60 dBm.\n"
                                     "Analyze: park on any\n"
                                     "freq 300-928 MHz.\n"
                                     "Up/Down: tune, Left/\n"
                                     "Right: step size,\n"
                                     "OK: lock / unlock.\n"
                                     "Beep speeds up with\n"
                                     "signal strength.\n"
                                     "Vibration on HOT+.\n"
                                     "\n"
                                     "WHAT IT CANNOT DO\n"
                                     "VHF 138-174 MHz: out\n"
                                     "of range, not scanned.\n"
                                     "2.4 GHz: needs WiFi\n"
                                     "devboard, not used.\n"
                                     "RSSI is NOT distance,\n"
                                     "NOT identity, NOT\n"
                                     "direction, NOT content.\n"
                                     "200 kHz steps can miss\n"
                                     "a narrow signal.\n"
                                     "\n"
                                     "470-520 ON STOCK\n"
                                     "Stock firmware HAL\n"
                                     "only allows 300-348\n"
                                     "/ 387-464 / 779-928\n"
                                     "MHz, so 470-520 is\n"
                                     "REFUSED on stock:\n"
                                     "the scan screen shows\n"
                                     "SKIP n and those steps\n"
                                     "are never scanned. On\n"
                                     "Unleashed / wider HAL\n"
                                     "they scan. The band\n"
                                     "is in the app — the\n"
                                     "firmware is the limit.\n"
                                     "\n"
                                     "LOG\n"
                                     "IDs go to SD:\n"
                                     "/ext/apps_data/\n"
                                     "freq_id/hits.log\n"
                                     "\n"
                                     "v1.2 adds 470-520 MHz:\n"
                                     "own Scan Ranges toggle,\n"
                                     "T-band classifier rule\n"
                                     "(MED max), SKIP count\n"
                                     "on scan + ranges.\n"
                                     "v1.1 adds Beep ON/OFF\n"
                                     "in the menu. Beep OFF\n"
                                     "silences Scan + Analyze,\n"
                                     "vibration still works.\n"
                                     "v1.0 — NOT yet tested\n"
                                     "on real hardware.\n"
                                     "Built by LeeAK907\n";

static void freq_show_about(FreqIdApp* app) {
    app->info_return_view = FreqViewMenu;
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, freq_about_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewInfo);
}

static uint32_t freq_info_previous(void* context) {
    FreqIdApp* app = context;
    return app->info_return_view;
}

/* ------------------------------------------------------------------ */
/* Menu + dispatcher                                                   */
/* ------------------------------------------------------------------ */

/* Keep the beep item's label in step with the state, so the menu
 * itself shows what is on: "Beep: ON" means beeps sound,
 * "Beep: OFF" means silent (MUTE on the scan/analyze screens).
 * It reads the same `muted` flag Long OK toggles in Scan /
 * Analyze, so the menu and the shortcut can never disagree. */
static void freq_update_menu_labels(FreqIdApp* app) {
    char buf[32];
    snprintf(buf, sizeof(buf), "Beep: %s", freq_beep_label(app->muted));
    submenu_change_item_label(app->submenu, FREQ_MENU_BEEP, buf);
}

static void freq_submenu_callback(void* context, uint32_t index) {
    FreqIdApp* app = context;
    if(index == FREQ_MENU_SCAN) {
        view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewScan);
    } else if(index == FREQ_MENU_TUNE) {
        view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewTune);
    } else if(index == FREQ_MENU_RANGES) {
        view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewRanges);
    } else if(index == FREQ_MENU_BEEP) {
        /* v1.1: explicit beep off. Toggles the SAME `muted`
         * flag Long OK toggles in Scan/Analyze, so the two can
         * never disagree. Beep OFF = no beeps at all in Scan
         * or Analyze, any level, including auto-hold.
         * Vibration on HOT+ is untouched (freq_beep_and_vibro
         * only gates the beep on `muted`). */
        app->muted = !app->muted;
        freq_update_menu_labels(app);
    } else if(index == FREQ_MENU_IDS) {
        freq_show_ids(app);
    } else if(index == FREQ_MENU_ABOUT) {
        freq_show_about(app);
    } else if(index == FREQ_MENU_EXIT) {
        view_dispatcher_stop(app->view_dispatcher);
    }
}

static bool freq_navigation_callback(void* context) {
    (void)context;
    return false;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / entry point                                          */
/* ------------------------------------------------------------------ */

static FreqIdApp* freq_id_app_alloc(void) {
    FreqIdApp* app = malloc(sizeof(FreqIdApp));
    memset(app, 0, sizeof(FreqIdApp));
    app->threshold_dbm = FREQ_THRESHOLD_DEFAULT_DBM;
    app->muted = false;
    app->tune_step_idx = 1;
    app->custom_step_idx = 1;
    app->radio_error = FreqRadioOk;
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->last_id_freq = 0;
    app->last_id_peak = -120.0f;
    app->info_return_view = FreqViewMenu;
    freq_range_sel_init(&app->ranges);
    freq_analyzer_init(&app->analyzer);
    app->guess = freq_classify(433920000u, FreqPatternNone, 0, 0, 0, -120.0f);

    app->gui = furi_record_open(RECORD_GUI);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->storage = furi_record_open(RECORD_STORAGE);

    subghz_devices_init();

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, freq_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    submenu_add_item(app->submenu, "Start Scan", FREQ_MENU_SCAN, freq_submenu_callback, app);
    submenu_add_item(
        app->submenu, "Analyze Frequency", FREQ_MENU_TUNE, freq_submenu_callback, app);
    submenu_add_item(app->submenu, "Scan Ranges", FREQ_MENU_RANGES, freq_submenu_callback, app);
    submenu_add_item(app->submenu, "Beep: ON", FREQ_MENU_BEEP, freq_submenu_callback, app);
    submenu_add_item(app->submenu, "Recent IDs", FREQ_MENU_IDS, freq_submenu_callback, app);
    submenu_add_item(app->submenu, "About & Limits", FREQ_MENU_ABOUT, freq_submenu_callback, app);
    submenu_add_item(app->submenu, "Exit", FREQ_MENU_EXIT, freq_submenu_callback, app);
    submenu_set_header(app->submenu, "FreqID");
    view_dispatcher_add_view(app->view_dispatcher, FreqViewMenu, submenu_get_view(app->submenu));

    /* Splash view (opening screen). */
    app->splash_view = view_alloc();
    view_set_context(app->splash_view, app);
    view_set_draw_callback(app->splash_view, freq_splash_draw);
    view_set_input_callback(app->splash_view, freq_splash_input);
    view_set_previous_callback(app->splash_view, freq_splash_previous);
    view_dispatcher_add_view(app->view_dispatcher, FreqViewSplash, app->splash_view);

    /* Scan view. */
    app->scan_view = view_alloc();
    view_allocate_model(app->scan_view, ViewModelTypeLocking, sizeof(FreqScanModel));
    with_view_model(app->scan_view, FreqScanModel * model, { model->app = app; }, false);
    view_set_context(app->scan_view, app);
    view_set_draw_callback(app->scan_view, freq_scan_draw);
    view_set_input_callback(app->scan_view, freq_scan_input);
    view_set_previous_callback(app->scan_view, freq_scan_previous);
    view_set_enter_callback(app->scan_view, freq_scan_enter);
    view_set_exit_callback(app->scan_view, freq_scan_exit);
    view_dispatcher_add_view(app->view_dispatcher, FreqViewScan, app->scan_view);

    /* Tune / Analyze view. */
    app->tune_view = view_alloc();
    view_allocate_model(app->tune_view, ViewModelTypeLocking, sizeof(FreqTuneModel));
    with_view_model(app->tune_view, FreqTuneModel * model, { model->app = app; }, false);
    view_set_context(app->tune_view, app);
    view_set_draw_callback(app->tune_view, freq_tune_draw);
    view_set_input_callback(app->tune_view, freq_tune_input);
    view_set_previous_callback(app->tune_view, freq_tune_previous);
    view_set_enter_callback(app->tune_view, freq_tune_enter);
    view_set_exit_callback(app->tune_view, freq_tune_exit);
    view_dispatcher_add_view(app->view_dispatcher, FreqViewTune, app->tune_view);

    /* Scan Ranges view. */
    app->ranges_view = view_alloc();
    view_allocate_model(app->ranges_view, ViewModelTypeLocking, sizeof(FreqRangesModel));
    view_set_context(app->ranges_view, app);
    view_set_draw_callback(app->ranges_view, freq_ranges_draw);
    view_set_input_callback(app->ranges_view, freq_ranges_input);
    view_set_previous_callback(app->ranges_view, freq_ranges_previous);
    view_set_enter_callback(app->ranges_view, freq_ranges_enter);
    view_dispatcher_add_view(app->view_dispatcher, FreqViewRanges, app->ranges_view);

    /* Text box view, shared by Recent IDs and About. */
    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_set_previous_callback(text_box_get_view(app->text_box), freq_info_previous);
    view_dispatcher_add_view(app->view_dispatcher, FreqViewInfo, text_box_get_view(app->text_box));

    app->timer = furi_timer_alloc(freq_timer_callback, FuriTimerTypePeriodic, app);

    return app;
}

static void freq_id_app_free(FreqIdApp* app) {
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
    freq_radio_stop(app);
    subghz_devices_deinit();

    view_dispatcher_remove_view(app->view_dispatcher, FreqViewSplash);
    view_dispatcher_remove_view(app->view_dispatcher, FreqViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, FreqViewScan);
    view_dispatcher_remove_view(app->view_dispatcher, FreqViewTune);
    view_dispatcher_remove_view(app->view_dispatcher, FreqViewRanges);
    view_dispatcher_remove_view(app->view_dispatcher, FreqViewInfo);
    submenu_free(app->submenu);
    view_free(app->splash_view);
    view_free(app->scan_view);
    view_free(app->tune_view);
    view_free(app->ranges_view);
    text_box_free(app->text_box);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t freq_id_app(void* p) {
    (void)p;
    FreqIdApp* app = freq_id_app_alloc();
    /* Opening screen first: FreqID / Built by LeeAK907. Any key
     * dismisses it to the menu. */
    view_dispatcher_switch_to_view(app->view_dispatcher, FreqViewSplash);
    view_dispatcher_run(app->view_dispatcher);
    freq_id_app_free(app);
    return 0;
}
