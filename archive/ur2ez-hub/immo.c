/*
 * immo.c — Immobilizer / Add-Key module for the UR2EZ Hub.
 *
 * Made by UR2EZ.
 *
 * What this module IS: a guided Add-Key flow for a vehicle the user
 * owns, with a dealer-issued PIN — plus the diagnostic conversation
 * (ISO 14229 UDS) for Generic UDS, and the two fully documented
 * no-tool procedures (Chrysler Customer Learn, GM 30-min relearn).
 *
 * What it is NOT: a universal programmer, a PIN guesser, a bypass.
 * There is no brute-force mode anywhere in this file: the SKIM
 * locks after 3 wrong PINs (1-hour lockout), 10,000 combos at
 * seconds per attempt is hours of trying, and the module locks
 * long before that. One key send per session, no retry loop.
 * PIN reads: no make has a public, verifiable PIN-read command
 * this app could send — commercial OBD tools read it with
 * proprietary routines, and the bench read needs the module out
 * + an EEPROM programmer. Both are listed in the support table
 * as information, not as features of this app.
 *
 * Transport: Flipper USART (GPIO 13 TX / 14 RX, 3.3 V TTL) to a
 * 3.3 V TTL ELM327 adapter at 38400 baud — the same transport as
 * the OBD Gauges and CAN Switches modules. The UART is acquired
 * when a live flow starts and released when it ends or the module
 * exits; nothing is left running in the background.
 *
 * PIN rules: dealer-issued, 4-6 digits, shown as **** after
 * entry, stored only in the vehicle profile file on SD, NEVER in
 * the result log (the log builder takes no PIN at all).
 *
 * Gated by the hub: the module only runs when the hub's
 * "Immobilizer: ON" toggle is set (default OFF, persisted in the
 * hub settings file). If it is OFF, immo_run returns at once and
 * the hub shows the locked message.
 *
 * Not tested on a live car yet — Demo mode is the on-Flipper test.
 */
#include <furi.h>
#include <furi_hal_rtc.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_box.h>
#include <gui/modules/text_input.h>
#include <input/input.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>

#include "hub_logic.h"
#include "immo_logic.h"

#define IMMO_TIMER_MS           100
#define IMMO_RESP_TIMEOUT_TICKS (2000 / IMMO_TIMER_MS) /* 2 s per command */
#define IMMO_RX_RING_SIZE       1024
#define IMMO_RESP_SIZE          256
#define IMMO_UART_BAUD          38400

#define IMMO_DATA_DIR "/ext/apps_data/ur2ez_hub/keys"
#define IMMO_LOG_PATH "/ext/apps_data/ur2ez_hub/keys/immo_log.txt"

typedef enum {
    ImmoViewMenu,
    ImmoViewMake,
    ImmoViewPin,
    ImmoViewFlow,
    ImmoViewGuide,
    ImmoViewText,
    ImmoViewInfo,
} ImmoView;

typedef enum {
    ImmoMenuVehicle,
    ImmoMenuPin,
    ImmoMenuLive,
    ImmoMenuGuide,
    ImmoMenuDemo,
    ImmoMenuSupport,
    ImmoMenuNoPin,
    ImmoMenuAbout,
    ImmoMenuExit,
} ImmoMenuItem;

typedef enum {
    ImmoTextNone,
    ImmoTextModel,
    ImmoTextYear,
    ImmoTextKeyHex,
    ImmoTextRoutine,
} ImmoTextFor;

typedef enum {
    FlowIdle,
    FlowElmInit,
    FlowElmHeader,
    FlowSession,
    FlowSeed,
    FlowKeyWait,
    FlowKeySend,
    FlowRoutineWait,
    FlowRoutineSend,
    FlowVerify,
    FlowDone,
    FlowFailed,
} ImmoFlowStep;

typedef enum {
    GuideIdle,
    GuideLearn,
    GuideGm,
} ImmoGuideKind;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    Submenu* make_submenu;
    TextBox* text_box;
    TextInput* text_input;
    View* pin_view;
    View* flow_view;
    View* guide_view;
    FuriTimer* timer;
    NotificationApp* notification;
    Storage* storage;
    HubState* hub;
    bool muted;

    ImmoProfile profile;
    bool profile_saved;
    bool demo;
    ImmoSession session;

    /* PIN editor state. */
    int8_t pin_digits[IMMO_PIN_MAX_LEN];
    int pin_cursor;

    /* Text input state. */
    ImmoTextFor text_for;
    char text_buf[40];

    /* Live flow state. */
    bool flow_active;
    ImmoFlowStep flow_step;
    size_t flow_init_idx;
    uint32_t wait_ticks;
    bool busy;
    char flow_title[24];
    char flow_step_text[24];
    char flow_tx[24];
    char flow_rx[24];
    char flow_status[48];
    char flow_detail[64];
    ImmoResult flow_result;
    bool flow_logged;
    uint32_t target_id; /* Generic UDS physical CAN ID, default 0x7E0 */
    uint8_t seed[8];
    size_t seed_len;
    uint8_t key_bytes[8];
    size_t key_len;
    uint16_t routine_id;
    bool routine_skip;

    /* UART (same pattern as the OBD Gauges module). */
    FuriHalSerialHandle* uart;
    uint8_t rx_ring[IMMO_RX_RING_SIZE];
    volatile size_t rx_head;
    volatile size_t rx_tail;
    char resp_buf[IMMO_RESP_SIZE];
    size_t resp_len;
    bool resp_ready;

    /* Guided procedure state. */
    bool guide_active;
    ImmoGuideKind guide_kind;
    ImmoLearnStep learn_step;
    ImmoGmStep gm_step;
    int gm_cycle;
    uint32_t guide_elapsed_s;
    uint32_t guide_tick_acc;
    char guide_line1[24];
    char guide_line2[24];
    char guide_line3[24];
    bool guide_done;

    uint32_t tick;
    char info_text[2400];
} ImmoApp;

typedef struct {
    ImmoApp* app;
    int8_t digits[IMMO_PIN_MAX_LEN];
    int cursor;
    int count;
    char msg[32];
} ImmoPinModel;

typedef struct {
    ImmoApp* app;
    char title[24];
    char step[24];
    char tx[24];
    char rx[24];
    char status[48];
    bool demo;
} ImmoFlowModel;

typedef struct {
    ImmoApp* app;
    char line1[24];
    char line2[24];
    char line3[24];
} ImmoGuideModel;

static const NotificationSequence immo_seq_beep = {
    &message_note_c6,
    &message_delay_50,
    &message_sound_off,
    NULL,
};

static void immo_beep(ImmoApp* app) {
    if(!app->muted) notification_message(app->notification, &immo_seq_beep);
}

/* ------------------------------------------------------------------ */
/* SD: profile save + result log (log never contains the PIN)          */
/* ------------------------------------------------------------------ */

static void immo_save_profile(ImmoApp* app) {
    if(app->storage == NULL) return;
    if(app->profile.model[0] == '\0') return;
    snprintf(app->profile.name, sizeof(app->profile.name), "%s", app->profile.model);
    char filename[40];
    immo_build_filename(app->profile.name, filename, sizeof(filename));
    char path[96];
    snprintf(path, sizeof(path), "%s/%s.txt", IMMO_DATA_DIR, filename);
    char text[256];
    if(!immo_profile_serialize(&app->profile, text, sizeof(text))) return;
    storage_simply_mkdir(app->storage, IMMO_DATA_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        storage_file_write(file, text, strlen(text));
        storage_file_close(file);
    }
    storage_file_free(file);
    app->profile_saved = true;
}

static void
    immo_log_result(ImmoApp* app, const char* flow, ImmoResult result, const char* detail) {
    if(app->storage == NULL) return;
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    char date_str[20];
    snprintf(
        date_str, sizeof(date_str), "%02u-%02u %02u:%02u", dt.month, dt.day, dt.hour, dt.minute);
    /* immo_result_record takes no PIN — the log can never hold one. */
    char rec[512];
    immo_result_record(rec, sizeof(rec), date_str, &app->profile, flow, result, detail);
    storage_simply_mkdir(app->storage, IMMO_DATA_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, IMMO_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        storage_file_write(file, rec, strlen(rec));
        storage_file_close(file);
    }
    storage_file_free(file);
}

/* ------------------------------------------------------------------ */
/* UART (same transport as the OBD Gauges module)                      */
/* ------------------------------------------------------------------ */

static void
    immo_rx_callback(FuriHalSerialHandle* handle, FuriHalSerialRxEvent event, void* context) {
    ImmoApp* app = context;
    (void)handle;
    if(!(event & FuriHalSerialRxEventData)) return;
    while(furi_hal_serial_async_rx_available(handle)) {
        uint8_t b = furi_hal_serial_async_rx(handle);
        size_t next = (app->rx_head + 1) % IMMO_RX_RING_SIZE;
        if(next == app->rx_tail) break; /* ring full: drop, never block ISR */
        app->rx_ring[app->rx_head] = b;
        app->rx_head = next;
    }
}

static bool immo_drain_rx(ImmoApp* app) {
    bool done = false;
    while(app->rx_tail != app->rx_head) {
        uint8_t b = app->rx_ring[app->rx_tail];
        app->rx_tail = (app->rx_tail + 1) % IMMO_RX_RING_SIZE;
        if(b == '>') {
            app->resp_buf[app->resp_len] = '\0';
            app->resp_ready = true;
            done = true;
            break;
        }
        if(b == '\r' || b == '\n') {
            if(app->resp_len > 0 && app->resp_buf[app->resp_len - 1] != ' ' &&
               app->resp_len + 1 < IMMO_RESP_SIZE) {
                app->resp_buf[app->resp_len++] = ' ';
            }
            continue;
        }
        if(app->resp_len + 1 < IMMO_RESP_SIZE) {
            app->resp_buf[app->resp_len++] = (char)b;
        }
    }
    return done;
}

static void immo_link_stop(ImmoApp* app) {
    if(app->uart != NULL) {
        furi_hal_serial_async_rx_stop(app->uart);
        furi_hal_serial_deinit(app->uart);
        furi_hal_serial_control_release(app->uart);
        app->uart = NULL;
    }
    app->busy = false;
}

static bool immo_link_start(ImmoApp* app) {
    app->rx_head = 0;
    app->rx_tail = 0;
    app->uart = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(app->uart == NULL) return false;
    furi_hal_serial_init(app->uart, IMMO_UART_BAUD);
    furi_hal_serial_async_rx_start(app->uart, immo_rx_callback, app, false);
    return true;
}

/* Send one command. In Demo mode the reply is synthesized at once
 * (clearly labelled DEMO on screen) — no UART traffic at all. */
static void immo_send(ImmoApp* app, const char* cmd) {
    snprintf(app->flow_tx, sizeof(app->flow_tx), "%s", cmd);
    app->resp_len = 0;
    app->resp_buf[0] = '\0';
    app->resp_ready = false;
    app->wait_ticks = 0;
    app->busy = true;
    if(app->demo) {
        /* Synthesized replies, same shape as a real ELM327. */
        const char* fake = "OK";
        if(strcmp(cmd, "ATZ") == 0)
            fake = "ELM327 v1.5";
        else if(strcmp(cmd, "10 03") == 0)
            fake = "7E8 06 50 03 00 32 01 F4";
        else if(strcmp(cmd, "27 01") == 0)
            fake = "7E8 06 67 01 DE AD BE EF";
        else if(strncmp(cmd, "27 02", 5) == 0)
            fake = "7E8 02 67 02";
        else if(strncmp(cmd, "31 01", 5) == 0)
            fake = "7E8 04 71 01 02 03";
        snprintf(app->resp_buf, sizeof(app->resp_buf), "%s", fake);
        app->resp_ready = true;
        /* busy stays true: the timer consumes the reply on the
         * next tick, exactly like a live reply. */
        return;
    }
    if(app->uart == NULL) return;
    furi_hal_serial_tx(app->uart, (const uint8_t*)cmd, strlen(cmd));
    furi_hal_serial_tx(app->uart, (const uint8_t*)"\r", 1);
    furi_hal_serial_tx_wait_complete(app->uart);
}

/* ------------------------------------------------------------------ */
/* Live flow state machine (timer-driven)                              */
/* ------------------------------------------------------------------ */

static void immo_push_flow_model(ImmoApp* app);
static void immo_push_guide_model(ImmoApp* app);
static void immo_push_pin_model(ImmoApp* app);
static void immo_text_entered(void* context);

static void
    immo_flow_fail(ImmoApp* app, ImmoResult result, const char* status, const char* detail) {
    app->flow_step = FlowFailed;
    app->flow_result = result;
    snprintf(app->flow_status, sizeof(app->flow_status), "%s", status);
    snprintf(app->flow_detail, sizeof(app->flow_detail), "%s", detail);
    app->flow_active = false;
    immo_link_stop(app);
    if(!app->flow_logged) {
        immo_log_result(app, app->demo ? "DEMO-LIVE" : "LIVE", result, detail);
        app->flow_logged = true;
    }
    immo_push_flow_model(app);
}

static void immo_flow_finish(ImmoApp* app, ImmoResult result, const char* status) {
    app->flow_step = FlowDone;
    app->flow_result = result;
    snprintf(app->flow_status, sizeof(app->flow_status), "%s", status);
    app->flow_active = false;
    immo_link_stop(app);
    if(!app->flow_logged) {
        immo_log_result(app, app->demo ? "DEMO-LIVE" : "LIVE", result, app->flow_detail);
        app->flow_logged = true;
    }
    if(result == ImmoResultSuccess || result == ImmoResultDemoSuccess) immo_beep(app);
    immo_push_flow_model(app);
}

/* One step of the live flow: send the next command (once, when the
 * step is entered) or handle the reply / timeout. Called from the
 * 100 ms timer while flow_active. */
static void immo_flow_tick(ImmoApp* app) {
    if(!app->flow_active) return;
    immo_drain_rx(app);

    switch(app->flow_step) {
    case FlowElmInit: {
        if(!app->busy) {
            /* Send the next init command. */
            size_t count = 0;
            const char* cmd = immo_elm_init_cmd(app->flow_init_idx, &count);
            if(cmd == NULL) {
                /* Init done. Chrysler stops here: no public live
                 * sequence exists for SKIM/WIN. Generic UDS
                 * continues to the header + session. */
                if(app->profile.make == ImmoMakeGenericUds) {
                    app->flow_step = FlowElmHeader;
                    app->flow_init_idx = 0;
                    snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Set header");
                } else {
                    immo_flow_fail(
                        app, ImmoResultNotSupported, "Live: NOT SUPPORTED", "no public routine");
                }
                break;
            }
            /* SKIM is VPW, not CAN: ATSP2 instead of ATSP6. */
            char step_cmd[16];
            if(app->flow_init_idx == 5 && app->profile.make == ImmoMakeChryslerSkim) {
                snprintf(step_cmd, sizeof(step_cmd), "ATSP2");
                cmd = step_cmd;
            }
            snprintf(
                app->flow_step_text,
                sizeof(app->flow_step_text),
                "ELM init %u/%u",
                (unsigned)(app->flow_init_idx + 1),
                (unsigned)count);
            immo_send(app, cmd);
        } else if(app->resp_ready) {
            bool ok = false;
            if(app->flow_init_idx == 0)
                ok = strstr(app->resp_buf, "ELM327") != NULL;
            else
                ok = strstr(app->resp_buf, "OK") != NULL;
            strncpy(app->flow_rx, app->resp_buf, sizeof(app->flow_rx) - 1);
            app->flow_rx[sizeof(app->flow_rx) - 1] = '\0';
            app->busy = false;
            if(!ok) {
                char detail[64];
                snprintf(detail, sizeof(detail), "ELM init: %.50s", app->resp_buf);
                immo_flow_fail(app, ImmoResultFailed, "ELM init failed", detail);
            } else {
                app->flow_init_idx++;
            }
        } else if(++app->wait_ticks > IMMO_RESP_TIMEOUT_TICKS) {
            immo_flow_fail(app, ImmoResultFailed, "NO DATA from ELM", "ELM init timeout");
        }
        break;
    }
    case FlowElmHeader: {
        /* Two sub-steps: ATSH <target>, then ATCRA <response>. */
        if(!app->busy) {
            if(app->flow_init_idx == 0) {
                char hdr[16];
                immo_elm_set_header(hdr, sizeof(hdr), app->target_id);
                immo_send(app, hdr);
            } else if(app->flow_init_idx == 1) {
                char filt[16];
                immo_elm_set_rx_filter(filt, sizeof(filt), immo_uds_resp_id(app->target_id));
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Set RX filter");
                immo_send(app, filt);
            } else {
                app->flow_step = FlowSession;
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Session 10 03");
                immo_send(app, "10 03");
            }
        } else if(app->resp_ready) {
            strncpy(app->flow_rx, app->resp_buf, sizeof(app->flow_rx) - 1);
            app->flow_rx[sizeof(app->flow_rx) - 1] = '\0';
            app->busy = false;
            if(strstr(app->resp_buf, "OK") == NULL) {
                immo_flow_fail(app, ImmoResultFailed, "Header failed", app->resp_buf);
            } else {
                app->flow_init_idx++;
            }
        } else if(++app->wait_ticks > IMMO_RESP_TIMEOUT_TICKS) {
            immo_flow_fail(app, ImmoResultFailed, "NO DATA from ELM", "header timeout");
        }
        break;
    }
    case FlowSession:
    case FlowSeed:
    case FlowKeySend:
    case FlowRoutineSend: {
        if(app->resp_ready) {
            uint8_t payload[16];
            size_t n = immo_elm_parse_hex(app->resp_buf, payload, sizeof(payload));
            strncpy(app->flow_rx, app->resp_buf, sizeof(app->flow_rx) - 1);
            app->flow_rx[sizeof(app->flow_rx) - 1] = '\0';
            app->busy = false;
            if(n == 0) {
                immo_flow_fail(app, ImmoResultFailed, "Bad reply", app->resp_buf);
                break;
            }
            ImmoResp r = immo_uds_parse(payload, n);
            if(r.kind == ImmoRespNegative || r.kind == ImmoRespPending) {
                char detail[64];
                snprintf(
                    detail, sizeof(detail), "7F %02X %02X %s", r.sid, r.nrc, immo_nrc_label(r.nrc));
                if(r.kind == ImmoRespPending) {
                    /* 0x78: keep waiting, reset the timeout. */
                    app->wait_ticks = 0;
                    app->busy = true;
                    app->resp_ready = false;
                    break;
                }
                if(r.nrc == 0x35) {
                    /* Wrong key. One attempt only — never retried,
                     * and 3 bad keys lock the module. */
                    immo_flow_fail(app, ImmoResultFailed, "invalidKey - wrong key", detail);
                } else {
                    immo_flow_fail(app, ImmoResultFailed, "Denied", detail);
                }
                break;
            }
            if(r.kind != ImmoRespPositive) {
                immo_flow_fail(app, ImmoResultFailed, "Bad reply", app->resp_buf);
                break;
            }
            if(app->flow_step == FlowSession) {
                app->session.session_open = true;
                app->flow_step = FlowSeed;
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Seed 27 01");
                immo_send(app, "27 01");
            } else if(app->flow_step == FlowSeed) {
                app->seed_len = r.seed_len;
                memcpy(app->seed, r.seed, r.seed_len);
                char seed_hex[24];
                immo_hex_format(seed_hex, sizeof(seed_hex), app->seed, app->seed_len);
                snprintf(app->flow_detail, sizeof(app->flow_detail), "seed %s", seed_hex);
                snprintf(app->flow_status, sizeof(app->flow_status), "Seed: %s", seed_hex);
                /* The key cannot be computed here: the seed->key
                 * algorithm is OEM-proprietary for every make.
                 * The user types a key (from their licensed tool)
                 * or the flow stops here. */
                app->flow_step = FlowKeyWait;
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Key? OK to enter");
                app->busy = false;
            } else if(app->flow_step == FlowKeySend) {
                app->flow_step = FlowRoutineWait;
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Routine? OK");
                snprintf(app->flow_status, sizeof(app->flow_status), "Key accepted 67 02");
                app->busy = false;
            } else if(app->flow_step == FlowRoutineSend) {
                app->flow_step = FlowVerify;
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Try the new key");
                snprintf(app->flow_status, sizeof(app->flow_status), "Routine done 71");
                app->busy = false;
            }
        } else if(++app->wait_ticks > IMMO_RESP_TIMEOUT_TICKS) {
            immo_flow_fail(app, ImmoResultFailed, "NO DATA from module", "UDS timeout");
        }
        break;
    }
    default:
        /* FlowKeyWait / FlowRoutineWait / FlowVerify pause for the
         * user; FlowDone / FlowFailed are terminal. */
        break;
    }
    immo_push_flow_model(app);
}

/* ------------------------------------------------------------------ */
/* Model pushes                                                        */
/* ------------------------------------------------------------------ */

static void immo_push_flow_model(ImmoApp* app) {
    with_view_model(
        app->flow_view,
        ImmoFlowModel * model,
        {
            model->app = app;
            snprintf(model->title, sizeof(model->title), "%s", app->flow_title);
            snprintf(model->step, sizeof(model->step), "%s", app->flow_step_text);
            snprintf(model->tx, sizeof(model->tx), "%s", app->flow_tx);
            snprintf(model->rx, sizeof(model->rx), "%s", app->flow_rx);
            snprintf(model->status, sizeof(model->status), "%s", app->flow_status);
            model->demo = app->demo;
        },
        true);
}

static void immo_push_guide_model(ImmoApp* app) {
    with_view_model(
        app->guide_view,
        ImmoGuideModel * model,
        {
            model->app = app;
            snprintf(model->line1, sizeof(model->line1), "%s", app->guide_line1);
            snprintf(model->line2, sizeof(model->line2), "%s", app->guide_line2);
            snprintf(model->line3, sizeof(model->line3), "%s", app->guide_line3);
        },
        true);
}

static int immo_pin_count(ImmoApp* app) {
    int n = 0;
    for(int i = 0; i < IMMO_PIN_MAX_LEN; i++) {
        if(app->pin_digits[i] < 0) break;
        n++;
    }
    return n;
}

static void immo_push_pin_model(ImmoApp* app) {
    with_view_model(
        app->pin_view,
        ImmoPinModel * model,
        {
            model->app = app;
            for(int i = 0; i < IMMO_PIN_MAX_LEN; i++)
                model->digits[i] = app->pin_digits[i];
            model->cursor = app->pin_cursor;
            model->count = immo_pin_count(app);
            strncpy(model->msg, app->flow_status, sizeof(model->msg) - 1);
            model->msg[sizeof(model->msg) - 1] = '\0';
        },
        true);
}

/* ------------------------------------------------------------------ */
/* Timer: drives the live flow + the guide clocks                      */
/* ------------------------------------------------------------------ */

static void immo_guide_refresh_lines(ImmoApp* app) {
    if(app->guide_kind == GuideLearn) {
        switch(app->learn_step) {
        case ImmoLearnKey1On:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Key 1 ON, hold 3-15s");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "OK when done, then OFF");
            break;
        case ImmoLearnKey2On:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Key 2 ON within 15s");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "Wait 10s: chime+flash");
            break;
        case ImmoLearnBlankOn:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Blank key ON in 60s");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "Wait 10s: chime = done");
            break;
        default:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Done - key programmed");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "OK = back to menu");
            break;
        }
        snprintf(
            app->guide_line3,
            sizeof(app->guide_line3),
            "Elapsed %lus%s",
            (unsigned long)app->guide_elapsed_s,
            app->demo ? "  DEMO" : "");
    } else if(app->guide_kind == GuideGm) {
        switch(app->gm_step) {
        case ImmoGmCycleOn: {
            uint32_t left = (app->guide_elapsed_s >= IMMO_GM_CYCLE_ON_S) ?
                                0 :
                                IMMO_GM_CYCLE_ON_S - app->guide_elapsed_s;
            static const char* cyc_txt[3] = {
                "Cycle 1/3: key ON",
                "Cycle 2/3: key ON",
                "Cycle 3/3: key ON",
            };
            snprintf(app->guide_line1, sizeof(app->guide_line1), "%s", cyc_txt[app->gm_cycle % 3]);
            snprintf(app->guide_line2, sizeof(app->guide_line2), "Wait ~10 min, light off");
            snprintf(
                app->guide_line3,
                sizeof(app->guide_line3),
                "Left %02lu:%02lu%s",
                (unsigned long)(left / 60),
                (unsigned long)(left % 60),
                app->demo ? "  DEMO" : "");
            break;
        }
        case ImmoGmCycleOff:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Key OFF, wait 5s");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "OK when done");
            snprintf(
                app->guide_line3,
                sizeof(app->guide_line3),
                "Elapsed %lus%s",
                (unsigned long)app->guide_elapsed_s,
                app->demo ? "  DEMO" : "");
            break;
        case ImmoGmStart:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Key OFF, then START");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "OK = it started");
            snprintf(app->guide_line3, sizeof(app->guide_line3), "%s", app->demo ? "DEMO" : "");
            break;
        default:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Done - key learned");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "OK = back to menu");
            snprintf(app->guide_line3, sizeof(app->guide_line3), "%s", app->demo ? "DEMO" : "");
            break;
        }
    }
}

static void immo_timer_callback(void* context) {
    ImmoApp* app = context;
    app->tick++;
    if(app->flow_active) immo_flow_tick(app);
    if(app->guide_active) {
        app->guide_tick_acc++;
        if(app->guide_tick_acc >= (1000 / IMMO_TIMER_MS)) {
            app->guide_tick_acc = 0;
            app->guide_elapsed_s++;
            immo_guide_refresh_lines(app);
            immo_push_guide_model(app);
        }
    }
}

/* ------------------------------------------------------------------ */
/* PIN view — dealer PIN digit editor, masked after entry              */
/* ------------------------------------------------------------------ */

static void immo_pin_draw(Canvas* canvas, void* context) {
    ImmoPinModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "Enter dealer PIN");
    canvas_draw_str(canvas, 2, 19, "Your vehicle only.");
    canvas_draw_str(canvas, 2, 29, "Never guess - see No PIN?");
    char buf[32];
    int pos = 0;
    for(int i = 0; i < IMMO_PIN_MAX_LEN; i++) {
        char c;
        if(model->digits[i] < 0)
            c = '_';
        else if(i == model->cursor)
            c = (char)('0' + model->digits[i]);
        else
            c = '*';
        buf[pos++] = c;
        buf[pos++] = ' ';
    }
    buf[pos] = '\0';
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 46, buf);
    canvas_set_font(canvas, FontSecondary);
    snprintf(buf, sizeof(buf), "Len %d/6  OK=save", model->count);
    canvas_draw_str(canvas, 2, 58, buf);
    if(model->msg[0] != '\0')
        canvas_draw_str(canvas, 2, 64, model->msg);
    else
        canvas_draw_str(canvas, 2, 64, "Up/Dn digit  L/R move");
}

static bool immo_pin_input(InputEvent* event, void* context) {
    ImmoApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        int dir = (event->key == InputKeyUp) ? 1 : -1;
        int8_t* d = &app->pin_digits[app->pin_cursor];
        if(*d < 0)
            *d = (dir > 0) ? 0 : 9;
        else {
            int v = *d + dir;
            if(v < 0) v = 9;
            if(v > 9) v = 0;
            *d = (int8_t)v;
        }
        /* Clear any digits past the cursor gap keeps the PIN
         * contiguous from slot 0. */
        app->flow_status[0] = '\0';
        immo_push_pin_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        app->pin_cursor += (event->key == InputKeyRight) ? 1 : -1;
        if(app->pin_cursor < 0) app->pin_cursor = IMMO_PIN_MAX_LEN - 1;
        if(app->pin_cursor >= IMMO_PIN_MAX_LEN) app->pin_cursor = 0;
        immo_push_pin_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        int n = immo_pin_count(app);
        char pin[IMMO_PIN_MAX_LEN + 1];
        for(int i = 0; i < n; i++)
            pin[i] = (char)('0' + app->pin_digits[i]);
        pin[n] = '\0';
        if(!immo_pin_valid(pin)) {
            snprintf(app->flow_status, sizeof(app->flow_status), "PIN must be 4-6 digits");
            immo_push_pin_model(app);
            return true;
        }
        snprintf(app->profile.pin, sizeof(app->profile.pin), "%s", pin);
        app->profile.has_pin = true;
        immo_save_profile(app);
        char mask[16];
        immo_pin_mask(mask, sizeof(mask), strlen(pin));
        snprintf(app->flow_status, sizeof(app->flow_status), "PIN saved %s", mask);
        immo_beep(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
        return true;
    }
    return false;
}

static uint32_t immo_pin_previous(void* context) {
    (void)context;
    return ImmoViewMenu;
}

static void immo_pin_enter(void* context) {
    ImmoApp* app = context;
    /* Start the editor from the saved PIN if there is one. */
    for(int i = 0; i < IMMO_PIN_MAX_LEN; i++)
        app->pin_digits[i] = -1;
    if(app->profile.has_pin) {
        size_t n = strlen(app->profile.pin);
        for(size_t i = 0; i < n && i < IMMO_PIN_MAX_LEN; i++) {
            app->pin_digits[i] = (int8_t)(app->profile.pin[i] - '0');
        }
    }
    app->pin_cursor = 0;
    app->flow_status[0] = '\0';
    immo_push_pin_model(app);
}

/* ------------------------------------------------------------------ */
/* Flow view                                                           */
/* ------------------------------------------------------------------ */

static void immo_flow_draw(Canvas* canvas, void* context) {
    ImmoFlowModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    snprintf(buf, sizeof(buf), "%s%s", model->title, model->demo ? " DEMO" : "");
    canvas_draw_str(canvas, 2, 9, buf);
    canvas_draw_str(canvas, 2, 19, model->step);
    snprintf(buf, sizeof(buf), "TX: %s", model->tx);
    canvas_draw_str(canvas, 2, 29, buf);
    snprintf(buf, sizeof(buf), "RX: %s", model->rx);
    canvas_draw_str(canvas, 2, 39, buf);
    canvas_draw_str(canvas, 2, 49, model->status);
    canvas_draw_str(canvas, 2, 64, "Back = stop");
}

static void immo_flow_abort(ImmoApp* app) {
    if(app->flow_active) {
        immo_log_result(
            app, app->demo ? "DEMO-LIVE" : "LIVE", ImmoResultAborted, "stopped by user");
        app->flow_active = false;
        immo_link_stop(app);
    }
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
}

static bool immo_flow_input(InputEvent* event, void* context) {
    ImmoApp* app = context;
    if(event->type != InputTypeShort) return false;
    if(event->key == InputKeyBack) {
        if(app->flow_step == FlowVerify) {
            /* The new key did not start the car. */
            snprintf(app->flow_detail, sizeof(app->flow_detail), "key did not start car");
            immo_flow_finish(app, ImmoResultFailed, "FAILED - key no start");
            return true;
        }
        immo_flow_abort(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        if(app->flow_step == FlowKeyWait) {
            /* Ask for the key (from the user's licensed tool). */
            app->text_for = ImmoTextKeyHex;
            app->text_buf[0] = '\0';
            text_input_reset(app->text_input);
            text_input_set_header_text(app->text_input, "Key hex, e.g. DEADBEEF");
            text_input_set_result_callback(
                app->text_input,
                immo_text_entered,
                app,
                app->text_buf,
                sizeof(app->text_buf),
                false);
            view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewText);
            return true;
        }
        if(app->flow_step == FlowRoutineWait) {
            app->text_for = ImmoTextRoutine;
            app->text_buf[0] = '\0';
            text_input_reset(app->text_input);
            text_input_set_header_text(app->text_input, "Routine hex or skip");
            text_input_set_result_callback(
                app->text_input,
                immo_text_entered,
                app,
                app->text_buf,
                sizeof(app->text_buf),
                false);
            view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewText);
            return true;
        }
        if(app->flow_step == FlowVerify) {
            snprintf(app->flow_detail, sizeof(app->flow_detail), "key starts car");
            immo_flow_finish(
                app,
                app->demo ? ImmoResultDemoSuccess : ImmoResultSuccess,
                app->demo ? "DEMO SUCCESS" : "SUCCESS - key works");
            return true;
        }
        if(app->flow_step == FlowDone || app->flow_step == FlowFailed) {
            view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
            return true;
        }
    }
    return false;
}

static uint32_t immo_flow_previous(void* context) {
    ImmoApp* app = context;
    immo_flow_abort(app);
    return ImmoViewMenu;
}

static void immo_flow_exit(void* context) {
    ImmoApp* app = context;
    if(app->flow_active) {
        app->flow_active = false;
        immo_link_stop(app);
    }
}

/* ------------------------------------------------------------------ */
/* Guide view                                                          */
/* ------------------------------------------------------------------ */

static void immo_guide_draw(Canvas* canvas, void* context) {
    ImmoGuideModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "GUIDED ADD-KEY");
    canvas_draw_str(canvas, 2, 22, model->line1);
    canvas_draw_str(canvas, 2, 34, model->line2);
    canvas_draw_str(canvas, 2, 46, model->line3);
    canvas_draw_str(canvas, 2, 64, "OK = next  Back = stop");
}

static void immo_guide_finish(ImmoApp* app, const char* flow, const char* detail) {
    app->guide_done = true;
    app->guide_active = false;
    immo_log_result(
        app,
        app->demo ? "DEMO-GUIDE" : flow,
        app->demo ? ImmoResultDemoSuccess : ImmoResultSuccess,
        detail);
    immo_beep(app);
    snprintf(app->guide_line1, sizeof(app->guide_line1), "Done - key learned");
    snprintf(app->guide_line2, sizeof(app->guide_line2), "OK = back to menu");
    snprintf(app->guide_line3, sizeof(app->guide_line3), "%s", app->demo ? "DEMO" : "");
    immo_push_guide_model(app);
}

static bool immo_guide_input(InputEvent* event, void* context) {
    ImmoApp* app = context;
    if(event->type != InputTypeShort) return false;
    if(event->key == InputKeyBack) {
        if(app->guide_active) {
            immo_log_result(
                app, app->demo ? "DEMO-GUIDE" : "GUIDE", ImmoResultAborted, "stopped by user");
            app->guide_active = false;
        }
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
        return true;
    }
    if(event->key != InputKeyOk) return false;
    if(app->guide_done) {
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
        return true;
    }
    if(!app->guide_active) return false;

    if(app->guide_kind == GuideLearn) {
        switch(app->learn_step) {
        case ImmoLearnKey1On:
            if(!app->demo && app->guide_elapsed_s < IMMO_LEARN_KEY1_MIN_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Hold 3s min");
                break;
            }
            if(!app->demo && app->guide_elapsed_s > IMMO_LEARN_KEY1_MAX_S) {
                app->guide_elapsed_s = 0;
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Too slow - restart");
                break;
            }
            app->learn_step = immo_learn_next(app->learn_step);
            app->guide_elapsed_s = 0;
            break;
        case ImmoLearnKey2On:
            if(!app->demo && app->guide_elapsed_s < IMMO_LEARN_WAIT_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Wait for chime+flash");
                break;
            }
            if(!app->demo && app->guide_elapsed_s > 30) {
                app->guide_elapsed_s = 0;
                app->learn_step = ImmoLearnKey1On;
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Too slow - restart");
                break;
            }
            app->learn_step = immo_learn_next(app->learn_step);
            app->guide_elapsed_s = 0;
            break;
        case ImmoLearnBlankOn:
            if(!app->demo && app->guide_elapsed_s < IMMO_LEARN_WAIT_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Wait for chime");
                break;
            }
            if(!app->demo && app->guide_elapsed_s > IMMO_LEARN_BLANK_WITHIN_S) {
                app->guide_elapsed_s = 0;
                app->learn_step = ImmoLearnKey1On;
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Too slow - restart");
                break;
            }
            app->learn_step = immo_learn_next(app->learn_step);
            immo_guide_finish(app, "GUIDE-LEARN", "customer learn, user confirmed");
            return true;
        default:
            break;
        }
    } else if(app->guide_kind == GuideGm) {
        switch(app->gm_step) {
        case ImmoGmCycleOn:
            if(!app->demo && app->guide_elapsed_s < IMMO_GM_CYCLE_ON_S) {
                snprintf(
                    app->guide_line3,
                    sizeof(app->guide_line3),
                    "Wait - %lu min left",
                    (unsigned long)((IMMO_GM_CYCLE_ON_S - app->guide_elapsed_s) / 60));
                break;
            }
            app->gm_step = immo_gm_next(app->gm_step, app->gm_cycle);
            app->guide_elapsed_s = 0;
            break;
        case ImmoGmCycleOff:
            if(!app->demo && app->guide_elapsed_s < IMMO_GM_OFF_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Wait 5s");
                break;
            }
            app->gm_step = immo_gm_next(app->gm_step, app->gm_cycle);
            if(app->gm_step == ImmoGmCycleOn) app->gm_cycle++;
            app->guide_elapsed_s = 0;
            break;
        case ImmoGmStart:
            immo_guide_finish(app, "GUIDE-GM", "30-min relearn, user confirmed");
            return true;
        default:
            break;
        }
    }
    immo_guide_refresh_lines(app);
    immo_push_guide_model(app);
    return true;
}

static uint32_t immo_guide_previous(void* context) {
    ImmoApp* app = context;
    if(app->guide_active) {
        immo_log_result(app, "GUIDE", ImmoResultAborted, "stopped by user");
        app->guide_active = false;
    }
    return ImmoViewMenu;
}

static void immo_guide_exit(void* context) {
    ImmoApp* app = context;
    app->guide_active = false;
}

/* ------------------------------------------------------------------ */
/* Text input (model / year / key hex / routine id)                    */
/* ------------------------------------------------------------------ */

static void immo_ask_text(ImmoApp* app, ImmoTextFor for_what, const char* header) {
    app->text_for = for_what;
    app->text_buf[0] = '\0';
    text_input_reset(app->text_input);
    text_input_set_header_text(app->text_input, header);
    text_input_set_result_callback(
        app->text_input, immo_text_entered, app, app->text_buf, sizeof(app->text_buf), false);
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewText);
}

static void immo_show_info(ImmoApp* app, const char* text) {
    snprintf(app->info_text, sizeof(app->info_text), "%s", text);
    text_box_set_text(app->text_box, app->info_text);
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewInfo);
}

static void immo_text_entered(void* context) {
    ImmoApp* app = context;
    switch(app->text_for) {
    case ImmoTextModel: {
        if(app->text_buf[0] == '\0') {
            immo_show_info(app, "Enter a model first.");
            return;
        }
        strncpy(app->profile.model, app->text_buf, sizeof(app->profile.model) - 1);
        app->profile.model[sizeof(app->profile.model) - 1] = '\0';
        immo_ask_text(app, ImmoTextYear, "Year e.g. 2012");
        return;
    }
    case ImmoTextYear: {
        int year = atoi(app->text_buf);
        if(year < 1980 || year > 2030) {
            immo_show_info(app, "Year must be 1980-2030.");
            return;
        }
        app->profile.year = (uint16_t)year;
        immo_save_profile(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
        return;
    }
    case ImmoTextKeyHex: {
        /* The key comes from the user's own licensed tool. One
         * send per session, no retry — enforced by the session. */
        uint8_t key[8];
        int n = immo_parse_hex_bytes(app->text_buf, key, sizeof(key));
        if(n < 1 || !immo_key_send_allowed(&app->session)) {
            immo_show_info(app, "Bad key hex, or key already sent this session.");
            return;
        }
        app->key_len = (size_t)n;
        memcpy(app->key_bytes, key, app->key_len);
        app->session.key_sent = true;
        char cmd[32];
        char hex[20];
        immo_hex_format(hex, sizeof(hex), key, app->key_len);
        snprintf(cmd, sizeof(cmd), "27 02 %s", hex);
        /* ELM wants spaced bytes; the demo reply matches. */
        app->flow_step = FlowKeySend;
        snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Send key 27 02");
        /* Send as "27 02" + spaced hex. */
        char spaced[40];
        size_t j = 0;
        snprintf(spaced, sizeof(spaced), "27 02");
        j = strlen(spaced);
        for(size_t i = 0; i < app->key_len && j + 3 < sizeof(spaced); i++) {
            snprintf(spaced + j, sizeof(spaced) - j, " %02X", key[i]);
            j = strlen(spaced);
        }
        immo_send(app, spaced);
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewFlow);
        return;
    }
    case ImmoTextRoutine: {
        if(app->text_buf[0] == '\0' || strcmp(app->text_buf, "skip") == 0) {
            /* No routine: go straight to verify. */
            app->flow_step = FlowVerify;
            snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Try the new key");
            snprintf(app->flow_status, sizeof(app->flow_status), "No routine - try key");
            immo_push_flow_model(app);
            view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewFlow);
            return;
        }
        uint32_t rid = 0;
        if(!immo_hex_parse(app->text_buf, &rid) || rid > 0xFFFF) {
            immo_show_info(app, "Bad routine ID hex.");
            return;
        }
        app->routine_id = (uint16_t)rid;
        char cmd[24];
        snprintf(
            cmd,
            sizeof(cmd),
            "31 01 %02X %02X",
            (unsigned int)((rid >> 8) & 0xFF),
            (unsigned int)(rid & 0xFF));
        app->flow_step = FlowRoutineSend;
        snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Routine 31 01");
        immo_send(app, cmd);
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewFlow);
        return;
    }
    default:
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
        return;
    }
}

static uint32_t immo_text_previous(void* context) {
    ImmoApp* app = context;
    if(app->text_for == ImmoTextKeyHex || app->text_for == ImmoTextRoutine) {
        return ImmoViewFlow;
    }
    return ImmoViewMenu;
}

/* ------------------------------------------------------------------ */
/* Info screens: About / Support table / Why no guessing               */
/* ------------------------------------------------------------------ */

static void immo_show_about(ImmoApp* app) {
    snprintf(
        app->info_text,
        sizeof(app->info_text),
        "Immobilizer / Add Key v1.0\n"
        "Made by UR2EZ\n"
        "\n"
        "Only use on a vehicle you\n"
        "own. The PIN must be dealer-\n"
        "issued for that vehicle.\n"
        "No bypass. No guessing.\n"
        "\n"
        "This module is OFF by\n"
        "default. Turn it ON in the\n"
        "hub menu (confirm screen)\n"
        "to use it. Turning it OFF\n"
        "is one tap, no confirm.\n"
        "\n"
        "PIN: 4-6 digits, shown as\n"
        "****, stored only in the\n"
        "vehicle profile on SD,\n"
        "NEVER in the log. The log\n"
        "holds success/fail + the\n"
        "vehicle only.\n"
        "\n"
        "Live programming works only\n"
        "where the sequence is public.\n"
        "Chrysler SKIM/WIN: NOT\n"
        "supported live (DRB-III /\n"
        "AlfaOBD only). Generic UDS:\n"
        "diagnostic conversation\n"
        "only - the seed/key algorithm\n"
        "is OEM-proprietary, so the\n"
        "app cannot compute a key.\n"
        "\n"
        "What DOES work here: the\n"
        "guided Customer Learn (2\n"
        "valid keys) and the GM\n"
        "30-min relearn. Both need\n"
        "no tool and no PIN.\n"
        "\n"
        "Not tested on a live car\n"
        "yet - Demo mode first.\n");
    text_box_set_text(app->text_box, app->info_text);
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewInfo);
}

static void immo_show_support(ImmoApp* app) {
    size_t pos = 0;
    pos += (size_t)snprintf(
        app->info_text + pos, sizeof(app->info_text) - pos, "SUPPORT TABLE\nMade by UR2EZ\n\n");
    for(int m = 0; m < ImmoMakeCount && pos < sizeof(app->info_text) - 200; m++) {
        const ImmoSupport* s = immo_support((ImmoMake)m);
        if(s == NULL) continue;
        pos += (size_t)snprintf(
            app->info_text + pos,
            sizeof(app->info_text) - pos,
            "%s\nLive: %s\nGuide: %s\n%s\n%s\n\n",
            s->label,
            s->live == ImmoLiveDiag ? "DIAG ONLY" : "NO",
            s->guide == ImmoGuideCustomerLearn ? "Customer Learn" :
            s->guide == ImmoGuideGmRelearn30   ? "GM 30-min relearn" :
                                                 "none",
            immo_pin_read_label(s->pin_read),
            s->pin_note);
    }
    pos += (size_t)snprintf(
        app->info_text + pos,
        sizeof(app->info_text) - pos,
        "PIN read: no make has a PIN\n"
        "read IN THIS APP. The OBD\n"
        "reads use proprietary tool\n"
        "commands; the bench read\n"
        "needs the module out + a\n"
        "programmer. Both are listed\n"
        "so you know they exist.\n");
    text_box_set_text(app->text_box, app->info_text);
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewInfo);
}

static void immo_show_no_pin(ImmoApp* app) {
    char text[1800];
    immo_no_guess_text(text, sizeof(text));
    immo_show_info(app, text);
}

/* ------------------------------------------------------------------ */
/* Menu                                                                */
/* ------------------------------------------------------------------ */

static void immo_update_menu_labels(ImmoApp* app) {
    char buf[32];
    if(app->profile.has_pin) {
        char mask[16];
        immo_pin_mask(mask, sizeof(mask), strlen(app->profile.pin));
        snprintf(buf, sizeof(buf), "PIN: %s", mask);
    } else {
        snprintf(buf, sizeof(buf), "PIN: not set");
    }
    submenu_change_item_label(app->submenu, ImmoMenuPin, buf);
    snprintf(buf, sizeof(buf), "Demo Mode: %s", app->demo ? "ON" : "OFF");
    submenu_change_item_label(app->submenu, ImmoMenuDemo, buf);
}

static void immo_start_live(ImmoApp* app) {
    if(app->profile.model[0] == '\0') {
        immo_show_info(app, "Select vehicle first.");
        return;
    }
    /* Chrysler + Generic UDS need a dealer PIN before anything is
     * sent. GM needs no PIN (its live path is not supported
     * anyway, and the guided relearn is the working route). */
    if(!app->profile.has_pin && app->profile.make != ImmoMakeGmPasskey) {
        immo_show_info(
            app,
            "Need dealer PIN - cannot proceed.\n\nNo PIN and no PIN read for this make: the app stops here. It never guesses. See 'No PIN? Read This'.");
        return;
    }
    immo_session_init(&app->session);
    app->flow_active = true;
    app->flow_step = FlowElmInit;
    app->flow_init_idx = 0;
    app->flow_logged = false;
    app->flow_result = ImmoResultAborted;
    app->seed_len = 0;
    app->key_len = 0;
    app->routine_skip = false;
    app->wait_ticks = 0;
    app->busy = false;
    app->resp_ready = false;
    app->resp_len = 0;
    app->flow_tx[0] = '\0';
    app->flow_rx[0] = '\0';
    app->flow_detail[0] = '\0';
    snprintf(
        app->flow_title, sizeof(app->flow_title), "LIVE: %s", immo_make_label(app->profile.make));
    snprintf(app->flow_step_text, sizeof(app->flow_step_text), "ELM init");
    snprintf(app->flow_status, sizeof(app->flow_status), "Connecting...");
    if(!app->demo && !immo_link_start(app)) {
        app->flow_active = false;
        immo_show_info(
            app,
            "No ELM327 adapter on UART.\n\nPlug the 3.3V TTL ELM327 into GPIO 13/14 and try again.");
        return;
    }
    immo_push_flow_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewFlow);
}

static void immo_start_guide(ImmoApp* app) {
    if(app->profile.model[0] == '\0') {
        immo_show_info(app, "Select vehicle first.");
        return;
    }
    const ImmoSupport* s = immo_support(app->profile.make);
    if(s == NULL || s->guide == ImmoGuideNone) {
        immo_show_info(
            app,
            "No guided procedure for this make.\n\nGeneric UDS has no documented no-tool add-key procedure.");
        return;
    }
    app->guide_active = true;
    app->guide_done = false;
    app->guide_elapsed_s = 0;
    app->guide_tick_acc = 0;
    if(s->guide == ImmoGuideCustomerLearn) {
        app->guide_kind = GuideLearn;
        app->learn_step = ImmoLearnKey1On;
    } else {
        app->guide_kind = GuideGm;
        app->gm_step = ImmoGmCycleOn;
        app->gm_cycle = 0;
    }
    immo_guide_refresh_lines(app);
    immo_push_guide_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewGuide);
}

static void immo_make_callback(void* context, uint32_t index) {
    ImmoApp* app = context;
    if(index >= ImmoMakeCount) return;
    /* New vehicle: fresh profile, then model + year. */
    immo_profile_init(&app->profile);
    app->profile.make = (ImmoMake)index;
    immo_ask_text(app, ImmoTextModel, "Model e.g. Ram 1500");
}

static uint32_t immo_make_previous(void* context) {
    (void)context;
    return ImmoViewMenu;
}

static void immo_menu_callback(void* context, uint32_t index) {
    ImmoApp* app = context;
    switch(index) {
    case ImmoMenuVehicle:
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMake);
        break;
    case ImmoMenuPin:
        view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewPin);
        break;
    case ImmoMenuLive:
        immo_start_live(app);
        break;
    case ImmoMenuGuide:
        immo_start_guide(app);
        break;
    case ImmoMenuDemo:
        app->demo = !app->demo;
        immo_update_menu_labels(app);
        break;
    case ImmoMenuSupport:
        immo_show_support(app);
        break;
    case ImmoMenuNoPin:
        immo_show_no_pin(app);
        break;
    case ImmoMenuAbout:
        immo_show_about(app);
        break;
    case ImmoMenuExit:
        view_dispatcher_stop(app->view_dispatcher);
        break;
    default:
        break;
    }
}

static bool immo_navigation_callback(void* context) {
    (void)context;
    /* Back from the menu returns to the hub. */
    return false;
}

static uint32_t immo_info_previous(void* context) {
    (void)context;
    return ImmoViewMenu;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / entry                                                */
/* ------------------------------------------------------------------ */

static ImmoApp* immo_app_alloc(HubState* hub) {
    ImmoApp* app = malloc(sizeof(ImmoApp));
    memset(app, 0, sizeof(ImmoApp));
    app->hub = hub;
    app->muted = (hub != NULL) && hub->beep_muted;
    immo_profile_init(&app->profile);
    immo_session_init(&app->session);
    app->target_id = 0x7E0; /* ISO 15765-4 physical request ID */
    for(int i = 0; i < IMMO_PIN_MAX_LEN; i++)
        app->pin_digits[i] = -1;

    app->gui = furi_record_open(RECORD_GUI);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->storage = furi_record_open(RECORD_STORAGE);

    app->timer = furi_timer_alloc(immo_timer_callback, FuriTimerTypePeriodic, app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, immo_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    /* Menu. */
    app->submenu = submenu_alloc();
    submenu_set_header(app->submenu, "Immobilizer / Add Key");
    submenu_add_item(app->submenu, "Select Vehicle", ImmoMenuVehicle, immo_menu_callback, app);
    submenu_add_item(app->submenu, "PIN: not set", ImmoMenuPin, immo_menu_callback, app);
    submenu_add_item(app->submenu, "Program Key (Live)", ImmoMenuLive, immo_menu_callback, app);
    submenu_add_item(app->submenu, "Guided Add-Key", ImmoMenuGuide, immo_menu_callback, app);
    submenu_add_item(app->submenu, "Demo Mode: OFF", ImmoMenuDemo, immo_menu_callback, app);
    submenu_add_item(app->submenu, "Support Table", ImmoMenuSupport, immo_menu_callback, app);
    submenu_add_item(app->submenu, "No PIN? Read This", ImmoMenuNoPin, immo_menu_callback, app);
    submenu_add_item(app->submenu, "About & Limits", ImmoMenuAbout, immo_menu_callback, app);
    submenu_add_item(app->submenu, "Back to Hub", ImmoMenuExit, immo_menu_callback, app);
    view_dispatcher_add_view(app->view_dispatcher, ImmoViewMenu, submenu_get_view(app->submenu));

    /* Vehicle picker. */
    app->make_submenu = submenu_alloc();
    submenu_set_header(app->make_submenu, "Select Vehicle");
    for(int m = 0; m < ImmoMakeCount; m++) {
        submenu_add_item(
            app->make_submenu, immo_make_label((ImmoMake)m), (uint32_t)m, immo_make_callback, app);
    }
    view_dispatcher_add_view(
        app->view_dispatcher, ImmoViewMake, submenu_get_view(app->make_submenu));
    view_set_previous_callback(submenu_get_view(app->make_submenu), immo_make_previous);

    /* PIN editor. */
    app->pin_view = view_alloc();
    view_allocate_model(app->pin_view, ViewModelTypeLocking, sizeof(ImmoPinModel));
    with_view_model(app->pin_view, ImmoPinModel * model, { model->app = app; }, false);
    view_set_context(app->pin_view, app);
    view_set_draw_callback(app->pin_view, immo_pin_draw);
    view_set_input_callback(app->pin_view, immo_pin_input);
    view_set_enter_callback(app->pin_view, immo_pin_enter);
    view_set_previous_callback(app->pin_view, immo_pin_previous);
    view_dispatcher_add_view(app->view_dispatcher, ImmoViewPin, app->pin_view);

    /* Live flow. */
    app->flow_view = view_alloc();
    view_allocate_model(app->flow_view, ViewModelTypeLocking, sizeof(ImmoFlowModel));
    with_view_model(app->flow_view, ImmoFlowModel * model, { model->app = app; }, false);
    view_set_context(app->flow_view, app);
    view_set_draw_callback(app->flow_view, immo_flow_draw);
    view_set_input_callback(app->flow_view, immo_flow_input);
    view_set_exit_callback(app->flow_view, immo_flow_exit);
    view_set_previous_callback(app->flow_view, immo_flow_previous);
    view_dispatcher_add_view(app->view_dispatcher, ImmoViewFlow, app->flow_view);

    /* Guided procedure. */
    app->guide_view = view_alloc();
    view_allocate_model(app->guide_view, ViewModelTypeLocking, sizeof(ImmoGuideModel));
    with_view_model(app->guide_view, ImmoGuideModel * model, { model->app = app; }, false);
    view_set_context(app->guide_view, app);
    view_set_draw_callback(app->guide_view, immo_guide_draw);
    view_set_input_callback(app->guide_view, immo_guide_input);
    view_set_exit_callback(app->guide_view, immo_guide_exit);
    view_set_previous_callback(app->guide_view, immo_guide_previous);
    view_dispatcher_add_view(app->view_dispatcher, ImmoViewGuide, app->guide_view);

    /* Text input (model / year / key hex / routine id). */
    app->text_input = text_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, ImmoViewText, text_input_get_view(app->text_input));
    view_set_previous_callback(text_input_get_view(app->text_input), immo_text_previous);

    /* Info text. */
    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_dispatcher_add_view(app->view_dispatcher, ImmoViewInfo, text_box_get_view(app->text_box));
    view_set_previous_callback(text_box_get_view(app->text_box), immo_info_previous);

    furi_timer_start(app->timer, furi_ms_to_ticks(IMMO_TIMER_MS));
    return app;
}

static void immo_app_free(ImmoApp* app) {
    /* Sync the global hub beep setting back before freeing. */
    if(app->hub != NULL) app->hub->beep_muted = app->muted;
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
    immo_link_stop(app);
    view_dispatcher_remove_view(app->view_dispatcher, ImmoViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, ImmoViewMake);
    view_dispatcher_remove_view(app->view_dispatcher, ImmoViewPin);
    view_dispatcher_remove_view(app->view_dispatcher, ImmoViewFlow);
    view_dispatcher_remove_view(app->view_dispatcher, ImmoViewGuide);
    view_dispatcher_remove_view(app->view_dispatcher, ImmoViewText);
    view_dispatcher_remove_view(app->view_dispatcher, ImmoViewInfo);
    submenu_free(app->submenu);
    submenu_free(app->make_submenu);
    view_free(app->pin_view);
    view_free(app->flow_view);
    view_free(app->guide_view);
    text_input_free(app->text_input);
    text_box_free(app->text_box);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t immo_run(HubState* hub) {
    /* Gated by the hub toggle (default OFF). If it is OFF the hub
     * shows the locked message and this never runs. */
    if(hub == NULL || !hub->immo_enabled) return 0;
    ImmoApp* app = immo_app_alloc(hub);
    view_dispatcher_switch_to_view(app->view_dispatcher, ImmoViewMenu);
    view_dispatcher_run(app->view_dispatcher);
    immo_app_free(app);
    return 0;
}
