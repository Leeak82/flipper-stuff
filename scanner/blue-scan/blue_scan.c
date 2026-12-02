/*
 * blue_scan.c — "BlueScan" Flipper Zero app (.fap, uFBT).
 *
 * A PASSIVE radar-detector-style scanner for government / sub-GHz
 * radio activity. It sweeps the CC1101 across the bands in
 * blue_scan_logic.h, reads RSSI (received signal strength) at each
 * step, and shows how strong the signal is — FAR / SIGNAL / WARM /
 * HOT / VERY CLOSE — with a bar, a beep rate that rises with
 * strength, and vibration on HOT and above.
 *
 * PASSIVE ONLY. Receive / RSSI only. This app NEVER transmits:
 * no TX call exists anywhere in it, no jamming, no decryption,
 * no P25 decode, no demodulation of any content. It cannot tell
 * you WHO is transmitting or WHAT they are saying — only that
 * energy is present on a frequency, and roughly how strong it is.
 *
 * HONEST LIMITS (also in the README and the About screen):
 *  - Stock CC1101 covers ~300-928 MHz. The VHF government band
 *    (138-174 MHz) is OUT OF RANGE and is not scanned.
 *  - No 2.4 GHz (that needs the WiFi devboard, not used here).
 *  - RSSI is NOT distance. A weak nearby transmitter and a strong
 *    distant one read the same. Walls, terrain, antennas and
 *    transmit power all move the numbers.
 *  - Stock firmware region lock may refuse some frequencies
 *    (notably 380-386 MHz); skipped steps are counted and shown.
 *  - 200 kHz steps: a narrowband signal sitting between steps can
 *    be missed. Speed/coverage trade-off, stated, not hidden.
 *
 * v1.1 TESTED ON REAL HARDWARE Dec 1, 2026: 413.099 MHz
 * Federal, SIGNAL, RSSI -80 dBm, 10 passes, WiFi devboard
 * attached. That photo also exposed the Peak bug v1.2 fixes
 * (Pk read -120 dBm because the peak was reset on every step).
 *
 * v1.2 — estimated range on the proximity bar (feet/miles,
 * 5 W handheld reference, INT ~1/3 of EXT) + Peak fix: the
 * peak is now per-pass / per-hold, reset only on scan start,
 * group/UHF/mode change, or a new pass — never per step.
 *
 * v1.5 — 470-520 MHz fix. 513-520 was in NO band before, so it
 * was never scanned, and stock firmware's HAL refuses 464-779
 * MHz, so 470-512 was refused at runtime too. The old 450-512
 * band is split into 450-470 + 470-520 ("UHF 470"), covered
 * by the same UHF menu toggle, and the scan screen now shows
 * SKIP n when the HAL refuses steps — on stock firmware 470-520
 * shows as skipped, on Unleashed it scans.
 *
 * v1.3 — manual Tune mode: park on ANY frequency in 300-928 MHz,
 * not just the sweep's band steps. Up/Down steps by a selectable
 * step (10 kHz / 100 kHz / 1 MHz / 10 MHz, Left/Right cycles it),
 * OK locks the tuned frequency, Back leaves. If the firmware's
 * is_frequency_valid refuses a frequency (stock HAL gaps, e.g.
 * 348-387 MHz or 464-779 MHz), Tune shows INVALID and skips to
 * the nearest valid step in the direction stepped — it never
 * crashes and never parks the radio on a refused frequency.
 *
 * v1.4 — explicit Beep ON/OFF menu item. The beep could already
 * be silenced with Long OK (the `muted` flag), but there was no
 * obvious way to turn it off. The menu item toggles that same
 * flag, so menu and Long OK stay in sync — one flag, never two.
 * Beep OFF silences every beep in Scan and Tune, on any level,
 * including auto-hold. Vibration on HOT+ still works. Default
 * is Beep ON. Scan/Tune screens show MUTE top-right while off.
 *
 * Radio path: the SDK's subghz device layer against the internal
 * CC1101 (subghz_device_cc1101_int), OOK 650 kHz preset (wide
 * bandwidth = good energy detector), RX mode only.
 *
 * v1.1 RADIO FIX — why v1.0 always said RADIO BUSY on first scan:
 * subghz_devices_begin() ALWAYS returns false for the internal
 * CC1101, because its interconnect has .begin = NULL (stock 1.5.1:
 * lib/subghz/devices/cc1101_int/cc1101_int_interconnect.c) and
 * devices.c only calls begin when it is non-NULL, otherwise it
 * returns false (lib/subghz/devices/devices.c). v1.0 treated that
 * false as "another app holds the radio". It was never held — the
 * check itself was wrong. The stock SubGHz app never checks
 * begin's return for the internal device: its radio_device_set()
 * calls begin() only on the external path, and the TxRx worker
 * (lib/subghz/subghz_tx_rx_worker.c) calls begin() and ignores
 * the return. v1.1 does the same: begin is called and its return
 * is ignored for the internal device. Only a missing device, or
 * a failed begin on an external device, is an error.
 * Start order follows the stock worker: reset, idle, load
 * preset, then per step idle -> set frequency -> flush RX ->
 * enter RX. Stop order: idle, sleep, end. Never leaves the
 * device begun after a failed start.
 *
 * v1.1 also fixes a second bug found while tracing the first:
 * the menu navigation callback returned true, and the dispatcher
 * only stops when it returns false — so Back from the menu never
 * exited the app at all. It now returns false, and the menu has
 * an explicit Exit item. Both paths run the same free path,
 * which stops the timer and releases the radio.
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

#include "blue_scan_logic.h"

#define TAG             "BlueScan"
#define BLUE_TIMER_MS    30
#define BLUE_LOG_DIR     "/ext/apps_data/blue_scan"
#define BLUE_LOG_PATH    "/ext/apps_data/blue_scan/hits.log"
/* Re-log the same frequency if it is still the strongest hit and
 * at least this many timer ticks (~60 s) have passed. */
#define BLUE_RELOG_TICKS (60 * 1000 / BLUE_TIMER_MS)

typedef enum {
    GovViewMenu,
    GovViewScan,
    GovViewTune,
    GovViewInfo,
} GovView;

/* Distinct radio failures — v1.0 collapsed all of these into one
 * "RADIO BUSY" screen, which is how a begin() quirk (see the file
 * header) got reported as "another app holds the radio". */
typedef enum {
    GovRadioOk,
    GovRadioNoDevice, /* no CC1101 in the device registry */
    GovRadioBeginFailed, /* begin failed (external device only) */
    GovRadioNoFrequencies, /* region/HAL refused every step */
} GovRadioError;

/* Main-menu item indices — keep in sync with the submenu setup in
 * blue_scan_app_alloc() and blue_update_menu_labels(). */
#define BLUE_MENU_SCAN    0
#define BLUE_MENU_TUNE    1
#define BLUE_MENU_UHF     2
#define BLUE_MENU_MODE    3
#define BLUE_MENU_ANTENNA 4
#define BLUE_MENU_BEEP    5
#define BLUE_MENU_HITS    6
#define BLUE_MENU_ABOUT   7
#define BLUE_MENU_EXIT    8

typedef struct {
    uint32_t freq_hz;
    float peak_dbm;
    char time_str[20]; /* "12-01 18:52:33" */
    char band_name[24];
} GovHit;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    TextBox* text_box;
    View* scan_view;
    View* tune_view;
    FuriTimer* timer;
    NotificationApp* notification;
    Storage* storage;

    GovGroup group;
    int8_t threshold_dbm;
    bool muted;
    bool hold;
    bool radio_on;
    bool radio_ok;
    GovRadioError radio_error;
    bool uhf_enabled; /* 450-520 MHz band in the sweep, default ON */
    BlueScanMode scan_mode; /* Sweep (sequential) or Hop (shuffled) */
    bool antenna_ext; /* range scale in use: false = internal PCB
                         antenna, true = external CC1101 */
    bool antenna_manual; /* true once the user toggles Antenna in
                            the menu — then the probe no longer
                            overrides the choice on scan start */
    bool ext_detected; /* an external CC1101 answered the probe */
    char device_name[16]; /* "cc1101_int" — what we are scanning with */
    const SubGhzDevice* radio_dev; /* internal CC1101, via registry */

    uint32_t steps[BLUE_MAX_STEPS];
    size_t step_count;
    size_t step_idx;
    size_t skipped;
    uint32_t sweep_count;

    uint32_t cur_freq_hz;
    float cur_rssi;
    float peak_rssi;
    uint32_t hold_freq_hz;
    GovLevel level;
    GovLevel prev_level;

    /* Manual Tune mode (v1.3). tune_freq_hz is the frequency the
     * radio is actually parked on; tune_target_hz is the frequency
     * the user last stepped to — the two differ while the target
     * is INVALID (refused by the firmware), when the radio stays
     * on the last valid frequency and the screen shows the target
     * with INVALID. tune_active is true only while the Tune view
     * is entered, so the shared 30 ms timer knows which view to
     * feed. tune_step_idx indexes blue_tune_step_hz() (default
     * 100 kHz). tune_locked: OK locks the tuned frequency — while
     * locked, Up/Down/Left/Right do nothing until OK unlocks. */
    bool tune_active;
    uint32_t tune_freq_hz;
    uint32_t tune_target_hz;
    size_t tune_step_idx;
    bool tune_locked;
    bool tune_invalid;

    uint32_t tick;
    uint32_t last_beep_tick;
    uint32_t last_vibro_tick;

    GovHit hits[BLUE_MAX_HITS];
    uint8_t hit_count;
    uint8_t hit_next;
    uint32_t last_hit_freq;
    float last_hit_peak;
    uint32_t last_hit_tick;

    char hits_text[1800];
    GovView info_return_view;
} BlueScanApp;

/* Scan view model (locking: written by the timer, drawn by GUI). */
typedef struct {
    BlueScanApp* app;
    uint32_t freq_hz;
    float rssi;
    float peak;
    GovLevel level;
    bool hold;
    bool muted;
    bool radio_ok;
    GovRadioError radio_error;
    bool uhf_enabled;
    BlueScanMode scan_mode;
    bool antenna_ext;
    bool ext_detected;
    int8_t threshold;
    GovGroup group;
    uint32_t sweeps;
    size_t skipped; /* steps refused by the firmware HAL (stock
                      * refuses 464-779 MHz, so 470-520 shows
                      * here as skipped on stock) */
} BlueScanModel;

/* Tune view model (locking, same pattern as the scan model).
 * freq_hz is the frequency the radio is parked on; target_hz is
 * what the user stepped to — they differ while the target is
 * INVALID (see the app-struct comment). */
typedef struct {
    BlueScanApp* app;
    uint32_t freq_hz;
    uint32_t target_hz;
    size_t step_idx;
    bool locked;
    bool invalid;
    float rssi;
    float peak;
    GovLevel level;
    bool muted;
    bool radio_ok;
    GovRadioError radio_error;
    bool antenna_ext;
    bool ext_detected;
    int8_t threshold;
} GovTuneModel;

/* Short beep, radar-detector style. Rate (not pitch) carries the
 * proximity info — faster beep = stronger signal. */
static const NotificationSequence blue_seq_beep = {
    &message_note_c6,
    &message_delay_50,
    &message_sound_off,
    NULL,
};

/* ------------------------------------------------------------------ */
/* Radio helpers                                                       */
/* ------------------------------------------------------------------ */

static bool blue_freq_valid(uint32_t freq_hz, void* ctx) {
    BlueScanApp* app = ctx;
    if(app == NULL || app->radio_dev == NULL) return false;
    return subghz_devices_is_frequency_valid(app->radio_dev, freq_hz);
}

/* Probe for an external CC1101 the stock way: the external module
 * is powered from the 5V OTG rail, so OTG is enabled just for the
 * probe and restored to its previous state afterwards (this is
 * exactly what subghz_txrx_radio_device_is_external_connected()
 * does in the stock SubGHz app). BlueScan still scans with the
 * INTERNAL radio either way — the probe only reports what is
 * attached, so a HotSwap board / expansion board can be ruled in
 * or out on the scan screen instead of guessed at. */
static void blue_probe_external(BlueScanApp* app) {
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
    if(app->ext_detected) {
        FURI_LOG_I(TAG, "External CC1101 detected (using internal anyway)");
    }
}

static bool blue_radio_start(BlueScanApp* app) {
    /* The device variable itself is not linkable from external apps;
     * the supported path is the runtime registry lookup. */
    app->radio_error = GovRadioOk;
    app->radio_dev = NULL;
    blue_probe_external(app);
    app->radio_dev = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
    if(app->radio_dev == NULL) {
        FURI_LOG_W(TAG, "No internal CC1101 in device registry");
        app->radio_error = GovRadioNoDevice;
        return false;
    }
    snprintf(
        app->device_name, sizeof(app->device_name), "%s", subghz_devices_get_name(app->radio_dev));
    const SubGhzDevice* dev = app->radio_dev;
    /* DO NOT treat begin()'s return as a failure for the internal
     * device: its interconnect .begin is NULL, so begin() ALWAYS
     * returns false for it (see the file header). The stock TxRx
     * worker calls begin() and ignores the return; the stock
     * SubGHz app only calls begin() on the external path. v1.0
     * treated that false as RADIO BUSY — that was the whole bug. */
    (void)subghz_devices_begin(dev);
    /* Stock worker order: reset, idle, load preset. The frequency
     * is set per step by blue_set_freq(), before entering RX. */
    subghz_devices_reset(dev);
    subghz_devices_idle(dev);
    /* Wide-bandwidth OOK preset: we only care about energy (RSSI),
     * not demodulating anything. RX only — no TX call, ever. */
    subghz_devices_load_preset(dev, FuriHalSubGhzPresetOok650Async, NULL);
    app->radio_on = true;
    return true;
}

static void blue_radio_stop(BlueScanApp* app) {
    if(app->radio_on && app->radio_dev != NULL) {
        /* Stock worker stop order: idle, sleep, end. */
        subghz_devices_idle(app->radio_dev);
        subghz_devices_sleep(app->radio_dev);
        subghz_devices_end(app->radio_dev);
        app->radio_on = false;
    }
    /* Drop the stale pointer: a later start re-looks it up, and
     * blue_freq_valid() refuses everything while it is NULL. */
    app->radio_dev = NULL;
}

static void blue_set_freq(BlueScanApp* app, uint32_t freq_hz) {
    /* Frequency change goes through IDLE: the HAL's set_frequency
     * calibrates the chip and waits for IDLE, and the stock worker
     * sets the frequency while idle, then flushes and re-enters
     * RX. v1.0 set the frequency while already in RX. */
    subghz_devices_idle(app->radio_dev);
    uint32_t actual = subghz_devices_set_frequency(app->radio_dev, freq_hz);
    subghz_devices_flush_rx(app->radio_dev);
    subghz_devices_set_rx(app->radio_dev);
    app->cur_freq_hz = actual;
    /* v1.2 PEAK FIX: do NOT reset the peak here. v1.1 reset it on
     * every step, so Pk always read -120 dBm on the live photo.
     * The peak is per-pass / per-hold now: reset only in
     * blue_scan_start(), blue_rebuild_steps(), and on a pass wrap
     * in blue_advance(). */
}

static uint32_t blue_hop_seed(BlueScanApp* app) {
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    uint32_t seed = ((uint32_t)dt.hour * 3600u + (uint32_t)dt.minute * 60u + (uint32_t)dt.second);
    seed ^= (app->tick << 7) ^ 0x9E3779B9u;
    return (seed != 0) ? seed : 0x85EBCA6Bu;
}

static void blue_rebuild_steps(BlueScanApp* app) {
    app->step_count = blue_build_steps(
        app->group,
        app->uhf_enabled,
        app->steps,
        BLUE_MAX_STEPS,
        blue_freq_valid,
        app,
        &app->skipped);
    app->step_idx = 0;
    app->sweep_count = 0;
    /* New step list (group / UHF / mode changed): fresh pass,
     * so the per-pass peak restarts here — not per step. */
    app->peak_rssi = -120.0f;
    if(app->scan_mode == BlueScanModeHop && app->step_count > 1) {
        blue_shuffle_steps(app->steps, app->step_count, blue_hop_seed(app));
    }
    if(app->step_count > 0) {
        blue_set_freq(app, app->steps[0]);
    }
}

static void blue_advance(BlueScanApp* app) {
    if(app->step_count == 0) return;
    app->step_idx++;
    if(app->step_idx >= app->step_count) {
        app->step_idx = 0;
        app->sweep_count++;
        /* New pass: the per-pass peak restarts here. */
        app->peak_rssi = -120.0f;
        /* Hop mode: a fresh shuffle every pass, so the visit order
         * never settles into a pattern a hopper could dodge. */
        if(app->scan_mode == BlueScanModeHop && app->step_count > 1) {
            blue_shuffle_steps(app->steps, app->step_count, blue_hop_seed(app));
        }
    }
    blue_set_freq(app, app->steps[app->step_idx]);
}

/* ------------------------------------------------------------------ */
/* Hit recording + SD log                                              */
/* ------------------------------------------------------------------ */

static void blue_log_hit(BlueScanApp* app, uint32_t freq_hz, float peak_dbm) {
    const GovBand* band = blue_band_for_freq(freq_hz);
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);

    /* In-memory ring, newest overwrites oldest after 10. */
    GovHit* hit = &app->hits[app->hit_next];
    hit->freq_hz = freq_hz;
    hit->peak_dbm = peak_dbm;
    snprintf(
        hit->time_str,
        sizeof(hit->time_str),
        "%02u-%02u %02u:%02u:%02u",
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second);
    snprintf(hit->band_name, sizeof(hit->band_name), "%s", band ? band->name : "unknown");
    app->hit_next = (uint8_t)((app->hit_next + 1) % BLUE_MAX_HITS);
    if(app->hit_count < BLUE_MAX_HITS) app->hit_count++;

    /* SD log: one line per detection event. Best effort — a missing
     * SD card must never break the scan. */
    if(app->storage == NULL) return;
    storage_simply_mkdir(app->storage, BLUE_LOG_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, BLUE_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        char freq_buf[24];
        char rssi_buf[16];
        blue_fmt_freq(freq_buf, sizeof(freq_buf), freq_hz);
        blue_fmt_rssi(rssi_buf, sizeof(rssi_buf), peak_dbm);
        char line[128];
        snprintf(
            line,
            sizeof(line),
            "%s, %s, %s, peak %s\n",
            hit->time_str,
            freq_buf,
            hit->band_name,
            rssi_buf);
        storage_file_write(file, line, strlen(line));
        storage_file_close(file);
    }
    storage_file_free(file);
}

static void blue_register_hit(BlueScanApp* app, uint32_t freq_hz, float rssi) {
    bool new_freq = (freq_hz != app->last_hit_freq);
    bool peak_better = (rssi >= app->last_hit_peak + 3.0f);
    bool stale = (app->tick - app->last_hit_tick >= BLUE_RELOG_TICKS);
    if(new_freq || peak_better || stale) {
        blue_log_hit(app, freq_hz, rssi);
        app->last_hit_freq = freq_hz;
        app->last_hit_peak = rssi;
        app->last_hit_tick = app->tick;
    } else if(rssi > app->last_hit_peak) {
        app->last_hit_peak = rssi;
    }
    if(rssi > app->peak_rssi) app->peak_rssi = rssi;
}

/* ------------------------------------------------------------------ */
/* Sweep timer (30 ms): sample RSSI, step, beep, vibrate              */
/* ------------------------------------------------------------------ */

static void blue_beep_and_vibro(BlueScanApp* app) {
    if(app->level >= GovLevelSignal) {
        uint32_t interval_ms = blue_beep_interval_ms(app->level);
        uint32_t interval_ticks = interval_ms / BLUE_TIMER_MS;
        if(interval_ticks == 0) interval_ticks = 1;
        if(app->tick - app->last_beep_tick >= interval_ticks) {
            app->last_beep_tick = app->tick;
            if(!app->muted) {
                notification_message(app->notification, &blue_seq_beep);
            }
        }
    }
    if(app->level >= GovLevelHot) {
        if(app->level > app->prev_level) {
            notification_message(app->notification, &sequence_single_vibro);
            app->last_vibro_tick = app->tick;
        } else if(
            app->level == GovLevelVeryClose &&
            app->tick - app->last_vibro_tick >= (1000 / BLUE_TIMER_MS)) {
            notification_message(app->notification, &sequence_single_vibro);
            app->last_vibro_tick = app->tick;
        }
    }
    app->prev_level = app->level;
}

/* Push app state into the scan view model. Called every timer
 * tick AND right after a (failed) start attempt, so the error
 * screen shows the real failure immediately — the timer only runs
 * while the radio is up, so the error path would otherwise never
 * refresh the model. */
static void blue_push_model(BlueScanApp* app) {
    with_view_model(
        app->scan_view,
        BlueScanModel * model,
        {
            model->freq_hz = app->cur_freq_hz;
            model->rssi = app->cur_rssi;
            model->peak = app->peak_rssi;
            model->level = app->level;
            model->hold = app->hold;
            model->muted = app->muted;
            model->radio_ok = app->radio_ok;
            model->radio_error = app->radio_error;
            model->uhf_enabled = app->uhf_enabled;
            model->scan_mode = app->scan_mode;
            model->antenna_ext = app->antenna_ext;
            model->ext_detected = app->ext_detected;
            model->threshold = app->threshold_dbm;
            model->group = app->group;
            model->sweeps = app->sweep_count;
            model->skipped = app->skipped;
        },
        true);
}

/* Push app state into the tune view model (same pattern as
 * blue_push_model, for the Tune view). Declared here because the
 * timer needs it; defined with the Tune view below. */
static void blue_push_tune_model(BlueScanApp* app);

static void blue_timer_callback(void* context) {
    BlueScanApp* app = context;
    app->tick++;
    if(!app->radio_ok || !app->radio_on) {
        if(app->tune_active) {
            blue_push_tune_model(app);
        } else {
            blue_push_model(app);
        }
        return;
    }

    /* The frequency was set on the previous tick, so this RSSI has
     * had a full 30 ms to settle. */
    float rssi = subghz_devices_get_rssi(app->radio_dev);
    app->cur_rssi = rssi;
    app->level = blue_proximity_level(rssi);

    if(app->tune_active) {
        /* Tune mode: parked on one frequency, keep sampling it.
         * Same beep / vibrate / hit-logging as scan hold mode,
         * just without stepping — the user picks the frequency. */
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        if(rssi >= (float)app->threshold_dbm) {
            blue_register_hit(app, app->tune_freq_hz, rssi);
        }
        blue_beep_and_vibro(app);
        blue_push_tune_model(app);
        return;
    }

    if(app->hold) {
        /* Parked on one frequency: keep sampling it. */
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        if(rssi >= (float)app->threshold_dbm) {
            blue_register_hit(app, app->hold_freq_hz, rssi);
        }
    } else {
        /* Per-pass peak: strongest RSSI seen anywhere in this
         * pass, even below the hit threshold — this is what Pk
         * on the scan screen shows in v1.2. */
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
        if(rssi >= (float)app->threshold_dbm) {
            blue_register_hit(app, app->cur_freq_hz, rssi);
        }
        if(rssi >= BLUE_HOLD_RSSI_DBM) {
            /* Strong hit: auto-hold, like a radar detector
             * locking onto a signal. Any key resumes the sweep. */
            app->hold = true;
            app->hold_freq_hz = app->cur_freq_hz;
            app->peak_rssi = rssi;
            notification_message(app->notification, &sequence_single_vibro);
            app->last_vibro_tick = app->tick;
        } else {
            blue_advance(app);
        }
    }

    blue_beep_and_vibro(app);

    blue_push_model(app);
}

/* ------------------------------------------------------------------ */
/* Scan view                                                           */
/* ------------------------------------------------------------------ */

static void blue_scan_draw(Canvas* canvas, void* context) {
    BlueScanModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    if(!model->radio_ok) {
        /* One screen per failure — v1.0 showed RADIO BUSY for all
         * of these, including a begin() quirk that had nothing to
         * do with another app. OK retries the start. */
        switch(model->radio_error) {
        case GovRadioNoDevice:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO RADIO");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "No CC1101 found in");
            canvas_draw_str(canvas, 2, 36, "the radio registry.");
            canvas_draw_str(canvas, 2, 46, "Reboot the Flipper,");
            canvas_draw_str(canvas, 2, 56, "then try again.");
            break;
        case GovRadioNoFrequencies:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO FREQUENCIES");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "Region / HAL refused");
            canvas_draw_str(canvas, 2, 36, "every step in this");
            canvas_draw_str(canvas, 2, 46, "group. Try another");
            canvas_draw_str(canvas, 2, 56, "group, or enable UHF.");
            break;
        case GovRadioBeginFailed:
        case GovRadioOk:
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
    blue_fmt_freq(freq_buf, sizeof(freq_buf), model->freq_hz);
    const GovBand* band = blue_band_for_freq(model->freq_hz);
    snprintf(buf, sizeof(buf), "%s %s", freq_buf, band ? band->short_name : "?");
    canvas_draw_str(canvas, 2, 9, buf);
    if(model->muted) {
        canvas_draw_str(canvas, 104, 9, "MUTE");
    } else {
        /* Antenna scale in use for the range estimate: INT =
         * internal PCB antenna, EXT = external CC1101. BlueScan
         * still scans with the internal radio either way. */
        canvas_draw_str(canvas, 104, 9, model->antenna_ext ? "EXT" : "INT");
    }

    /* Line 2: big proximity label. */
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 23, blue_level_label(model->level));

    /* Bar: RSSI -100..-30 dBm mapped to 0..122 px. */
    canvas_draw_frame(canvas, 2, 27, 124, 7);
    uint8_t fill = blue_rssi_to_bar(model->rssi, 122);
    if(fill > 0) canvas_draw_box(canvas, 3, 28, fill, 5);

    /* Line 3: RSSI + peak. Peak is per-pass / per-hold in v1.2
     * (strongest RSSI seen this pass), so it finally means
     * something — v1.1 reset it on every step and it read -120. */
    canvas_set_font(canvas, FontSecondary);
    char rssi_buf[16], peak_buf[16];
    blue_fmt_rssi(rssi_buf, sizeof(rssi_buf), model->rssi);
    blue_fmt_rssi(peak_buf, sizeof(peak_buf), model->peak);
    snprintf(buf, sizeof(buf), "RSSI %s   Pk %s", rssi_buf, peak_buf);
    canvas_draw_str(canvas, 2, 45, buf);

    /* Line 4: estimated range, on the bar screen, next to the
     * RSSI — feet close, miles far, never metres. Reference: a
     * strong 5 W handheld; a weak 10 mW fob reads the same RSSI
     * much closer (see README). INT/EXT says which scale is
     * active. HOLD replaces the visit order while parked. */
    char range_buf[16];
    blue_range_estimate(range_buf, sizeof(range_buf), model->rssi, model->antenna_ext);
    snprintf(
        buf,
        sizeof(buf),
        "%s EST %s %s",
        model->hold ? "HOLD" : blue_mode_label(model->scan_mode),
        range_buf,
        model->antenna_ext ? "EXT" : "INT");
    canvas_draw_str(canvas, 2, 55, buf);

    /* Line 5: band group + threshold + UHF state (live state
     * the user just set). Key hints live in About & Limits.
     * When the HAL refused steps (stock firmware refuses
     * 464-779 MHz, so 470-520 is skipped on stock), show the
     * skip count instead — the missingness must be visible. */
    if(model->hold) {
        canvas_draw_str(canvas, 2, 64, "Any key resumes sweep");
    } else if(model->skipped > 0) {
        snprintf(
            buf,
            sizeof(buf),
            "%s SKIP %u",
            blue_group_label(model->group),
            (unsigned)model->skipped);
        canvas_draw_str(canvas, 2, 64, buf);
    } else {
        snprintf(
            buf,
            sizeof(buf),
            "%s thr %d  UHF %s",
            blue_group_label(model->group),
            model->threshold,
            model->uhf_enabled ? "ON" : "OFF");
        canvas_draw_str(canvas, 2, 64, buf);
    }
}

static void blue_hold_here(BlueScanApp* app) {
    app->hold = true;
    app->hold_freq_hz = app->cur_freq_hz;
    app->peak_rssi = app->cur_rssi;
}

static void blue_resume(BlueScanApp* app) {
    app->hold = false;
}

/* Forward declaration: the OK key on the error screen retries the
 * start, and entering the scan view starts it the same way. */
static bool blue_scan_start(BlueScanApp* app);

static bool blue_scan_input(InputEvent* event, void* context) {
    BlueScanApp* app = context;

    /* Radio failed to start: the only useful key is OK = retry.
     * Back still leaves via the view's previous callback. */
    if(!app->radio_ok) {
        bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
        if(press && event->key == InputKeyOk) {
            blue_scan_start(app);
            return true;
        }
        return false;
    }

    /* Long OK = mute toggle. */
    if(event->type == InputTypeLong && event->key == InputKeyOk) {
        app->muted = !app->muted;
        return true;
    }

    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;

    if(event->key == InputKeyOk) {
        if(app->hold) {
            blue_resume(app);
        } else {
            blue_hold_here(app);
        }
        return true;
    }

    /* Any other key resumes a hold first, then applies. */
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        if(app->hold) blue_resume(app);
        if(event->key == InputKeyRight) {
            app->group = (GovGroup)((app->group + 1) % GovGroupCount);
        } else {
            app->group = (GovGroup)((app->group + GovGroupCount - 1) % GovGroupCount);
        }
        blue_rebuild_steps(app);
        return true;
    }
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        if(app->hold) blue_resume(app);
        if(event->key == InputKeyUp) {
            app->threshold_dbm += 5;
        } else {
            app->threshold_dbm -= 5;
        }
        if(app->threshold_dbm > BLUE_THRESHOLD_MAX_DBM) {
            app->threshold_dbm = BLUE_THRESHOLD_MAX_DBM;
        }
        if(app->threshold_dbm < BLUE_THRESHOLD_MIN_DBM) {
            app->threshold_dbm = BLUE_THRESHOLD_MIN_DBM;
        }
        return true;
    }
    return false;
}

static bool blue_scan_start(BlueScanApp* app) {
    app->hold = false;
    app->level = GovLevelCold;
    app->prev_level = GovLevelCold;
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->radio_ok = false;
    /* One retry after a short delay: a previous app may still be
     * releasing the radio when the view is entered. For the
     * internal device the start itself cannot fail on begin (see
     * blue_radio_start), so a retry here only helps a genuinely
     * busy or not-yet-ready radio. */
    for(int attempt = 0; attempt < 2 && !app->radio_ok; attempt++) {
        if(attempt > 0) furi_delay_ms(200);
        if(blue_radio_start(app)) {
            /* Antenna default: the external probe decides, unless
             * the user already picked INT/EXT in the menu — then
             * their choice wins and the probe never overrides it. */
            if(!app->antenna_manual) {
                app->antenna_ext = app->ext_detected;
            }
            blue_rebuild_steps(app);
            if(app->step_count == 0) {
                /* Region / HAL refused every frequency in this group. */
                app->radio_error = GovRadioNoFrequencies;
                blue_radio_stop(app);
                app->radio_ok = false;
            } else {
                app->radio_ok = true;
            }
        }
    }
    /* Push the model even on failure, so the error screen shows
     * the real failure (the timer never runs while the radio is
     * down, so nothing else would refresh it). */
    blue_push_model(app);
    if(app->radio_ok) {
        furi_timer_start(app->timer, furi_ms_to_ticks(BLUE_TIMER_MS));
    }
    return app->radio_ok;
}

static void blue_scan_enter(void* context) {
    blue_scan_start((BlueScanApp*)context);
}

static void blue_scan_exit(void* context) {
    BlueScanApp* app = context;
    furi_timer_stop(app->timer);
    blue_radio_stop(app);
}

static uint32_t blue_scan_previous(void* context) {
    (void)context;
    return GovViewMenu;
}

/* ------------------------------------------------------------------ */
/* Tune view (v1.3) — park on any frequency in 300-928 MHz           */
/* ------------------------------------------------------------------ */

static void blue_push_tune_model(BlueScanApp* app) {
    with_view_model(
        app->tune_view,
        GovTuneModel * model,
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
            model->antenna_ext = app->antenna_ext;
            model->ext_detected = app->ext_detected;
            model->threshold = app->threshold_dbm;
        },
        true);
}

/* Park the radio on a frequency the firmware has already accepted.
 * Same idle -> set -> flush -> RX order as blue_set_freq(). The
 * peak is per tuned frequency: it restarts here, so Pk shows the
 * strongest RSSI on the frequency currently parked on. */
static void blue_tune_set_freq(BlueScanApp* app, uint32_t freq_hz) {
    subghz_devices_idle(app->radio_dev);
    uint32_t actual = subghz_devices_set_frequency(app->radio_dev, freq_hz);
    subghz_devices_flush_rx(app->radio_dev);
    subghz_devices_set_rx(app->radio_dev);
    app->tune_freq_hz = actual;
    app->tune_target_hz = actual;
    app->cur_freq_hz = actual;
    app->peak_rssi = -120.0f;
}

/* Step to a target frequency, honouring the firmware's validity
 * check. If the direct target is refused, walk in the stepping
 * direction (by the current step size) to the nearest valid
 * frequency and park there instead — the radio is never parked
 * on a refused frequency. tune_invalid is set when the direct
 * target was refused (even though we skipped past it), and
 * tune_target_hz keeps the refused target so the screen can
 * show what was skipped. Returns true if the radio parked
 * somewhere (valid), false if no valid frequency exists in
 * that direction up to the band edge — then the radio stays
 * parked where it was and tune_invalid stays set. */
static bool blue_tune_apply(BlueScanApp* app, uint32_t target_hz, int direction) {
    uint32_t target = target_hz;
    if(target < BLUE_TUNE_MIN_HZ) target = BLUE_TUNE_MIN_HZ;
    if(target > BLUE_TUNE_MAX_HZ) target = BLUE_TUNE_MAX_HZ;
    app->tune_target_hz = target;
    if(blue_freq_valid(target, app)) {
        blue_tune_set_freq(app, target);
        app->tune_invalid = false;
        return true;
    }
    /* Direct target refused: walk in the stepping direction to
     * the nearest valid step. direction 0 (no step) walks up. */
    int dir = (direction != 0) ? direction : 1;
    uint32_t step = blue_tune_step_hz(app->tune_step_idx);
    int64_t f = (int64_t)target;
    while(true) {
        f += (int64_t)dir * (int64_t)step;
        if(f < (int64_t)BLUE_TUNE_MIN_HZ || f > (int64_t)BLUE_TUNE_MAX_HZ) break;
        if(blue_freq_valid((uint32_t)f, app)) {
            app->tune_invalid = true;
            blue_tune_set_freq(app, (uint32_t)f);
            /* blue_tune_set_freq overwrote tune_target_hz with the
             * parked frequency; restore the refused target so the
             * screen can show what was skipped. */
            app->tune_target_hz = target;
            return true;
        }
    }
    app->tune_invalid = true;
    return false;
}

/* Park on the starting frequency for Tune mode. If it is refused,
 * search forwards first, then backwards, for the nearest valid
 * frequency (same step size). Falls back to 433.92 MHz, which is
 * valid on every firmware's HAL ranges. */
static void blue_tune_resolve_start(BlueScanApp* app, uint32_t start_hz) {
    uint32_t step = blue_tune_step_hz(app->tune_step_idx);
    if(blue_tune_apply(app, start_hz, 1)) return;
    /* Forwards found nothing: try backwards from the start. */
    app->tune_target_hz = start_hz;
    int64_t f = (int64_t)start_hz;
    while(true) {
        f -= (int64_t)step;
        if(f < (int64_t)BLUE_TUNE_MIN_HZ) break;
        if(blue_freq_valid((uint32_t)f, app)) {
            app->tune_invalid = true;
            blue_tune_set_freq(app, (uint32_t)f);
            app->tune_target_hz = start_hz;
            return;
        }
    }
    /* Nothing valid either way (cannot happen with the stock HAL
     * ranges, but never leave the radio unparked): 433.92 MHz. */
    blue_tune_set_freq(app, BLUE_TUNE_DEFAULT_HZ);
    app->tune_invalid = false;
}

static bool blue_tune_start(BlueScanApp* app) {
    app->level = GovLevelCold;
    app->prev_level = GovLevelCold;
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->radio_ok = false;
    app->tune_locked = false;
    app->tune_invalid = false;
    for(int attempt = 0; attempt < 2 && !app->radio_ok; attempt++) {
        if(attempt > 0) furi_delay_ms(200);
        if(blue_radio_start(app)) {
            if(!app->antenna_manual) {
                app->antenna_ext = app->ext_detected;
            }
            /* Starting frequency: the last swept/held frequency
             * if there is one, otherwise 433.92 MHz. */
            uint32_t start = BLUE_TUNE_DEFAULT_HZ;
            if(app->hold_freq_hz != 0) {
                start = app->hold_freq_hz;
            } else if(app->cur_freq_hz != 0) {
                start = app->cur_freq_hz;
            }
            blue_tune_resolve_start(app, start);
            app->radio_ok = true;
        }
    }
    blue_push_tune_model(app);
    if(app->radio_ok) {
        furi_timer_start(app->timer, furi_ms_to_ticks(BLUE_TIMER_MS));
    }
    return app->radio_ok;
}

static void blue_tune_draw(Canvas* canvas, void* context) {
    GovTuneModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    if(!model->radio_ok) {
        /* Same three error screens as the scan view; OK retries. */
        switch(model->radio_error) {
        case GovRadioNoDevice:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO RADIO");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "No CC1101 found in");
            canvas_draw_str(canvas, 2, 36, "the radio registry.");
            canvas_draw_str(canvas, 2, 46, "Reboot the Flipper,");
            canvas_draw_str(canvas, 2, 56, "then try again.");
            break;
        case GovRadioNoFrequencies:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, 2, 14, "NO FREQUENCIES");
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str(canvas, 2, 26, "Region / HAL refused");
            canvas_draw_str(canvas, 2, 36, "every step in this");
            canvas_draw_str(canvas, 2, 46, "group. Try another");
            canvas_draw_str(canvas, 2, 56, "group, or enable UHF.");
            break;
        case GovRadioBeginFailed:
        case GovRadioOk:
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

    /* Line 1: parked frequency + band (the frequency the radio is
     * actually on — when a step was skipped, that is the nearest
     * valid frequency past the refused target, not the target). */
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    char freq_buf[24];
    blue_fmt_freq(freq_buf, sizeof(freq_buf), model->freq_hz);
    const GovBand* band = blue_band_for_freq(model->freq_hz);
    snprintf(buf, sizeof(buf), "%s %s", freq_buf, band ? band->short_name : "TUNE");
    canvas_draw_str(canvas, 2, 9, buf);
    if(model->muted) {
        canvas_draw_str(canvas, 104, 9, "MUTE");
    } else {
        canvas_draw_str(canvas, 104, 9, model->antenna_ext ? "EXT" : "INT");
    }

    /* Line 2: big proximity label. */
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 23, blue_level_label(model->level));

    /* Bar: RSSI -100..-30 dBm mapped to 0..122 px. */
    canvas_draw_frame(canvas, 2, 27, 124, 7);
    uint8_t fill = blue_rssi_to_bar(model->rssi, 122);
    if(fill > 0) canvas_draw_box(canvas, 3, 28, fill, 5);

    /* Line 3: RSSI + peak (peak is per tuned frequency here). */
    canvas_set_font(canvas, FontSecondary);
    char rssi_buf[16], peak_buf[16];
    blue_fmt_rssi(rssi_buf, sizeof(rssi_buf), model->rssi);
    blue_fmt_rssi(peak_buf, sizeof(peak_buf), model->peak);
    snprintf(buf, sizeof(buf), "RSSI %s   Pk %s", rssi_buf, peak_buf);
    canvas_draw_str(canvas, 2, 45, buf);

    /* Line 4: TUNE / LOCK + estimated range + antenna scale.
     * Same EST brackets as the scan screen (5 W reference,
     * feet close / miles far). */
    char range_buf[16];
    blue_range_estimate(range_buf, sizeof(range_buf), model->rssi, model->antenna_ext);
    snprintf(
        buf,
        sizeof(buf),
        "%s EST %s %s",
        model->locked ? "LOCK" : "TUNE",
        range_buf,
        model->antenna_ext ? "EXT" : "INT");
    canvas_draw_str(canvas, 2, 55, buf);

    /* Line 5: step size + what the keys do. While locked, only
     * OK (unlock) works — Up/Down/Left/Right are ignored. If the
     * last step skipped a refused frequency, say what it was. */
    if(model->invalid) {
        char target_buf[24];
        blue_fmt_freq(target_buf, sizeof(target_buf), model->target_hz);
        snprintf(buf, sizeof(buf), "INVALID %s skipped", target_buf);
        canvas_draw_str(canvas, 2, 64, buf);
    } else if(model->locked) {
        canvas_draw_str(canvas, 2, 64, "LOCKED - OK to unlock");
    } else {
        snprintf(buf, sizeof(buf), "STEP %s  U/D tune", blue_tune_step_label(model->step_idx));
        canvas_draw_str(canvas, 2, 64, buf);
    }
}

static bool blue_tune_input(InputEvent* event, void* context) {
    BlueScanApp* app = context;

    /* Radio failed to start: the only useful key is OK = retry. */
    if(!app->radio_ok) {
        bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
        if(press && event->key == InputKeyOk) {
            blue_tune_start(app);
            return true;
        }
        return false;
    }

    /* Long OK = mute toggle (works locked or not). */
    if(event->type == InputTypeLong && event->key == InputKeyOk) {
        app->muted = !app->muted;
        return true;
    }

    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;

    if(event->key == InputKeyOk) {
        /* OK locks / unlocks the tuned frequency. */
        app->tune_locked = !app->tune_locked;
        blue_push_tune_model(app);
        return true;
    }

    /* While locked, tuning keys do nothing until OK unlocks.
     * (Long OK mute and Back still work — they are handled
     * above / by the view's previous callback.) */
    if(app->tune_locked) return true;

    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        /* Step from the last target, not from the parked
         * frequency: after a skipped INVALID step the target
         * is the refused frequency, so the next press keeps
         * walking in the same direction instead of re-trying
         * the same refused step. */
        int dir = (event->key == InputKeyUp) ? 1 : -1;
        uint32_t target =
            blue_tune_step_freq(app->tune_target_hz, blue_tune_step_hz(app->tune_step_idx), dir);
        blue_tune_apply(app, target, dir);
        blue_push_tune_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        int dir = (event->key == InputKeyRight) ? 1 : -1;
        app->tune_step_idx = blue_tune_step_cycle(app->tune_step_idx, dir);
        blue_push_tune_model(app);
        return true;
    }
    return false;
}

static void blue_tune_enter(void* context) {
    BlueScanApp* app = context;
    app->tune_active = true;
    blue_tune_start(app);
}

static void blue_tune_exit(void* context) {
    BlueScanApp* app = context;
    app->tune_active = false;
    furi_timer_stop(app->timer);
    blue_radio_stop(app);
}

static uint32_t blue_tune_previous(void* context) {
    (void)context;
    return GovViewMenu;
}

/* ------------------------------------------------------------------ */
/* Hits + About text                                                   */
/* ------------------------------------------------------------------ */

static void blue_show_hits(BlueScanApp* app) {
    char* p = app->hits_text;
    size_t left = sizeof(app->hits_text);
    int n = snprintf(p, left, "Recent hits (last %d)\n\n", BLUE_MAX_HITS);
    p += n;
    left -= (size_t)n;

    if(app->hit_count == 0) {
        snprintf(
            p,
            left,
            "No hits yet.\n"
            "Start a scan and wait\n"
            "for a signal above\n"
            "threshold. Hits are\n"
            "also logged to SD:\n"
            "/ext/apps_data/\n"
            "blue_scan/hits.log\n");
        text_box_reset(app->text_box);
        text_box_set_text(app->text_box, app->hits_text);
        text_box_set_focus(app->text_box, TextBoxFocusStart);
        view_dispatcher_switch_to_view(app->view_dispatcher, GovViewInfo);
        return;
    }

    /* Newest first: walk the ring backwards from hit_next. */
    for(uint8_t i = 0; i < app->hit_count && left > 40; i++) {
        uint8_t idx = (uint8_t)((app->hit_next + BLUE_MAX_HITS - 1 - i) % BLUE_MAX_HITS);
        GovHit* hit = &app->hits[idx];
        char freq_buf[24];
        char rssi_buf[16];
        blue_fmt_freq(freq_buf, sizeof(freq_buf), hit->freq_hz);
        blue_fmt_rssi(rssi_buf, sizeof(rssi_buf), hit->peak_dbm);
        n = snprintf(
            p, left, "%s\n%s\n%s  peak %s\n\n", hit->time_str, freq_buf, hit->band_name, rssi_buf);
        if(n < 0) break;
        p += n;
        left -= (size_t)n;
    }

    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->hits_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, GovViewInfo);
}

static const char* blue_about_text = "BlueScan v1.5\n"
                                    "\n"
                                    "PASSIVE ONLY. Receive\n"
                                    "/ RSSI only. This app\n"
                                    "NEVER transmits. No\n"
                                    "jamming, no decryption,\n"
                                    "no P25 decode, no\n"
                                    "content. It only shows\n"
                                    "that energy is present\n"
                                    "on a frequency, and how\n"
                                    "strong it is.\n"
                                    "\n"
                                    "TUNE MODE (menu)\n"
                                    "Park on ANY frequency\n"
                                    "in 300-928 MHz, not\n"
                                    "just the sweep steps.\n"
                                    "Starts on the last\n"
                                    "swept/held frequency,\n"
                                    "or 433.92 MHz.\n"
                                    "Up/Down: step by the\n"
                                    "step size (hold to\n"
                                    "keep stepping).\n"
                                    "Left/Right: step size\n"
                                    "10 kHz / 100 kHz /\n"
                                    "1 MHz / 10 MHz.\n"
                                    "OK: LOCK the tuned\n"
                                    "frequency — tuning\n"
                                    "keys do nothing while\n"
                                    "locked. OK again to\n"
                                    "unlock. Long OK: mute.\n"
                                    "If a frequency is\n"
                                    "refused by the radio\n"
                                    "(stock HAL gaps like\n"
                                    "348-387 MHz), the\n"
                                    "screen shows INVALID\n"
                                    "and skips to the\n"
                                    "nearest valid step in\n"
                                    "that direction. At\n"
                                    "300 / 928 MHz it\n"
                                    "stops — never wraps.\n"
                                    "\n"
                                    "RANGE ESTIMATE\n"
                                    "On the scan screen:\n"
                                    "EST <100ft etc. Rough\n"
                                    "bracket for a strong\n"
                                    "5W handheld — NOT\n"
                                    "exact distance. A weak\n"
                                    "fob reads the same\n"
                                    "RSSI much closer.\n"
                                    "Menu Antenna INT/EXT\n"
                                    "picks the scale: EXT\n"
                                    "is ~3x INT. Walls and\n"
                                    "terrain move it too.\n"
                                    "\n"
                                    "BANDS SCANNED\n"
                                    "315 MHz spot\n"
                                    "380-400 DoD / Fed P25\n"
                                    "406-420 Federal\n"
                                    "433.92 MHz spot\n"
                                    "450-470 UHF PubSafe\n"
                                    "  / Fed (menu toggle)\n"
                                    "470-520 UHF T-Band\n"
                                    "  (menu toggle)\n"
                                    "764-776 700MHz PubSafe\n"
                                    "794-806 700MHz PubSafe\n"
                                    "851-869 800MHz Trunk\n"
                                    "902-928 ISM 900\n"
                                    "\n"
                                    "SCAN MODES (menu)\n"
                                    "SWEEP: steps in order.\n"
                                    "HOP: shuffled order,\n"
                                    "reshuffled every pass\n"
                                    "— catches hoppers a\n"
                                    "sequential sweep can\n"
                                    "miss. Same 30 ms/step.\n"
                                    "\n"
                                    "WHAT IT CANNOT DO\n"
                                    "VHF gov 138-174 MHz:\n"
                                    "out of range for the\n"
                                    "CC1101, not scanned.\n"
                                    "2.4 GHz: needs the\n"
                                    "WiFi devboard, not\n"
                                    "used here.\n"
                                    "RSSI is NOT distance,\n"
                                    "NOT identity, NOT\n"
                                    "direction, NOT content.\n"
                                    "Walls, terrain,\n"
                                    "antennas and transmit\n"
                                    "power move the numbers.\n"
                                    "Stock HAL only allows\n"
                                    "300-348 / 387-464 /\n"
                                    "779-928 MHz, so 470-520\n"
                                    "and 764-776 are\n"
                                    "REFUSED on stock: the\n"
                                    "scan screen shows SKIP\n"
                                    "n and those steps are\n"
                                    "never scanned. On\n"
                                    "Unleashed / wider HAL\n"
                                    "they scan. The band is\n"
                                    "in the app — the\n"
                                    "firmware is the limit.\n"
                                    "200 kHz steps can miss\n"
                                    "a narrow signal sitting\n"
                                    "between steps.\n"
                                    "\n"
                                    "CONTROLS\n"
                                    "OK: hold / resume\n"
                                    "Long OK: mute beeps\n"
                                    "Menu Beep: ON/OFF\n"
                                    "does the same thing\n"
                                    "Left/Right: band group\n"
                                    "Up/Down: threshold\n"
                                    "  -95..-55 dBm, def -85\n"
                                    "Auto-hold at -60 dBm\n"
                                    "(HOT) and above.\n"
                                    "Beep speeds up as the\n"
                                    "signal gets stronger.\n"
                                    "Vibration on HOT and\n"
                                    "VERY CLOSE.\n"
                                    "Menu: Exit releases\n"
                                    "the radio cleanly.\n"
                                    "Antenna INT/EXT: the\n"
                                    "range scale. EXT is\n"
                                    "picked automatically\n"
                                    "if a CC1101 is found,\n"
                                    "until you change it.\n"
                                    "App still scans with\n"
                                    "the internal radio.\n"
                                    "Pk = strongest RSSI\n"
                                    "this pass / hold.\n"
                                    "\n"
                                    "IF IT SAYS BUSY\n"
                                    "v1.0 always said this\n"
                                    "by mistake (begin() is\n"
                                    "a no-op for internal).\n"
                                    "Fixed in v1.1. If it\n"
                                    "still says so: close\n"
                                    "SubGHz apps, remove\n"
                                    "external modules,\n"
                                    "reboot the Flipper.\n"
                                    "\n"
                                    "LOG\n"
                                    "Hits go to SD:\n"
                                    "/ext/apps_data/\n"
                                    "blue_scan/hits.log\n"
                                    "\n"
                                    "TESTED v1.1 on real\n"
                                    "hardware Dec 1 2026:\n"
                                    "413.099 MHz Federal,\n"
                                    "SIGNAL, -80 dBm.\n"
                                    "v1.2 adds the range\n"
                                    "estimate + Peak fix.\n"
                                    "v1.3 adds Tune mode:\n"
                                    "hold any frequency\n"
                                    "in 300-928 MHz.\n"
                                    "v1.5 adds 470-520 MHz:\n"
                                    "old 450-512 split into\n"
                                    "450-470 + 470-520, same\n"
                                    "UHF toggle, SKIP count\n"
                                    "on the scan screen.\n"
                                    "v1.4 adds Beep ON/OFF\n"
                                    "in the menu. Beep OFF\n"
                                    "silences Scan + Tune\n"
                                    "beeps, any level.\n"
                                    "Vibration still works.\n"
                                    "Long OK still toggles\n"
                                    "the same setting.\n";

static void blue_show_about(BlueScanApp* app) {
    app->info_return_view = GovViewMenu;
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, blue_about_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, GovViewInfo);
}

static uint32_t blue_info_previous(void* context) {
    BlueScanApp* app = context;
    return app->info_return_view;
}

/* ------------------------------------------------------------------ */
/* Menu + dispatcher                                                   */
/* ------------------------------------------------------------------ */

/* Keep the toggle items' labels in step with the state, so the
 * menu itself shows what is on: "450-520 MHz: ON" / "Scan: HOP"
 * / "Antenna: EXT". */
static void blue_update_menu_labels(BlueScanApp* app) {
    char buf[32];
    snprintf(buf, sizeof(buf), "450-520 MHz: %s", app->uhf_enabled ? "ON" : "OFF");
    submenu_change_item_label(app->submenu, BLUE_MENU_UHF, buf);
    snprintf(buf, sizeof(buf), "Scan: %s", blue_mode_label(app->scan_mode));
    submenu_change_item_label(app->submenu, BLUE_MENU_MODE, buf);
    snprintf(buf, sizeof(buf), "Antenna: %s", app->antenna_ext ? "EXT" : "INT");
    submenu_change_item_label(app->submenu, BLUE_MENU_ANTENNA, buf);
    /* v1.4: the beep label reads the same `muted` flag Long OK
     * toggles, so the menu always shows the real state — "Beep:
     * ON" means beeps sound, "Beep: OFF" means silent (MUTE on
     * the scan/tune screens). Default ON. */
    snprintf(buf, sizeof(buf), "Beep: %s", blue_beep_label(app->muted));
    submenu_change_item_label(app->submenu, BLUE_MENU_BEEP, buf);
}

static void blue_submenu_callback(void* context, uint32_t index) {
    BlueScanApp* app = context;
    if(index == BLUE_MENU_SCAN) {
        view_dispatcher_switch_to_view(app->view_dispatcher, GovViewScan);
    } else if(index == BLUE_MENU_TUNE) {
        view_dispatcher_switch_to_view(app->view_dispatcher, GovViewTune);
    } else if(index == BLUE_MENU_UHF) {
        app->uhf_enabled = !app->uhf_enabled;
        blue_update_menu_labels(app);
    } else if(index == BLUE_MENU_MODE) {
        app->scan_mode = (BlueScanMode)((app->scan_mode + 1) % BlueScanModeCount);
        blue_update_menu_labels(app);
    } else if(index == BLUE_MENU_ANTENNA) {
        /* Range-estimate scale: INT = internal PCB antenna,
         * EXT = external CC1101 + real antenna (~3x the range).
         * Once the user picks, the probe stops overriding it. */
        app->antenna_ext = !app->antenna_ext;
        app->antenna_manual = true;
        blue_update_menu_labels(app);
    } else if(index == BLUE_MENU_BEEP) {
        /* v1.4: explicit beep off. Toggles the SAME `muted`
         * flag Long OK toggles in Scan/Tune, so the two can
         * never disagree. Beep OFF = no beeps at all in Scan
         * or Tune, any level, including auto-hold. Vibration
         * on HOT+ is untouched (blue_beep_and_vibro only gates
         * the beep on `muted`). */
        app->muted = !app->muted;
        blue_update_menu_labels(app);
    } else if(index == BLUE_MENU_HITS) {
        blue_show_hits(app);
    } else if(index == BLUE_MENU_ABOUT) {
        blue_show_about(app);
    } else if(index == BLUE_MENU_EXIT) {
        /* Ends view_dispatcher_run(); blue_scan_app_free() then
         * stops the timer and releases the radio. */
        view_dispatcher_stop(app->view_dispatcher);
    }
}

static bool blue_navigation_callback(void* context) {
    (void)context;
    /* Returning false is what makes the dispatcher stop: v1.0
     * returned true here, so Back from the menu never exited
     * the app at all. With false, Back from the menu runs the
     * same free path as the Exit item. */
    return false;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / entry point                                          */
/* ------------------------------------------------------------------ */

static BlueScanApp* blue_scan_app_alloc(void) {
    BlueScanApp* app = malloc(sizeof(BlueScanApp));
    memset(app, 0, sizeof(BlueScanApp));
    app->group = GovGroupAll;
    app->threshold_dbm = BLUE_THRESHOLD_DEFAULT_DBM;
    app->muted = false;
    app->uhf_enabled = true; /* 450-520 MHz in the sweep by default */
    app->scan_mode = BlueScanModeSweep;
    app->tune_step_idx = 1; /* Tune step default: 100 kHz */
    app->tune_freq_hz = 0;
    app->tune_target_hz = 0;
    app->radio_error = GovRadioOk;
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->last_hit_freq = 0;
    app->last_hit_peak = -120.0f;
    app->info_return_view = GovViewMenu;

    app->gui = furi_record_open(RECORD_GUI);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->storage = furi_record_open(RECORD_STORAGE);

    subghz_devices_init();

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, blue_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    submenu_add_item(app->submenu, "Start Scan", BLUE_MENU_SCAN, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "Tune Frequency", BLUE_MENU_TUNE, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "450-520 MHz: ON", BLUE_MENU_UHF, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "Scan: SWEEP", BLUE_MENU_MODE, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "Antenna: INT", BLUE_MENU_ANTENNA, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "Beep: ON", BLUE_MENU_BEEP, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "Recent Hits", BLUE_MENU_HITS, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "About & Limits", BLUE_MENU_ABOUT, blue_submenu_callback, app);
    submenu_add_item(app->submenu, "Exit", BLUE_MENU_EXIT, blue_submenu_callback, app);
    submenu_set_header(app->submenu, "BlueScan");
    view_dispatcher_add_view(app->view_dispatcher, GovViewMenu, submenu_get_view(app->submenu));

    /* Scan view. */
    app->scan_view = view_alloc();
    view_allocate_model(app->scan_view, ViewModelTypeLocking, sizeof(BlueScanModel));
    with_view_model(app->scan_view, BlueScanModel * model, { model->app = app; }, false);
    view_set_context(app->scan_view, app);
    view_set_draw_callback(app->scan_view, blue_scan_draw);
    view_set_input_callback(app->scan_view, blue_scan_input);
    view_set_previous_callback(app->scan_view, blue_scan_previous);
    view_set_enter_callback(app->scan_view, blue_scan_enter);
    view_set_exit_callback(app->scan_view, blue_scan_exit);
    view_dispatcher_add_view(app->view_dispatcher, GovViewScan, app->scan_view);

    /* Tune view. */
    app->tune_view = view_alloc();
    view_allocate_model(app->tune_view, ViewModelTypeLocking, sizeof(GovTuneModel));
    with_view_model(app->tune_view, GovTuneModel * model, { model->app = app; }, false);
    view_set_context(app->tune_view, app);
    view_set_draw_callback(app->tune_view, blue_tune_draw);
    view_set_input_callback(app->tune_view, blue_tune_input);
    view_set_previous_callback(app->tune_view, blue_tune_previous);
    view_set_enter_callback(app->tune_view, blue_tune_enter);
    view_set_exit_callback(app->tune_view, blue_tune_exit);
    view_dispatcher_add_view(app->view_dispatcher, GovViewTune, app->tune_view);

    /* Text box view, shared by Hits and About. */
    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_set_previous_callback(text_box_get_view(app->text_box), blue_info_previous);
    view_dispatcher_add_view(app->view_dispatcher, GovViewInfo, text_box_get_view(app->text_box));

    app->timer = furi_timer_alloc(blue_timer_callback, FuriTimerTypePeriodic, app);

    return app;
}

static void blue_scan_app_free(BlueScanApp* app) {
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
    blue_radio_stop(app);
    subghz_devices_deinit();

    view_dispatcher_remove_view(app->view_dispatcher, GovViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, GovViewScan);
    view_dispatcher_remove_view(app->view_dispatcher, GovViewTune);
    view_dispatcher_remove_view(app->view_dispatcher, GovViewInfo);
    submenu_free(app->submenu);
    view_free(app->scan_view);
    view_free(app->tune_view);
    text_box_free(app->text_box);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t blue_scan_app(void* p) {
    (void)p;
    BlueScanApp* app = blue_scan_app_alloc();
    view_dispatcher_switch_to_view(app->view_dispatcher, GovViewMenu);
    view_dispatcher_run(app->view_dispatcher);
    blue_scan_app_free(app);
    return 0;
}
