/*
 * key_backup.c — "Key Backup" Flipper Zero app (.fap, uFBT).
 *
 * Backs up ANTHONY'S OWN car key fob and garage remote, so losing
 * the physical one is not a disaster. Read a remote over SubGHz
 * with the stock decoder, save it as a stock .sub file (+ a .txt
 * sidecar with name/kind/protocol/class), list it under My Keys,
 * and emulate (transmit) it back with a double-confirm.
 *
 * HONEST LIMITS (also in the README and the About screen):
 *  - Remote buttons ONLY. The car immobilizer transponder is a
 *    separate chip and is NOT backed up — a saved remote alone
 *    will not start a car whose immobilizer does not already
 *    recognise a key. Programming a new immobilizer key needs
 *    the dealer PIN / manufacturer tool. This app does not do that.
 *  - Rolling codes (most modern cars, most garage openers): one
 *    captured code will NOT work twice. The stock decoder names
 *    the protocol and its type (Static = fixed, Dynamic = rolling);
 *    only Fixed replays reliably. A Rolling capture is still saved
 *    as a backup for reference / protocol ID, and the screen says
 *    so in plain language before you rely on it.
 *  - Your own keys only. Do not read, save or transmit anyone
 *    else's remote.
 *
 * Radio path (verified against SDK 1.5.1 / API 88.2 headers):
 *  - RX: stock SubGhzWorker (async RX) feeding the stock
 *    SubGhzReceiver, with the stock protocol registry
 *    (subghz_protocol_registry). The receiver callback gives the
 *    decoded protocol name + type + decoded string. Nothing here
 *    is a rolling-code cracker — the stock decoders do the work.
 *  - Save: stock decoder serialize into a stock .sub file
 *    ("Flipper SubGhz Key File"), so the stock SubGHz app can
 *    also open the backup.
 *  - TX (emulate): stock SubGhzTransmitter deserializing that
 *    same .sub file, async TX via the CC1101. Only ever transmits
 *    a backup Anthony saved himself, only after two OK presses.
 *  - Radio start follows the BlueScan v1.1 lesson: begin()'s
 *    return is ignored for the internal CC1101 (its interconnect
 *    .begin is NULL, so begin() always returns false for it).
 *  - Stock HAL ranges apply: 300-348 / 387-464 / 779-928 MHz.
 *    390 MHz garage is inside 387-464, 315 and 433.92 are fine.
 */
#include <furi.h>
#include <furi_hal_rtc.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_box.h>
#include <gui/modules/text_input.h>
#include <gui/canvas.h>
#include <lib/datetime/datetime.h>
#include <lib/subghz/devices/cc1101_int/cc1101_int_interconnect.h>
#include <lib/subghz/devices/devices.h>
#include <lib/subghz/devices/preset.h>
#include <lib/subghz/environment.h>
#include <lib/subghz/receiver.h>
#include <lib/subghz/transmitter.h>
#include <lib/subghz/subghz_worker.h>
#include <lib/subghz/subghz_protocol_registry.h>
#include <lib/subghz/types.h>
#include <lib/flipper_format/flipper_format.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>
#include <string.h>

#include "key_logic.h"
#include "hub_logic.h"

#define TAG             "KeyBackup"
#define KEY_TIMER_MS    50
#define KEY_DATA_DIR    "/ext/apps_data/key_backup"
#define KEY_MAX_KEYS    20
#define KEY_DECODED_MAX 160

typedef enum {
    KeyViewSplash,
    KeyViewMenu,
    KeyViewRead,
    KeyViewDetail,
    KeyViewKeys,
    KeyViewKeyDetail,
    KeyViewName,
    KeyViewInfo,
} KeyView;

typedef enum {
    KeyRadioOk,
    KeyRadioNoDevice,
    KeyRadioBeginFailed,
} KeyRadioError;

#define KEY_MENU_CAR    0
#define KEY_MENU_GARAGE 1
#define KEY_MENU_ANY    2
#define KEY_MENU_KEYS   3
#define KEY_MENU_DEMO   4
#define KEY_MENU_SOUND  5
#define KEY_MENU_ABOUT  6
#define KEY_MENU_EXIT   7

/* Modulation presets for the read screen. Names are the stock
 * .sub Preset strings. */
static const char* key_preset_names[4] = {"AM650", "AM270", "FM238", "FM476"};
static const FuriHalSubGhzPreset key_preset_ids[4] = {
    FuriHalSubGhzPresetOok650Async,
    FuriHalSubGhzPresetOok270Async,
    FuriHalSubGhzPreset2FSKDev238Async,
    FuriHalSubGhzPreset2FSKDev476Async,
};

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    Submenu* keys_submenu;
    TextBox* text_box;
    TextInput* text_input;
    View* splash_view;
    View* read_view;
    View* detail_view;
    View* keydetail_view;
    FuriTimer* timer;
    NotificationApp* notification;
    Storage* storage;
    HubState* hub; /* shared hub state: global beep setting */

    SubGhzEnvironment* env;
    SubGhzReceiver* receiver;
    SubGhzWorker* worker;
    const SubGhzDevice* radio_dev;
    bool radio_on;
    bool radio_ok;
    KeyRadioError radio_error;

    KeyKind kind; /* flow kind for the current read */
    size_t freq_idx;
    size_t preset_idx;
    bool muted;

    /* Live read state. captured is set by the receiver callback
     * (worker thread); the timer is the only thing that acts on
     * it, so the UI thread never races the decoder. */
    volatile bool captured;
    volatile bool announced;
    SubGhzProtocolDecoderBase* decoder_base;
    char proto[KEY_PROTO_MAX + 1];
    bool is_dynamic;
    char decoded[KEY_DECODED_MAX + 1];
    KeyClassification classification;
    float cur_rssi;
    float peak_rssi;
    uint32_t cap_freq_hz;
    bool demo; /* this capture is the simulated demo one */

    /* Save flow. */
    char name_buf[KEY_NAME_MAX + 1];
    char save_msg[96];
    bool save_done;
    bool renaming; /* TextInput is open for a rename, not a save */

    /* My Keys list. */
    KeyMeta keys[KEY_MAX_KEYS];
    uint8_t key_count;
    int8_t selected_key;
    bool keys_warn_shown; /* "only your own keys" shown once */

    /* Key detail / emulate. */
    bool armed;
    bool sent;
    bool delete_armed;
    char status_msg[96];

    KeyView info_return_view;
} KeyBackupApp;

/* ------------------------------------------------------------------ */
/* Models                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    KeyBackupApp* app;
    uint32_t freq_hz;
    size_t preset_idx;
    float rssi;
    float peak;
    bool captured;
    bool radio_ok;
    KeyRadioError radio_error;
    KeyKind kind;
    char proto[KEY_PROTO_MAX + 1];
    char cls_label[16];
    char warning[64];
    bool demo;
} KeyReadModel;

typedef struct {
    KeyBackupApp* app;
    char name[KEY_NAME_MAX + 1];
    KeyKind kind;
    char proto[KEY_PROTO_MAX + 1];
    uint32_t freq_hz;
    char cls_label[16];
    char warning[64];
    char decoded[KEY_DECODED_MAX + 1];
    bool saved;
    char save_msg[96];
    bool demo;
} KeyDetailModel;

typedef struct {
    KeyBackupApp* app;
    KeyMeta meta;
    bool armed;
    bool sent;
    bool delete_armed;
    char status_msg[96];
} KeyKeyDetailModel;

/* ------------------------------------------------------------------ */
/* Radio helpers                                                       */
/* ------------------------------------------------------------------ */

static const char* key_preset_name(size_t idx) {
    if(idx >= 4) idx = 0;
    return key_preset_names[idx];
}

static FuriHalSubGhzPreset key_preset_id(size_t idx) {
    if(idx >= 4) idx = 0;
    return key_preset_ids[idx];
}

static bool key_radio_start_rx(KeyBackupApp* app, uint32_t freq_hz) {
    app->radio_error = KeyRadioOk;
    app->radio_dev = NULL;
    app->radio_dev = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
    if(app->radio_dev == NULL) {
        app->radio_error = KeyRadioNoDevice;
        return false;
    }
    const SubGhzDevice* dev = app->radio_dev;
    /* begin() always returns false for the internal CC1101 — see
     * the file header (BlueScan v1.1 lesson). Ignore the return. */
    (void)subghz_devices_begin(dev);
    subghz_devices_reset(dev);
    subghz_devices_idle(dev);
    subghz_devices_load_preset(dev, key_preset_id(app->preset_idx), NULL);
    subghz_devices_idle(dev);
    uint32_t actual = subghz_devices_set_frequency(dev, freq_hz);
    (void)actual;
    subghz_devices_flush_rx(dev);
    /* Stock worker path: async RX feeds the SubGhzWorker, whose
     * pair callback feeds the stock receiver/decoder. */
    subghz_devices_start_async_rx(dev, subghz_worker_rx_callback, app->worker);
    subghz_worker_start(app->worker);
    app->radio_on = true;
    return true;
}

static void key_radio_stop(KeyBackupApp* app) {
    if(app->radio_on && app->radio_dev != NULL) {
        subghz_worker_stop(app->worker);
        subghz_devices_stop_async_rx(app->radio_dev);
        subghz_devices_idle(app->radio_dev);
        subghz_devices_sleep(app->radio_dev);
        subghz_devices_end(app->radio_dev);
        app->radio_on = false;
    }
    app->radio_dev = NULL;
}

/* ------------------------------------------------------------------ */
/* Receiver callbacks (worker thread — only stash data, never UI)     */
/* ------------------------------------------------------------------ */

static void key_pair_callback(void* context, bool level, uint32_t duration) {
    KeyBackupApp* app = context;
    if(app->receiver != NULL) {
        subghz_receiver_decode(app->receiver, level, duration);
    }
}

static void key_rx_callback(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* decoder_base,
    void* context) {
    (void)receiver;
    KeyBackupApp* app = context;
    if(app->captured || decoder_base == NULL || decoder_base->protocol == NULL) return;
    app->decoder_base = decoder_base;
    snprintf(
        app->proto,
        sizeof(app->proto),
        "%s",
        decoder_base->protocol->name ? decoder_base->protocol->name : "?");
    app->is_dynamic = (decoder_base->protocol->type == SubGhzProtocolTypeDynamic);
    FuriString* str = furi_string_alloc();
    if(subghz_protocol_decoder_base_get_string(decoder_base, str)) {
        snprintf(app->decoded, sizeof(app->decoded), "%s", furi_string_get_cstr(str));
    } else {
        snprintf(app->decoded, sizeof(app->decoded), "(no decoded text)");
    }
    furi_string_free(str);
    app->classification = key_classify(app->proto, app->is_dynamic);
    app->cap_freq_hz = key_preset_freq(app->freq_idx);
    app->captured = true;
}

/* ------------------------------------------------------------------ */
/* Storage: sidecar + .sub save / list / delete                        */
/* ------------------------------------------------------------------ */

static void key_build_sub_path(const char* filename, char* out, size_t size) {
    snprintf(out, size, "%s/%s", KEY_DATA_DIR, filename);
}

static void key_build_txt_path(const char* filename, char* out, size_t size) {
    char side[KEY_FILENAME_MAX + 1];
    if(key_sidecar_filename(filename, side, sizeof(side))) {
        snprintf(out, size, "%s/%s", KEY_DATA_DIR, side);
    } else {
        snprintf(out, size, "%s/%s", KEY_DATA_DIR, filename);
    }
}

/* Write the .txt sidecar next to a saved .sub. */
static bool key_write_sidecar(KeyBackupApp* app, const char* filename) {
    char path[96];
    key_build_txt_path(filename, path, sizeof(path));
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    char date[12];
    snprintf(date, sizeof(date), "%02u-%02u", dt.month, dt.day);
    char meta[256];
    key_render_meta(
        meta,
        sizeof(meta),
        app->name_buf,
        app->kind,
        app->proto,
        app->cap_freq_hz,
        app->classification.cls,
        date);
    File* file = storage_file_alloc(app->storage);
    bool ok = false;
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        ok = storage_file_write(file, meta, strlen(meta)) == strlen(meta);
        storage_file_close(file);
    }
    storage_file_free(file);
    return ok;
}

/* Rewrite a sidecar file from a KeyMeta (used by rename: the
 * Name= line must match the new filename, other fields stay). */
static bool key_write_meta_file(KeyBackupApp* app, const char* path, const KeyMeta* meta) {
    char text[256];
    key_render_meta(
        text,
        sizeof(text),
        meta->name,
        meta->kind,
        meta->protocol,
        meta->freq_hz,
        meta->cls,
        meta->date);
    File* file = storage_file_alloc(app->storage);
    bool ok = false;
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        ok = storage_file_write(file, text, strlen(text)) == strlen(text);
        storage_file_close(file);
    }
    storage_file_free(file);
    return ok;
}

/* Save the captured decoder as a stock .sub file. Returns true on
 * success. Demo captures (no decoder) are written manually as a
 * fixed Princeton .sub — the demo signal is a known fixed code. */
static bool key_save_capture(KeyBackupApp* app, const char* filename) {
    char path[96];
    key_build_sub_path(filename, path, sizeof(path));
    storage_simply_mkdir(app->storage, KEY_DATA_DIR);
    FlipperFormat* ff = flipper_format_file_alloc(app->storage);
    bool ok = false;
    if(flipper_format_file_open_new(ff, path)) {
        if(app->demo || app->decoder_base == NULL) {
            /* Demo: manual fixed-code Princeton .sub. */
            uint32_t freq = app->cap_freq_hz;
            uint32_t bit = 24;
            uint32_t te = 400;
            uint8_t key[3] = {0xAA, 0xBB, 0xCC};
            ok = flipper_format_write_header_cstr(
                ff, SUBGHZ_KEY_FILE_TYPE, SUBGHZ_KEY_FILE_VERSION);
            ok = ok && flipper_format_write_uint32(ff, "Frequency", &freq, 1);
            ok = ok && flipper_format_write_string_cstr(ff, "Preset", "AM650");
            ok = ok && flipper_format_write_string_cstr(ff, "Protocol", "Princeton");
            ok = ok && flipper_format_write_uint32(ff, "Bit", &bit, 1);
            ok = ok && flipper_format_write_hex(ff, "Key", key, 3);
            ok = ok && flipper_format_write_uint32(ff, "TE", &te, 1);
        } else {
            SubGhzRadioPreset preset = {
                .name = furi_string_alloc_set_str(key_preset_name(app->preset_idx)),
                .frequency = app->cap_freq_hz,
                .data = NULL,
                .data_size = 0,
            };
            ok = flipper_format_write_header_cstr(
                ff, SUBGHZ_KEY_FILE_TYPE, SUBGHZ_KEY_FILE_VERSION);
            if(ok) {
                ok =
                    (subghz_protocol_decoder_base_serialize(app->decoder_base, ff, &preset) ==
                     SubGhzProtocolStatusOk);
            }
            furi_string_free(preset.name);
        }
        flipper_format_file_close(ff);
    }
    flipper_format_free(ff);
    if(!ok) return false;
    return key_write_sidecar(app, filename);
}

/* Read one sidecar file into a KeyMeta. */
static bool key_read_sidecar(KeyBackupApp* app, const char* txt_name, KeyMeta* out) {
    char path[96];
    snprintf(path, sizeof(path), "%s/%s", KEY_DATA_DIR, txt_name);
    File* file = storage_file_alloc(app->storage);
    bool ok = false;
    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char buf[512];
        size_t n = storage_file_read(file, buf, sizeof(buf) - 1);
        buf[n] = '\0';
        ok = key_parse_meta(buf, out);
        storage_file_close(file);
    }
    storage_file_free(file);
    if(ok) {
        /* The .sub filename is the sidecar stem + ".sub". */
        size_t len = strlen(txt_name);
        if(len >= 5 && len - 4 < sizeof(out->filename)) {
            memcpy(out->filename, txt_name, len - 4);
            memcpy(out->filename + len - 4, ".sub", 5);
        }
    }
    return ok;
}

static void key_refresh_list(KeyBackupApp* app) {
    app->key_count = 0;
    storage_simply_mkdir(app->storage, KEY_DATA_DIR);
    File* dir = storage_file_alloc(app->storage);
    if(!storage_dir_open(dir, KEY_DATA_DIR)) {
        storage_file_free(dir);
        return;
    }
    FileInfo info;
    char name[64];
    while(app->key_count < KEY_MAX_KEYS && storage_dir_read(dir, &info, name, sizeof(name))) {
        size_t len = strlen(name);
        if(len > 4 && strcmp(name + len - 4, ".txt") == 0) {
            KeyMeta* meta = &app->keys[app->key_count];
            if(key_read_sidecar(app, name, meta)) app->key_count++;
        }
    }
    storage_file_close(dir);
    storage_file_free(dir);
}

static bool key_delete_backup(KeyBackupApp* app, const KeyMeta* meta) {
    char sub[96], txt[96];
    key_build_sub_path(meta->filename, sub, sizeof(sub));
    key_build_txt_path(meta->filename, txt, sizeof(txt));
    bool ok = true;
    if(storage_common_exists(app->storage, sub)) {
        ok = (storage_common_remove(app->storage, sub) == FSE_OK);
    }
    if(storage_common_exists(app->storage, txt)) {
        ok = (storage_common_remove(app->storage, txt) == FSE_OK) && ok;
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* Emulate (TX) — only ever a backup Anthony saved himself, only     */
/* after two OK presses in the key detail view.                        */
/* ------------------------------------------------------------------ */

static bool key_tx_preset_from_name(const char* name, FuriHalSubGhzPreset* out) {
    if(name == NULL) return false;
    if(strcmp(name, "AM270") == 0) {
        *out = FuriHalSubGhzPresetOok270Async;
        return true;
    }
    if(strcmp(name, "FM238") == 0) {
        *out = FuriHalSubGhzPreset2FSKDev238Async;
        return true;
    }
    if(strcmp(name, "FM476") == 0) {
        *out = FuriHalSubGhzPreset2FSKDev476Async;
        return true;
    }
    *out = FuriHalSubGhzPresetOok650Async; /* AM650 + unknown -> AM650 */
    return true;
}

/* Returns a short status string in `status` (always set). */
static void key_emulate(KeyBackupApp* app, const KeyMeta* meta, char* status, size_t status_size) {
    char sub[96];
    key_build_sub_path(meta->filename, sub, sizeof(sub));
    snprintf(status, status_size, "No file");
    FlipperFormat* ff = flipper_format_file_alloc(app->storage);
    if(!flipper_format_file_open_existing(ff, sub)) {
        flipper_format_free(ff);
        return;
    }
    FuriString* tmp = furi_string_alloc();
    char proto[KEY_PROTO_MAX + 1] = "";
    char preset_name[16] = "AM650";
    uint32_t freq = meta->freq_hz;
    if(flipper_format_read_string(ff, "Protocol", tmp)) {
        snprintf(proto, sizeof(proto), "%s", furi_string_get_cstr(tmp));
    }
    if(flipper_format_read_string(ff, "Preset", tmp)) {
        snprintf(preset_name, sizeof(preset_name), "%s", furi_string_get_cstr(tmp));
    }
    uint32_t f = 0;
    if(flipper_format_read_uint32(ff, "Frequency", &f, 1) && f != 0) freq = f;
    furi_string_free(tmp);

    if(proto[0] == '\0') {
        flipper_format_file_close(ff);
        flipper_format_free(ff);
        snprintf(status, status_size, "Bad file / freq");
        return;
    }

    SubGhzTransmitter* tx = subghz_transmitter_alloc_init(app->env, proto);
    if(tx == NULL) {
        flipper_format_file_close(ff);
        flipper_format_free(ff);
        snprintf(status, status_size, "No encoder");
        return;
    }
    flipper_format_rewind(ff);
    SubGhzProtocolStatus st = subghz_transmitter_deserialize(tx, ff);
    flipper_format_file_close(ff);
    flipper_format_free(ff);
    if(st != SubGhzProtocolStatusOk) {
        subghz_transmitter_free(tx);
        snprintf(status, status_size, "Decode failed");
        return;
    }

    /* Radio: same start order as RX, then async TX with the
     * transmitter yield callback. */
    const SubGhzDevice* dev = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
    if(dev == NULL || !subghz_devices_is_frequency_valid(dev, freq)) {
        subghz_transmitter_free(tx);
        snprintf(status, status_size, "No radio / freq");
        return;
    }
    FuriHalSubGhzPreset preset_id;
    key_tx_preset_from_name(preset_name, &preset_id);
    (void)subghz_devices_begin(dev);
    subghz_devices_reset(dev);
    subghz_devices_idle(dev);
    subghz_devices_load_preset(dev, preset_id, NULL);
    subghz_devices_idle(dev);
    subghz_devices_set_frequency(dev, freq);
    subghz_devices_flush_tx(dev);
    bool started = subghz_devices_start_async_tx(dev, subghz_transmitter_yield, tx);
    if(!started) {
        subghz_transmitter_free(tx);
        subghz_devices_idle(dev);
        subghz_devices_sleep(dev);
        subghz_devices_end(dev);
        snprintf(status, status_size, "TX failed");
        return;
    }
    /* Wait for the upload to finish (a remote burst is short). */
    for(int i = 0; i < 100; i++) {
        if(subghz_devices_is_async_complete_tx(dev)) break;
        furi_delay_ms(50);
    }
    subghz_devices_stop_async_tx(dev);
    subghz_transmitter_stop(tx);
    subghz_transmitter_free(tx);
    subghz_devices_idle(dev);
    subghz_devices_sleep(dev);
    subghz_devices_end(dev);
    snprintf(status, status_size, "SENT");
}

/* ------------------------------------------------------------------ */
/* Timer + model pushes                                                */
/* ------------------------------------------------------------------ */

static void key_name_entered(void* context);

static const NotificationSequence key_seq_beep = {
    &message_note_c6,
    &message_delay_50,
    &message_sound_off,
    NULL,
};

static void key_push_read_model(KeyBackupApp* app) {
    with_view_model(
        app->read_view,
        KeyReadModel * model,
        {
            model->freq_hz = key_preset_freq(app->freq_idx);
            model->preset_idx = app->preset_idx;
            model->rssi = app->cur_rssi;
            model->peak = app->peak_rssi;
            model->captured = app->captured;
            model->radio_ok = app->radio_ok;
            model->radio_error = app->radio_error;
            model->kind = app->kind;
            snprintf(model->proto, sizeof(model->proto), "%s", app->proto);
            snprintf(model->cls_label, sizeof(model->cls_label), "%s", app->classification.label);
            snprintf(model->warning, sizeof(model->warning), "%s", app->classification.warning);
            model->demo = app->demo;
        },
        true);
}

static void key_push_detail_model(KeyBackupApp* app) {
    with_view_model(
        app->detail_view,
        KeyDetailModel * model,
        {
            snprintf(model->name, sizeof(model->name), "%s", app->name_buf);
            model->kind = app->kind;
            snprintf(model->proto, sizeof(model->proto), "%s", app->proto);
            model->freq_hz = app->cap_freq_hz;
            snprintf(model->cls_label, sizeof(model->cls_label), "%s", app->classification.label);
            snprintf(model->warning, sizeof(model->warning), "%s", app->classification.warning);
            snprintf(model->decoded, sizeof(model->decoded), "%s", app->decoded);
            model->saved = app->save_done;
            snprintf(model->save_msg, sizeof(model->save_msg), "%s", app->save_msg);
            model->demo = app->demo;
        },
        true);
}

static void key_push_keydetail_model(KeyBackupApp* app) {
    with_view_model(
        app->keydetail_view,
        KeyKeyDetailModel * model,
        {
            if(app->selected_key >= 0 && app->selected_key < app->key_count) {
                model->meta = app->keys[app->selected_key];
            }
            model->armed = app->armed;
            model->sent = app->sent;
            model->delete_armed = app->delete_armed;
            snprintf(model->status_msg, sizeof(model->status_msg), "%s", app->status_msg);
        },
        true);
}

static void key_timer_callback(void* context) {
    KeyBackupApp* app = context;
    if(app->radio_on && app->radio_dev != NULL) {
        float rssi = subghz_devices_get_rssi(app->radio_dev);
        app->cur_rssi = rssi;
        if(rssi > app->peak_rssi) app->peak_rssi = rssi;
    }
    if(app->captured && !app->announced) {
        app->announced = true;
        key_radio_stop(app);
        if(!app->muted) notification_message(app->notification, &key_seq_beep);
        notification_message(app->notification, &sequence_single_vibro);
        key_push_detail_model(app);
    }
    key_push_read_model(app);
}

/* ------------------------------------------------------------------ */
/* Splash                                                              */
/* ------------------------------------------------------------------ */

static void key_splash_draw(Canvas* canvas, void* context) {
    KeyBackupApp* app = context;
    (void)app;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 30, 24, "Key Backup");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 22, 38, "Made by UR2EZ");
    canvas_draw_str(canvas, 28, 52, "Your keys only");
    canvas_draw_str(canvas, 22, 62, "Any key to start");
}

static bool key_splash_input(InputEvent* event, void* context) {
    KeyBackupApp* app = context;
    if(event->type == InputTypeShort || event->type == InputTypePress) {
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewMenu);
        return true;
    }
    return false;
}

static uint32_t key_splash_previous(void* context) {
    (void)context;
    return VIEW_NONE;
}

/* ------------------------------------------------------------------ */
/* Read view                                                           */
/* ------------------------------------------------------------------ */

static void key_read_draw(Canvas* canvas, void* context) {
    KeyReadModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    if(!model->radio_ok) {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(
            canvas, 2, 14, model->radio_error == KeyRadioNoDevice ? "NO RADIO" : "RADIO BUSY");
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 26, "No CC1101 found, or");
        canvas_draw_str(canvas, 2, 36, "another app holds it.");
        canvas_draw_str(canvas, 2, 46, "Back out, close other");
        canvas_draw_str(canvas, 2, 56, "radio apps, retry.");
        canvas_draw_str(canvas, 2, 64, "OK = retry");
        return;
    }
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    char freq_buf[24];
    key_fmt_freq(freq_buf, sizeof(freq_buf), model->freq_hz);
    snprintf(
        buf,
        sizeof(buf),
        "%s %s",
        freq_buf,
        model->kind == KeyKindCar    ? "CAR" :
        model->kind == KeyKindGarage ? "GARAGE" :
                                       "ANY");
    canvas_draw_str(canvas, 2, 9, buf);
    canvas_draw_str(
        canvas,
        104,
        9,
        model->preset_idx == 0 ? "AM650" :
        model->preset_idx == 1 ? "AM270" :
        model->preset_idx == 2 ? "FM238" :
                                 "FM476");

    canvas_set_font(canvas, FontPrimary);
    if(model->captured) {
        canvas_draw_str(canvas, 2, 23, "CAPTURED");
    } else {
        canvas_draw_str(canvas, 2, 23, "LISTENING");
    }
    canvas_draw_frame(canvas, 2, 27, 124, 7);
    uint8_t fill = 0;
    if(model->rssi > -100.0f) {
        fill = (uint8_t)(((model->rssi + 100.0f) / 70.0f) * 122.0f);
        if(fill > 122) fill = 122;
    }
    if(fill > 0) canvas_draw_box(canvas, 3, 28, fill, 5);

    canvas_set_font(canvas, FontSecondary);
    char rssi_buf[16], peak_buf[16];
    key_fmt_rssi(rssi_buf, sizeof(rssi_buf), model->rssi);
    key_fmt_rssi(peak_buf, sizeof(peak_buf), model->peak);
    snprintf(buf, sizeof(buf), "RSSI %s  Pk %s", rssi_buf, peak_buf);
    canvas_draw_str(canvas, 2, 45, buf);

    if(model->captured) {
        snprintf(buf, sizeof(buf), "%s  %s", model->proto, model->cls_label);
        canvas_draw_str(canvas, 2, 55, buf);
        canvas_draw_str(canvas, 2, 64, "OK = save it");
    } else {
        canvas_draw_str(canvas, 2, 55, "Press the remote now");
        snprintf(buf, sizeof(buf), "U/D freq  L/R %s", model->demo ? "demo" : "preset");
        canvas_draw_str(canvas, 2, 64, buf);
    }
}

static bool key_read_start(KeyBackupApp* app) {
    app->captured = false;
    app->announced = false;
    app->demo = false;
    app->decoder_base = NULL;
    app->proto[0] = '\0';
    app->decoded[0] = '\0';
    app->classification = key_classify("", false);
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->cap_freq_hz = key_preset_freq(app->freq_idx);
    app->radio_ok = false;
    subghz_receiver_reset(app->receiver);
    for(int attempt = 0; attempt < 2 && !app->radio_ok; attempt++) {
        if(attempt > 0) furi_delay_ms(200);
        if(key_radio_start_rx(app, key_preset_freq(app->freq_idx))) app->radio_ok = true;
    }
    key_push_read_model(app);
    if(app->radio_ok) furi_timer_start(app->timer, furi_ms_to_ticks(KEY_TIMER_MS));
    return app->radio_ok;
}

static void key_read_enter(void* context) {
    key_read_start((KeyBackupApp*)context);
}

static void key_read_exit(void* context) {
    KeyBackupApp* app = context;
    furi_timer_stop(app->timer);
    key_radio_stop(app);
}

static uint32_t key_read_previous(void* context) {
    (void)context;
    return KeyViewMenu;
}

static bool key_read_input(InputEvent* event, void* context) {
    KeyBackupApp* app = context;
    if(!app->radio_ok) {
        if((event->type == InputTypeShort || event->type == InputTypeRepeat) &&
           event->key == InputKeyOk) {
            key_read_start(app);
            return true;
        }
        return false;
    }
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(app->captured && event->key == InputKeyOk) {
        /* Go to the detail / save screen. */
        app->save_done = false;
        app->save_msg[0] = '\0';
        snprintf(
            app->name_buf,
            sizeof(app->name_buf),
            "%s",
            app->kind == KeyKindCar    ? "Truck Fob" :
            app->kind == KeyKindGarage ? "Garage Door" :
                                         "Remote");
        key_push_detail_model(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewDetail);
        return true;
    }
    if(app->captured) return false;
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        int dir = (event->key == InputKeyUp) ? 1 : -1;
        key_radio_stop(app);
        app->freq_idx = key_preset_next(app->freq_idx, dir);
        app->peak_rssi = -120.0f;
        key_radio_start_rx(app, key_preset_freq(app->freq_idx));
        key_push_read_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        int dir = (event->key == InputKeyRight) ? 1 : -1;
        key_radio_stop(app);
        app->preset_idx = (size_t)(((int)app->preset_idx + dir + 4) % 4);
        key_radio_start_rx(app, key_preset_freq(app->freq_idx));
        key_push_read_model(app);
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Detail view (captured signal -> save)                               */
/* ------------------------------------------------------------------ */

static void key_detail_draw(Canvas* canvas, void* context) {
    KeyDetailModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    char freq_buf[24];
    key_fmt_freq(freq_buf, sizeof(freq_buf), model->freq_hz);
    snprintf(
        buf, sizeof(buf), "%s %s", freq_buf, model->demo ? "DEMO" : key_kind_label(model->kind));
    canvas_draw_str(canvas, 2, 9, buf);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 23, model->proto);
    canvas_set_font(canvas, FontSecondary);
    snprintf(buf, sizeof(buf), "%s", model->cls_label);
    canvas_draw_str(canvas, 2, 33, buf);
    /* Decoded text, first line only — full text is in the sidecar. */
    char line[64];
    size_t i = 0;
    while(model->decoded[i] != '\0' && model->decoded[i] != '\n' && i + 1 < sizeof(line)) {
        line[i] = model->decoded[i];
        i++;
    }
    line[i] = '\0';
    canvas_draw_str(canvas, 2, 43, line);
    if(model->saved) {
        canvas_draw_str(canvas, 2, 53, model->save_msg);
        canvas_draw_str(canvas, 2, 64, "Back = menu");
    } else {
        canvas_draw_str(canvas, 2, 53, model->warning);
        canvas_draw_str(canvas, 2, 64, "OK = name + save");
    }
}

static bool key_detail_input(InputEvent* event, void* context) {
    KeyBackupApp* app = context;
    if(event->type != InputTypeShort) return false;
    if(event->key == InputKeyOk && !app->save_done) {
        text_input_reset(app->text_input);
        text_input_set_header_text(app->text_input, "Name this key");
        text_input_set_result_callback(
            app->text_input, key_name_entered, app, app->name_buf, sizeof(app->name_buf), false);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewName);
        return true;
    }
    return false;
}

static uint32_t key_detail_previous(void* context) {
    KeyBackupApp* app = context;
    /* After a save, Back goes to the menu (My Keys is one tap
     * away); before a save, Back returns to listening. */
    return app->save_done ? KeyViewMenu : KeyViewRead;
}

/* TextInput result: save the capture under the entered name. */
static void key_name_entered(void* context) {
    KeyBackupApp* app = context;
    char clean[KEY_NAME_MAX + 1];
    if(!key_sanitize_name(app->name_buf, clean, sizeof(clean))) {
        snprintf(app->save_msg, sizeof(app->save_msg), "Bad name - try again");
        app->save_done = false;
        key_push_detail_model(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewDetail);
        return;
    }
    snprintf(app->name_buf, sizeof(app->name_buf), "%s", clean);
    /* Unique filename: "Name.sub", "Name 2.sub", ... */
    char filename[KEY_FILENAME_MAX + 1];
    bool saved = false;
    for(int n = 0; n < 100 && !saved; n++) {
        char try_name[KEY_NAME_MAX + 1];
        size_t tlen = 0;
        if(n == 0) {
            while(clean[tlen] != '\0' && tlen + 1 < sizeof(try_name)) {
                try_name[tlen] = clean[tlen];
                tlen++;
            }
        } else {
            /* "Name N" — leave room for " N" (n+1 is 2..100). */
            size_t room = (n + 1 < 10) ? 2 : 3;
            size_t max_base = sizeof(try_name) - 1 - room;
            while(clean[tlen] != '\0' && tlen < max_base) {
                try_name[tlen] = clean[tlen];
                tlen++;
            }
            try_name[tlen++] = ' ';
            if(n + 1 >= 10) try_name[tlen++] = (char)('0' + (n + 1) / 10);
            try_name[tlen++] = (char)('0' + (n + 1) % 10);
        }
        try_name[tlen] = '\0';
        if(!key_build_filename(try_name, filename, sizeof(filename))) break;
        char path[96];
        key_build_sub_path(filename, path, sizeof(path));
        if(storage_common_exists(app->storage, path)) continue;
        /* Point the sidecar at the final display name. */
        snprintf(app->name_buf, sizeof(app->name_buf), "%s", try_name);
        saved = key_save_capture(app, filename);
        if(saved) {
            snprintf(app->save_msg, sizeof(app->save_msg), "Saved: %s", filename);
        }
    }
    if(!saved) {
        snprintf(app->save_msg, sizeof(app->save_msg), "Save failed");
    }
    app->save_done = saved;
    key_push_detail_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewDetail);
}

/* TextInput result: rename the selected saved backup.
 * Renames both files on SD (.sub + .txt sidecar, whose Name= line
 * is rewritten), rejects empty names and duplicates, and refreshes
 * the in-memory entry so the detail view shows the new name. */
static void key_rename_entered(void* context) {
    KeyBackupApp* app = context;
    app->renaming = false;
    if(app->selected_key < 0 || app->selected_key >= app->key_count) {
        snprintf(app->status_msg, sizeof(app->status_msg), "Rename failed");
        key_push_keydetail_model(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeyDetail);
        return;
    }
    KeyMeta* meta = &app->keys[app->selected_key];
    char clean[KEY_NAME_MAX + 1];
    if(!key_sanitize_name(app->name_buf, clean, sizeof(clean))) {
        snprintf(app->status_msg, sizeof(app->status_msg), "Bad name - try again");
        key_push_keydetail_model(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeyDetail);
        return;
    }
    char new_fn[KEY_FILENAME_MAX + 1];
    if(!key_rename_filename(clean, new_fn, sizeof(new_fn))) {
        snprintf(app->status_msg, sizeof(app->status_msg), "Bad name - try again");
        key_push_keydetail_model(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeyDetail);
        return;
    }
    if(strcmp(new_fn, meta->filename) == 0) {
        snprintf(app->status_msg, sizeof(app->status_msg), "Same name");
        key_push_keydetail_model(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeyDetail);
        return;
    }
    /* Duplicate: another saved backup already uses that filename. */
    for(int i = 0; i < app->key_count; i++) {
        if(i != app->selected_key && strcmp(app->keys[i].filename, new_fn) == 0) {
            snprintf(app->status_msg, sizeof(app->status_msg), "Name taken");
            key_push_keydetail_model(app);
            view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeyDetail);
            return;
        }
    }
    char old_sub[96], old_txt[96], new_sub[96], new_txt[96];
    key_build_sub_path(meta->filename, old_sub, sizeof(old_sub));
    key_build_txt_path(meta->filename, old_txt, sizeof(old_txt));
    key_build_sub_path(new_fn, new_sub, sizeof(new_sub));
    key_build_txt_path(new_fn, new_txt, sizeof(new_txt));
    bool ok = (storage_common_rename(app->storage, old_sub, new_sub) == FSE_OK);
    if(ok && storage_common_exists(app->storage, old_txt)) {
        ok = (storage_common_rename(app->storage, old_txt, new_txt) == FSE_OK);
    }
    if(ok) {
        /* Rewrite the sidecar so its Name= line matches. */
        KeyMeta updated = *meta;
        snprintf(updated.name, sizeof(updated.name), "%s", clean);
        snprintf(updated.filename, sizeof(updated.filename), "%s", new_fn);
        ok = key_write_meta_file(app, new_txt, &updated);
        if(ok) {
            *meta = updated;
            snprintf(app->status_msg, sizeof(app->status_msg), "Renamed");
        }
    }
    if(!ok) {
        snprintf(app->status_msg, sizeof(app->status_msg), "Rename failed");
    }
    key_push_keydetail_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeyDetail);
}

/* Back from the name editor: save flow returns to the save
 * detail screen, rename returns to the key detail screen. */
static uint32_t key_name_previous(void* context) {
    KeyBackupApp* app = context;
    return app->renaming ? KeyViewKeyDetail : KeyViewDetail;
}

/* ------------------------------------------------------------------ */
/* My Keys list + key detail / emulate                                 */
/* ------------------------------------------------------------------ */

static void key_keys_callback(void* context, uint32_t index) {
    KeyBackupApp* app = context;
    if(index >= app->key_count) return;
    app->selected_key = (int8_t)index;
    app->armed = false;
    app->sent = false;
    app->delete_armed = false;
    app->status_msg[0] = '\0';
    if(!app->keys_warn_shown) {
        app->keys_warn_shown = true;
        snprintf(app->status_msg, sizeof(app->status_msg), "Your own keys only");
    }
    key_push_keydetail_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeyDetail);
}

static void key_show_keys(KeyBackupApp* app) {
    key_refresh_list(app);
    submenu_reset(app->keys_submenu);
    for(uint8_t i = 0; i < app->key_count; i++) {
        char label[48];
        char freq_buf[24];
        key_fmt_freq(freq_buf, sizeof(freq_buf), app->keys[i].freq_hz);
        snprintf(label, sizeof(label), "%s %s", app->keys[i].name, freq_buf);
        submenu_add_item(app->keys_submenu, label, i, key_keys_callback, app);
    }
    if(app->key_count == 0) {
        submenu_add_item(app->keys_submenu, "(no keys saved yet)", 255, key_keys_callback, app);
    }
    submenu_set_header(app->keys_submenu, "My Keys");
    view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewKeys);
}

static uint32_t key_keys_previous(void* context) {
    (void)context;
    return KeyViewMenu;
}

static void key_keydetail_draw(Canvas* canvas, void* context) {
    KeyKeyDetailModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    char freq_buf[24];
    key_fmt_freq(freq_buf, sizeof(freq_buf), model->meta.freq_hz);
    snprintf(buf, sizeof(buf), "%s %s", model->meta.name, freq_buf);
    canvas_draw_str(canvas, 2, 9, buf);
    snprintf(
        buf,
        sizeof(buf),
        "%s  %s",
        model->meta.protocol,
        model->meta.kind == KeyKindCar    ? "CAR" :
        model->meta.kind == KeyKindGarage ? "GARAGE" :
                                            "OTHER");
    canvas_draw_str(canvas, 2, 19, buf);
    const char* cls = model->meta.cls == KeyClassFixed   ? "FIXED - replay ok" :
                      model->meta.cls == KeyClassRolling ? "ROLLING - may not work" :
                                                           "UNKNOWN - test first";
    canvas_draw_str(canvas, 2, 29, cls);
    canvas_set_font(canvas, FontPrimary);
    if(model->sent) {
        canvas_draw_str(canvas, 2, 43, "SENT");
    } else if(model->armed) {
        canvas_draw_str(canvas, 2, 43, "ARMED");
    } else {
        canvas_draw_str(canvas, 2, 43, "READY");
    }
    canvas_set_font(canvas, FontSecondary);
    if(model->status_msg[0] != '\0') {
        canvas_draw_str(canvas, 2, 53, model->status_msg);
    } else if(model->delete_armed) {
        canvas_draw_str(canvas, 2, 53, "Left again = DELETE");
    } else if(model->armed) {
        canvas_draw_str(canvas, 2, 53, "OK again = SEND it");
    } else {
        canvas_draw_str(canvas, 2, 53, "OK = arm send");
    }
    canvas_draw_str(canvas, 2, 64, "Left = delete  Right = rename");
}

static bool key_keydetail_input(InputEvent* event, void* context) {
    KeyBackupApp* app = context;
    if(app->selected_key < 0 || app->selected_key >= app->key_count) return false;
    if(event->type != InputTypeShort) return false;
    KeyMeta* meta = &app->keys[app->selected_key];
    if(event->key == InputKeyOk) {
        if(!app->armed) {
            app->armed = true;
            app->delete_armed = false;
            snprintf(app->status_msg, sizeof(app->status_msg), "ARMED - OK again to send");
            key_push_keydetail_model(app);
            return true;
        }
        /* Second OK: actually transmit his own saved remote. */
        app->armed = false;
        if(!app->muted) notification_message(app->notification, &key_seq_beep);
        key_emulate(app, meta, app->status_msg, sizeof(app->status_msg));
        app->sent = (strcmp(app->status_msg, "SENT") == 0);
        if(app->sent) notification_message(app->notification, &sequence_single_vibro);
        key_push_keydetail_model(app);
        return true;
    }
    if(event->key == InputKeyLeft) {
        if(!app->delete_armed) {
            app->delete_armed = true;
            app->armed = false;
            snprintf(app->status_msg, sizeof(app->status_msg), "Left again = DELETE");
            key_push_keydetail_model(app);
            return true;
        }
        if(key_delete_backup(app, meta)) {
            snprintf(app->status_msg, sizeof(app->status_msg), "Deleted");
        } else {
            snprintf(app->status_msg, sizeof(app->status_msg), "Delete failed");
        }
        key_push_keydetail_model(app);
        key_show_keys(app);
        return true;
    }
    if(event->key == InputKeyRight) {
        /* Rename this saved backup (live, on SD). */
        app->armed = false;
        app->delete_armed = false;
        app->renaming = true;
        snprintf(app->name_buf, sizeof(app->name_buf), "%s", meta->name);
        text_input_set_header_text(app->text_input, "Rename this key");
        text_input_set_result_callback(
            app->text_input, key_rename_entered, app, app->name_buf, sizeof(app->name_buf), false);
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewName);
        return true;
    }
    return false;
}

static uint32_t key_keydetail_previous(void* context) {
    KeyBackupApp* app = context;
    app->armed = false;
    app->delete_armed = false;
    app->sent = false;
    key_show_keys(app);
    return KeyViewKeys;
}

/* ------------------------------------------------------------------ */
/* Menu + About                                                        */
/* ------------------------------------------------------------------ */

static const char* key_about_text = "Key Backup v1.0\n"
                                    "\n"
                                    "Backs up YOUR OWN car\n"
                                    "key fob and garage\n"
                                    "remote, so losing the\n"
                                    "physical one is not a\n"
                                    "disaster. Read it, name\n"
                                    "it, save it, replay it\n"
                                    "from My Keys.\n"
                                    "\n"
                                    "RENAME: in My Keys, open\n"
                                    "a saved key and press\n"
                                    "Right to rename it live\n"
                                    "— the .sub and .txt on\n"
                                    "SD are renamed at once.\n"
                                    "Left deletes a key.\n"
                                    "\n"
                                    "YOUR KEYS ONLY. Do not\n"
                                    "read, save or transmit\n"
                                    "anyone else's remote.\n"
                                    "\n"
                                    "IMMOBILIZER IS NOT\n"
                                    "BACKED UP. The remote\n"
                                    "buttons are saved, not\n"
                                    "the transponder chip.\n"
                                    "A saved remote alone\n"
                                    "will not start a car\n"
                                    "whose immobilizer does\n"
                                    "not already know a key.\n"
                                    "A new immobilizer key\n"
                                    "needs the dealer PIN /\n"
                                    "manufacturer tool.\n"
                                    "\n"
                                    "ROLLING CODES: most\n"
                                    "modern cars and most\n"
                                    "garage openers use them.\n"
                                    "One captured code will\n"
                                    "NOT work twice. FIXED\n"
                                    "replays reliably;\n"
                                    "ROLLING is saved for\n"
                                    "reference / protocol ID\n"
                                    "and the screen says so.\n"
                                    "\n"
                                    "READ: pick Car Fob\n"
                                    "(315 MHz), Garage\n"
                                    "(390 MHz) or Any.\n"
                                    "Press the remote while\n"
                                    "it listens. Up/Down =\n"
                                    "frequency, Left/Right =\n"
                                    "preset (AM650/AM270/\n"
                                    "FM238/FM476). OK when\n"
                                    "it says CAPTURED, then\n"
                                    "name it and save.\n"
                                    "\n"
                                    "MY KEYS: pick a saved\n"
                                    "key. OK arms, OK again\n"
                                    "SENDS your own saved\n"
                                    "remote. Left = delete\n"
                                    "(press twice).\n"
                                    "\n"
                                    "DEMO: a fake fixed\n"
                                    "Princeton capture, so\n"
                                    "you can test the save\n"
                                    "flow with no remote.\n"
                                    "\n"
                                    "Made by UR2EZ\n";

static void key_show_about(KeyBackupApp* app) {
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, key_about_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    app->info_return_view = KeyViewMenu;
    view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewInfo);
}

static uint32_t key_info_previous(void* context) {
    KeyBackupApp* app = context;
    return app->info_return_view;
}

static void key_demo_read(KeyBackupApp* app) {
    app->kind = KeyKindOther;
    app->freq_idx = 2;
    app->preset_idx = 0;
    app->demo = true;
    app->decoder_base = NULL;
    snprintf(app->proto, sizeof(app->proto), "Princeton");
    app->is_dynamic = false;
    snprintf(app->decoded, sizeof(app->decoded), "Key: 0x00AABBCC, Bit: 24");
    app->classification = key_classify("Princeton", false);
    app->cap_freq_hz = key_preset_freq(app->freq_idx);
    app->captured = true;
    app->announced = true;
    app->save_done = false;
    app->save_msg[0] = '\0';
    snprintf(app->name_buf, sizeof(app->name_buf), "Demo Key");
    key_push_detail_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewDetail);
}

static void key_menu_callback(void* context, uint32_t index) {
    KeyBackupApp* app = context;
    switch(index) {
    case KEY_MENU_CAR:
        app->kind = KeyKindCar;
        app->freq_idx = 0;
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewRead);
        break;
    case KEY_MENU_GARAGE:
        app->kind = KeyKindGarage;
        app->freq_idx = 1;
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewRead);
        break;
    case KEY_MENU_ANY:
        app->kind = KeyKindOther;
        app->freq_idx = 2;
        view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewRead);
        break;
    case KEY_MENU_KEYS:
        key_show_keys(app);
        break;
    case KEY_MENU_DEMO:
        key_demo_read(app);
        break;
    case KEY_MENU_SOUND:
        app->muted = !app->muted;
        submenu_change_item_label(
            app->submenu, KEY_MENU_SOUND, app->muted ? "Sound: OFF" : "Sound: ON");
        break;
    case KEY_MENU_ABOUT:
        key_show_about(app);
        break;
    case KEY_MENU_EXIT:
        view_dispatcher_stop(app->view_dispatcher);
        break;
    default:
        break;
    }
}

static bool key_navigation_callback(void* context) {
    (void)context;
    return false;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / entry point                                          */
/* ------------------------------------------------------------------ */

static KeyBackupApp* key_backup_app_alloc(HubState* hub) {
    KeyBackupApp* app = malloc(sizeof(KeyBackupApp));
    memset(app, 0, sizeof(KeyBackupApp));
    app->hub = hub;
    app->freq_idx = 2;
    app->preset_idx = 0;
    app->kind = KeyKindOther;
    app->muted = (hub != NULL) && hub->beep_muted;
    app->selected_key = -1;
    app->cur_rssi = -120.0f;
    app->peak_rssi = -120.0f;
    app->classification = key_classify("", false);
    app->info_return_view = KeyViewMenu;

    app->gui = furi_record_open(RECORD_GUI);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->storage = furi_record_open(RECORD_STORAGE);

    subghz_devices_init();
    app->env = subghz_environment_alloc();
    subghz_environment_set_protocol_registry(app->env, &subghz_protocol_registry);
    app->receiver = subghz_receiver_alloc_init(app->env);
    subghz_receiver_set_rx_callback(app->receiver, key_rx_callback, app);
    subghz_receiver_set_filter(app->receiver, SubGhzProtocolFlag_Decodable);
    app->worker = subghz_worker_alloc();
    subghz_worker_set_pair_callback(app->worker, key_pair_callback);
    subghz_worker_set_context(app->worker, app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, key_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    submenu_add_item(app->submenu, "Read Car Fob", KEY_MENU_CAR, key_menu_callback, app);
    submenu_add_item(app->submenu, "Read Garage Remote", KEY_MENU_GARAGE, key_menu_callback, app);
    submenu_add_item(app->submenu, "Read Any Frequency", KEY_MENU_ANY, key_menu_callback, app);
    submenu_add_item(app->submenu, "My Keys", KEY_MENU_KEYS, key_menu_callback, app);
    submenu_add_item(app->submenu, "Demo Read", KEY_MENU_DEMO, key_menu_callback, app);
    submenu_add_item(app->submenu, "Sound: ON", KEY_MENU_SOUND, key_menu_callback, app);
    submenu_add_item(app->submenu, "About & Limits", KEY_MENU_ABOUT, key_menu_callback, app);
    submenu_add_item(app->submenu, "Back to Hub", KEY_MENU_EXIT, key_menu_callback, app);
    submenu_set_header(app->submenu, "Key Backup");
    view_dispatcher_add_view(app->view_dispatcher, KeyViewMenu, submenu_get_view(app->submenu));

    app->keys_submenu = submenu_alloc();
    submenu_set_header(app->keys_submenu, "My Keys");
    view_set_previous_callback(submenu_get_view(app->keys_submenu), key_keys_previous);
    view_dispatcher_add_view(
        app->view_dispatcher, KeyViewKeys, submenu_get_view(app->keys_submenu));

    app->splash_view = view_alloc();
    view_set_context(app->splash_view, app);
    view_set_draw_callback(app->splash_view, key_splash_draw);
    view_set_input_callback(app->splash_view, key_splash_input);
    view_set_previous_callback(app->splash_view, key_splash_previous);
    view_dispatcher_add_view(app->view_dispatcher, KeyViewSplash, app->splash_view);

    app->read_view = view_alloc();
    view_allocate_model(app->read_view, ViewModelTypeLocking, sizeof(KeyReadModel));
    view_set_context(app->read_view, app);
    view_set_draw_callback(app->read_view, key_read_draw);
    view_set_input_callback(app->read_view, key_read_input);
    view_set_previous_callback(app->read_view, key_read_previous);
    view_set_enter_callback(app->read_view, key_read_enter);
    view_set_exit_callback(app->read_view, key_read_exit);
    view_dispatcher_add_view(app->view_dispatcher, KeyViewRead, app->read_view);

    app->detail_view = view_alloc();
    view_allocate_model(app->detail_view, ViewModelTypeLocking, sizeof(KeyDetailModel));
    view_set_context(app->detail_view, app);
    view_set_draw_callback(app->detail_view, key_detail_draw);
    view_set_input_callback(app->detail_view, key_detail_input);
    view_set_previous_callback(app->detail_view, key_detail_previous);
    view_dispatcher_add_view(app->view_dispatcher, KeyViewDetail, app->detail_view);

    app->keydetail_view = view_alloc();
    view_allocate_model(app->keydetail_view, ViewModelTypeLocking, sizeof(KeyKeyDetailModel));
    view_set_context(app->keydetail_view, app);
    view_set_draw_callback(app->keydetail_view, key_keydetail_draw);
    view_set_input_callback(app->keydetail_view, key_keydetail_input);
    view_set_previous_callback(app->keydetail_view, key_keydetail_previous);
    view_dispatcher_add_view(app->view_dispatcher, KeyViewKeyDetail, app->keydetail_view);

    app->text_input = text_input_alloc();
    view_set_previous_callback(text_input_get_view(app->text_input), key_name_previous);
    view_dispatcher_add_view(
        app->view_dispatcher, KeyViewName, text_input_get_view(app->text_input));

    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_set_previous_callback(text_box_get_view(app->text_box), key_info_previous);
    view_dispatcher_add_view(app->view_dispatcher, KeyViewInfo, text_box_get_view(app->text_box));

    app->timer = furi_timer_alloc(key_timer_callback, FuriTimerTypePeriodic, app);

    return app;
}

static void key_backup_app_free(KeyBackupApp* app) {
    furi_timer_stop(app->timer);
    /* Sync the global hub beep setting back before freeing. */
    if(app->hub != NULL) app->hub->beep_muted = app->muted;
    furi_timer_free(app->timer);
    key_radio_stop(app);
    subghz_worker_free(app->worker);
    subghz_receiver_free(app->receiver);
    subghz_environment_free(app->env);
    subghz_devices_deinit();

    view_dispatcher_remove_view(app->view_dispatcher, KeyViewSplash);
    view_dispatcher_remove_view(app->view_dispatcher, KeyViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, KeyViewRead);
    view_dispatcher_remove_view(app->view_dispatcher, KeyViewDetail);
    view_dispatcher_remove_view(app->view_dispatcher, KeyViewKeys);
    view_dispatcher_remove_view(app->view_dispatcher, KeyViewKeyDetail);
    view_dispatcher_remove_view(app->view_dispatcher, KeyViewName);
    view_dispatcher_remove_view(app->view_dispatcher, KeyViewInfo);
    submenu_free(app->submenu);
    submenu_free(app->keys_submenu);
    view_free(app->splash_view);
    view_free(app->read_view);
    view_free(app->detail_view);
    view_free(app->keydetail_view);
    text_input_free(app->text_input);
    text_box_free(app->text_box);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t key_backup_run(HubState* hub) {
    KeyBackupApp* app = key_backup_app_alloc(hub);
    view_dispatcher_switch_to_view(app->view_dispatcher, KeyViewSplash);
    view_dispatcher_run(app->view_dispatcher);
    key_backup_app_free(app);
    return 0;
}
