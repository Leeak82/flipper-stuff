/*
 * mikey2.c — Mikey2 / Add-Key module for the UR2EZ Hub.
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
 * "Mikey2: ON" toggle is set (default OFF, persisted in the
 * hub settings file). If it is OFF, mikey2_run returns at once and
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
#include "mikey2_logic.h"

#define MIKEY2_TIMER_MS           100
#define MIKEY2_RESP_TIMEOUT_TICKS (2000 / MIKEY2_TIMER_MS) /* 2 s per command */
#define MIKEY2_RX_RING_SIZE       1024
#define MIKEY2_RESP_SIZE          256
#define MIKEY2_UART_BAUD          38400

#define MIKEY2_DATA_DIR "/ext/apps_data/mikey2"
#define MIKEY2_LOG_PATH "/ext/apps_data/mikey2/mikey2_log.txt"

typedef enum {
    Mikey2ViewMenu,
    Mikey2ViewMake,
    Mikey2ViewPin,
    Mikey2ViewFlow,
    Mikey2ViewGuide,
    Mikey2ViewText,
    Mikey2ViewInfo,
} Mikey2View;

typedef enum {
    Mikey2MenuVehicle,
    Mikey2MenuPin,
    Mikey2MenuLive,
    Mikey2MenuGuide,
    Mikey2MenuDemo,
    Mikey2MenuSupport,
    Mikey2MenuNoPin,
    Mikey2MenuAbout,
    Mikey2MenuExit,
} Mikey2MenuItem;

typedef enum {
    Mikey2TextNone,
    Mikey2TextModel,
    Mikey2TextYear,
    Mikey2TextKeyHex,
    Mikey2TextRoutine,
} Mikey2TextFor;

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
} Mikey2FlowStep;

typedef enum {
    GuideIdle,
    GuideLearn,
    GuideGm,
} Mikey2GuideKind;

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

    Mikey2Profile profile;
    bool profile_saved;
    bool demo;
    Mikey2Session session;

    /* PIN editor state. */
    int8_t pin_digits[MIKEY2_PIN_MAX_LEN];
    int pin_cursor;

    /* Text input state. */
    Mikey2TextFor text_for;
    char text_buf[40];

    /* Live flow state. */
    bool flow_active;
    Mikey2FlowStep flow_step;
    size_t flow_init_idx;
    uint32_t wait_ticks;
    bool busy;
    char flow_title[24];
    char flow_step_text[24];
    char flow_tx[24];
    char flow_rx[24];
    char flow_status[48];
    char flow_detail[64];
    Mikey2Result flow_result;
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
    uint8_t rx_ring[MIKEY2_RX_RING_SIZE];
    volatile size_t rx_head;
    volatile size_t rx_tail;
    char resp_buf[MIKEY2_RESP_SIZE];
    size_t resp_len;
    bool resp_ready;

    /* Guided procedure state. */
    bool guide_active;
    Mikey2GuideKind guide_kind;
    Mikey2LearnStep learn_step;
    Mikey2GmStep gm_step;
    int gm_cycle;
    uint32_t guide_elapsed_s;
    uint32_t guide_tick_acc;
    char guide_line1[24];
    char guide_line2[24];
    char guide_line3[24];
    bool guide_done;

    uint32_t tick;
    char info_text[2400];
    /* Heap buffers for SD writes (v1.1 BusFault fix): these were
     * 512- and 256-byte STACK buffers in mikey2_log_result /
     * mikey2_save_profile, called from timer + input callbacks on a
     * 4096-byte app thread. They live here now (heap, via the
     * malloc'd Mikey2App), never on the stack. */
    char log_rec[512];
    char profile_text[256];
} Mikey2App;

typedef struct {
    Mikey2App* app;
    int8_t digits[MIKEY2_PIN_MAX_LEN];
    int cursor;
    int count;
    char msg[32];
} Mikey2PinModel;

typedef struct {
    Mikey2App* app;
    char title[24];
    char step[24];
    char tx[24];
    char rx[24];
    char status[48];
    bool demo;
} Mikey2FlowModel;

typedef struct {
    Mikey2App* app;
    char line1[24];
    char line2[24];
    char line3[24];
} Mikey2GuideModel;

static const NotificationSequence mikey2_seq_beep = {
    &message_note_c6,
    &message_delay_50,
    &message_sound_off,
    NULL,
};

static void mikey2_beep(Mikey2App* app) {
    if(!app->muted) notification_message(app->notification, &mikey2_seq_beep);
}

/* ------------------------------------------------------------------ */
/* SD: profile save + result log (log never contains the PIN)          */
/* ------------------------------------------------------------------ */

static void mikey2_save_profile(Mikey2App* app) {
    if(app->storage == NULL) return;
    if(app->profile.model[0] == '\0') return;
    snprintf(app->profile.name, sizeof(app->profile.name), "%s", app->profile.model);
    char filename[40];
    mikey2_build_filename(app->profile.name, filename, sizeof(filename));
    char path[96];
    snprintf(path, sizeof(path), "%s/%s.txt", MIKEY2_DATA_DIR, filename);
    /* v1.1: text[] was a 256-byte stack buffer (424-byte frame).
     * It is app->profile_text (heap) now. */
    if(!mikey2_profile_serialize(&app->profile, app->profile_text, sizeof(app->profile_text)))
        return;
    storage_simply_mkdir(app->storage, MIKEY2_DATA_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        storage_file_write(file, app->profile_text, strlen(app->profile_text));
        storage_file_close(file);
    }
    storage_file_free(file);
    app->profile_saved = true;
}

static void
    mikey2_log_result(Mikey2App* app, const char* flow, Mikey2Result result, const char* detail) {
    if(app->storage == NULL) return;
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    char date_str[20];
    snprintf(
        date_str, sizeof(date_str), "%02u-%02u %02u:%02u", dt.month, dt.day, dt.hour, dt.minute);
    /* mikey2_result_record takes no PIN — the log can never hold one. */
    /* v1.1: rec[] was a 512-byte stack buffer (584-byte frame,
     * called from the 100 ms timer callback). It is app->log_rec
     * (heap) now. */
    mikey2_result_record(
        app->log_rec, sizeof(app->log_rec), date_str, &app->profile, flow, result, detail);
    storage_simply_mkdir(app->storage, MIKEY2_DATA_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, MIKEY2_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        storage_file_write(file, app->log_rec, strlen(app->log_rec));
        storage_file_close(file);
    }
    storage_file_free(file);
}

/* ------------------------------------------------------------------ */
/* UART (same transport as the OBD Gauges module)                      */
/* ------------------------------------------------------------------ */

static void
    mikey2_rx_callback(FuriHalSerialHandle* handle, FuriHalSerialRxEvent event, void* context) {
    Mikey2App* app = context;
    (void)handle;
    if(!(event & FuriHalSerialRxEventData)) return;
    while(furi_hal_serial_async_rx_available(handle)) {
        uint8_t b = furi_hal_serial_async_rx(handle);
        size_t next = (app->rx_head + 1) % MIKEY2_RX_RING_SIZE;
        if(next == app->rx_tail) break; /* ring full: drop, never block ISR */
        app->rx_ring[app->rx_head] = b;
        app->rx_head = next;
    }
}

static bool mikey2_drain_rx(Mikey2App* app) {
    bool done = false;
    while(app->rx_tail != app->rx_head) {
        uint8_t b = app->rx_ring[app->rx_tail];
        app->rx_tail = (app->rx_tail + 1) % MIKEY2_RX_RING_SIZE;
        if(b == '>') {
            app->resp_buf[app->resp_len] = '\0';
            app->resp_ready = true;
            done = true;
            break;
        }
        if(b == '\r' || b == '\n') {
            if(app->resp_len > 0 && app->resp_buf[app->resp_len - 1] != ' ' &&
               app->resp_len + 1 < MIKEY2_RESP_SIZE) {
                app->resp_buf[app->resp_len++] = ' ';
            }
            continue;
        }
        if(app->resp_len + 1 < MIKEY2_RESP_SIZE) {
            app->resp_buf[app->resp_len++] = (char)b;
        }
    }
    return done;
}

static void mikey2_link_stop(Mikey2App* app) {
    if(app->uart != NULL) {
        furi_hal_serial_async_rx_stop(app->uart);
        furi_hal_serial_deinit(app->uart);
        furi_hal_serial_control_release(app->uart);
        app->uart = NULL;
    }
    app->busy = false;
}

static bool mikey2_link_start(Mikey2App* app) {
    app->rx_head = 0;
    app->rx_tail = 0;
    app->uart = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(app->uart == NULL) return false;
    furi_hal_serial_init(app->uart, MIKEY2_UART_BAUD);
    furi_hal_serial_async_rx_start(app->uart, mikey2_rx_callback, app, false);
    return true;
}

/* Send one command. In Demo mode the reply is synthesized at once
 * (clearly labelled DEMO on screen) — no UART traffic at all. */
static void mikey2_send(Mikey2App* app, const char* cmd) {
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

static void mikey2_push_flow_model(Mikey2App* app);
static void mikey2_push_guide_model(Mikey2App* app);
static void mikey2_push_pin_model(Mikey2App* app);
static void mikey2_text_entered(void* context);

static void
    mikey2_flow_fail(Mikey2App* app, Mikey2Result result, const char* status, const char* detail) {
    app->flow_step = FlowFailed;
    app->flow_result = result;
    snprintf(app->flow_status, sizeof(app->flow_status), "%s", status);
    snprintf(app->flow_detail, sizeof(app->flow_detail), "%s", detail);
    app->flow_active = false;
    mikey2_link_stop(app);
    if(!app->flow_logged) {
        mikey2_log_result(app, app->demo ? "DEMO-LIVE" : "LIVE", result, detail);
        app->flow_logged = true;
    }
    mikey2_push_flow_model(app);
}

static void mikey2_flow_finish(Mikey2App* app, Mikey2Result result, const char* status) {
    app->flow_step = FlowDone;
    app->flow_result = result;
    snprintf(app->flow_status, sizeof(app->flow_status), "%s", status);
    app->flow_active = false;
    mikey2_link_stop(app);
    if(!app->flow_logged) {
        mikey2_log_result(app, app->demo ? "DEMO-LIVE" : "LIVE", result, app->flow_detail);
        app->flow_logged = true;
    }
    if(result == Mikey2ResultSuccess || result == Mikey2ResultDemoSuccess) mikey2_beep(app);
    mikey2_push_flow_model(app);
}

/* One step of the live flow: send the next command (once, when the
 * step is entered) or handle the reply / timeout. Called from the
 * 100 ms timer while flow_active. */
static void mikey2_flow_tick(Mikey2App* app) {
    if(!app->flow_active) return;
    mikey2_drain_rx(app);

    switch(app->flow_step) {
    case FlowElmInit: {
        if(!app->busy) {
            /* Send the next init command. */
            size_t count = 0;
            const char* cmd = mikey2_elm_init_cmd(app->flow_init_idx, &count);
            if(cmd == NULL) {
                /* Init done. Chrysler stops here: no public live
                 * sequence exists for SKIM/WIN. Generic UDS
                 * continues to the header + session. */
                if(app->profile.make == Mikey2MakeGenericUds) {
                    app->flow_step = FlowElmHeader;
                    app->flow_init_idx = 0;
                    snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Set header");
                } else {
                    mikey2_flow_fail(
                        app, Mikey2ResultNotSupported, "Live: NOT SUPPORTED", "no public routine");
                }
                break;
            }
            /* SKIM is VPW, not CAN: ATSP2 instead of ATSP6. */
            char step_cmd[16];
            if(app->flow_init_idx == 5 && app->profile.make == Mikey2MakeChryslerSkim) {
                snprintf(step_cmd, sizeof(step_cmd), "ATSP2");
                cmd = step_cmd;
            }
            snprintf(
                app->flow_step_text,
                sizeof(app->flow_step_text),
                "ELM init %u/%u",
                (unsigned)(app->flow_init_idx + 1),
                (unsigned)count);
            mikey2_send(app, cmd);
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
                mikey2_flow_fail(app, Mikey2ResultFailed, "ELM init failed", detail);
            } else {
                app->flow_init_idx++;
            }
        } else if(++app->wait_ticks > MIKEY2_RESP_TIMEOUT_TICKS) {
            mikey2_flow_fail(app, Mikey2ResultFailed, "NO DATA from ELM", "ELM init timeout");
        }
        break;
    }
    case FlowElmHeader: {
        /* Two sub-steps: ATSH <target>, then ATCRA <response>. */
        if(!app->busy) {
            if(app->flow_init_idx == 0) {
                char hdr[16];
                mikey2_elm_set_header(hdr, sizeof(hdr), app->target_id);
                mikey2_send(app, hdr);
            } else if(app->flow_init_idx == 1) {
                char filt[16];
                mikey2_elm_set_rx_filter(filt, sizeof(filt), mikey2_uds_resp_id(app->target_id));
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Set RX filter");
                mikey2_send(app, filt);
            } else {
                app->flow_step = FlowSession;
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Session 10 03");
                mikey2_send(app, "10 03");
            }
        } else if(app->resp_ready) {
            strncpy(app->flow_rx, app->resp_buf, sizeof(app->flow_rx) - 1);
            app->flow_rx[sizeof(app->flow_rx) - 1] = '\0';
            app->busy = false;
            if(strstr(app->resp_buf, "OK") == NULL) {
                mikey2_flow_fail(app, Mikey2ResultFailed, "Header failed", app->resp_buf);
            } else {
                app->flow_init_idx++;
            }
        } else if(++app->wait_ticks > MIKEY2_RESP_TIMEOUT_TICKS) {
            mikey2_flow_fail(app, Mikey2ResultFailed, "NO DATA from ELM", "header timeout");
        }
        break;
    }
    case FlowSession:
    case FlowSeed:
    case FlowKeySend:
    case FlowRoutineSend: {
        if(app->resp_ready) {
            uint8_t payload[16];
            size_t n = mikey2_elm_parse_hex(app->resp_buf, payload, sizeof(payload));
            strncpy(app->flow_rx, app->resp_buf, sizeof(app->flow_rx) - 1);
            app->flow_rx[sizeof(app->flow_rx) - 1] = '\0';
            app->busy = false;
            if(n == 0) {
                mikey2_flow_fail(app, Mikey2ResultFailed, "Bad reply", app->resp_buf);
                break;
            }
            Mikey2Resp r = mikey2_uds_parse(payload, n);
            if(r.kind == Mikey2RespNegative || r.kind == Mikey2RespPending) {
                char detail[64];
                snprintf(
                    detail, sizeof(detail), "7F %02X %02X %s", r.sid, r.nrc, mikey2_nrc_label(r.nrc));
                if(r.kind == Mikey2RespPending) {
                    /* 0x78: keep waiting, reset the timeout. */
                    app->wait_ticks = 0;
                    app->busy = true;
                    app->resp_ready = false;
                    break;
                }
                if(r.nrc == 0x35) {
                    /* Wrong key. One attempt only — never retried,
                     * and 3 bad keys lock the module. */
                    mikey2_flow_fail(app, Mikey2ResultFailed, "invalidKey - wrong key", detail);
                } else {
                    mikey2_flow_fail(app, Mikey2ResultFailed, "Denied", detail);
                }
                break;
            }
            if(r.kind != Mikey2RespPositive) {
                mikey2_flow_fail(app, Mikey2ResultFailed, "Bad reply", app->resp_buf);
                break;
            }
            if(app->flow_step == FlowSession) {
                app->session.session_open = true;
                app->flow_step = FlowSeed;
                snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Seed 27 01");
                mikey2_send(app, "27 01");
            } else if(app->flow_step == FlowSeed) {
                app->seed_len = r.seed_len;
                memcpy(app->seed, r.seed, r.seed_len);
                char seed_hex[24];
                mikey2_hex_format(seed_hex, sizeof(seed_hex), app->seed, app->seed_len);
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
        } else if(++app->wait_ticks > MIKEY2_RESP_TIMEOUT_TICKS) {
            mikey2_flow_fail(app, Mikey2ResultFailed, "NO DATA from module", "UDS timeout");
        }
        break;
    }
    default:
        /* FlowKeyWait / FlowRoutineWait / FlowVerify pause for the
         * user; FlowDone / FlowFailed are terminal. */
        break;
    }
    mikey2_push_flow_model(app);
}

/* ------------------------------------------------------------------ */
/* Model pushes                                                        */
/* ------------------------------------------------------------------ */

static void mikey2_push_flow_model(Mikey2App* app) {
    with_view_model(
        app->flow_view,
        Mikey2FlowModel * model,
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

static void mikey2_push_guide_model(Mikey2App* app) {
    with_view_model(
        app->guide_view,
        Mikey2GuideModel * model,
        {
            model->app = app;
            snprintf(model->line1, sizeof(model->line1), "%s", app->guide_line1);
            snprintf(model->line2, sizeof(model->line2), "%s", app->guide_line2);
            snprintf(model->line3, sizeof(model->line3), "%s", app->guide_line3);
        },
        true);
}

static int mikey2_pin_count(Mikey2App* app) {
    int n = 0;
    for(int i = 0; i < MIKEY2_PIN_MAX_LEN; i++) {
        if(app->pin_digits[i] < 0) break;
        n++;
    }
    return n;
}

static void mikey2_push_pin_model(Mikey2App* app) {
    with_view_model(
        app->pin_view,
        Mikey2PinModel * model,
        {
            model->app = app;
            for(int i = 0; i < MIKEY2_PIN_MAX_LEN; i++)
                model->digits[i] = app->pin_digits[i];
            model->cursor = app->pin_cursor;
            model->count = mikey2_pin_count(app);
            strncpy(model->msg, app->flow_status, sizeof(model->msg) - 1);
            model->msg[sizeof(model->msg) - 1] = '\0';
        },
        true);
}

/* ------------------------------------------------------------------ */
/* Timer: drives the live flow + the guide clocks                      */
/* ------------------------------------------------------------------ */

static void mikey2_guide_refresh_lines(Mikey2App* app) {
    if(app->guide_kind == GuideLearn) {
        switch(app->learn_step) {
        case Mikey2LearnKey1On:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Key 1 ON, hold 3-15s");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "OK when done, then OFF");
            break;
        case Mikey2LearnKey2On:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Key 2 ON within 15s");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "Wait 10s: chime+flash");
            break;
        case Mikey2LearnBlankOn:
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
        case Mikey2GmCycleOn: {
            uint32_t left = (app->guide_elapsed_s >= MIKEY2_GM_CYCLE_ON_S) ?
                                0 :
                                MIKEY2_GM_CYCLE_ON_S - app->guide_elapsed_s;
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
        case Mikey2GmCycleOff:
            snprintf(app->guide_line1, sizeof(app->guide_line1), "Key OFF, wait 5s");
            snprintf(app->guide_line2, sizeof(app->guide_line2), "OK when done");
            snprintf(
                app->guide_line3,
                sizeof(app->guide_line3),
                "Elapsed %lus%s",
                (unsigned long)app->guide_elapsed_s,
                app->demo ? "  DEMO" : "");
            break;
        case Mikey2GmStart:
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

static void mikey2_timer_callback(void* context) {
    Mikey2App* app = context;
    app->tick++;
    if(app->flow_active) mikey2_flow_tick(app);
    if(app->guide_active) {
        app->guide_tick_acc++;
        if(app->guide_tick_acc >= (1000 / MIKEY2_TIMER_MS)) {
            app->guide_tick_acc = 0;
            app->guide_elapsed_s++;
            mikey2_guide_refresh_lines(app);
            mikey2_push_guide_model(app);
        }
    }
}

/* ------------------------------------------------------------------ */
/* PIN view — dealer PIN digit editor, masked after entry              */
/* ------------------------------------------------------------------ */

static void mikey2_pin_draw(Canvas* canvas, void* context) {
    Mikey2PinModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "Enter dealer PIN");
    canvas_draw_str(canvas, 2, 19, "Your vehicle only.");
    canvas_draw_str(canvas, 2, 29, "Never guess - see No PIN?");
    char buf[32];
    int pos = 0;
    for(int i = 0; i < MIKEY2_PIN_MAX_LEN; i++) {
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

static bool mikey2_pin_input(InputEvent* event, void* context) {
    Mikey2App* app = context;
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
        mikey2_push_pin_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        app->pin_cursor += (event->key == InputKeyRight) ? 1 : -1;
        if(app->pin_cursor < 0) app->pin_cursor = MIKEY2_PIN_MAX_LEN - 1;
        if(app->pin_cursor >= MIKEY2_PIN_MAX_LEN) app->pin_cursor = 0;
        mikey2_push_pin_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        int n = mikey2_pin_count(app);
        char pin[MIKEY2_PIN_MAX_LEN + 1];
        for(int i = 0; i < n; i++)
            pin[i] = (char)('0' + app->pin_digits[i]);
        pin[n] = '\0';
        if(!mikey2_pin_valid(pin)) {
            snprintf(app->flow_status, sizeof(app->flow_status), "PIN must be 4-6 digits");
            mikey2_push_pin_model(app);
            return true;
        }
        snprintf(app->profile.pin, sizeof(app->profile.pin), "%s", pin);
        app->profile.has_pin = true;
        mikey2_save_profile(app);
        char mask[16];
        mikey2_pin_mask(mask, sizeof(mask), strlen(pin));
        snprintf(app->flow_status, sizeof(app->flow_status), "PIN saved %s", mask);
        mikey2_beep(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
        return true;
    }
    return false;
}

static uint32_t mikey2_pin_previous(void* context) {
    (void)context;
    return Mikey2ViewMenu;
}

static void mikey2_pin_enter(void* context) {
    Mikey2App* app = context;
    /* Start the editor from the saved PIN if there is one. */
    for(int i = 0; i < MIKEY2_PIN_MAX_LEN; i++)
        app->pin_digits[i] = -1;
    if(app->profile.has_pin) {
        size_t n = strlen(app->profile.pin);
        for(size_t i = 0; i < n && i < MIKEY2_PIN_MAX_LEN; i++) {
            app->pin_digits[i] = (int8_t)(app->profile.pin[i] - '0');
        }
    }
    app->pin_cursor = 0;
    app->flow_status[0] = '\0';
    mikey2_push_pin_model(app);
}

/* ------------------------------------------------------------------ */
/* Flow view                                                           */
/* ------------------------------------------------------------------ */

static void mikey2_flow_draw(Canvas* canvas, void* context) {
    Mikey2FlowModel* model = context;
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

static void mikey2_flow_abort(Mikey2App* app) {
    if(app->flow_active) {
        mikey2_log_result(
            app, app->demo ? "DEMO-LIVE" : "LIVE", Mikey2ResultAborted, "stopped by user");
        app->flow_active = false;
        mikey2_link_stop(app);
    }
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
}

static bool mikey2_flow_input(InputEvent* event, void* context) {
    Mikey2App* app = context;
    if(event->type != InputTypeShort) return false;
    if(event->key == InputKeyBack) {
        if(app->flow_step == FlowVerify) {
            /* The new key did not start the car. */
            snprintf(app->flow_detail, sizeof(app->flow_detail), "key did not start car");
            mikey2_flow_finish(app, Mikey2ResultFailed, "FAILED - key no start");
            return true;
        }
        mikey2_flow_abort(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        if(app->flow_step == FlowKeyWait) {
            /* Ask for the key (from the user's licensed tool). */
            app->text_for = Mikey2TextKeyHex;
            app->text_buf[0] = '\0';
            text_input_reset(app->text_input);
            text_input_set_header_text(app->text_input, "Key hex, e.g. DEADBEEF");
            text_input_set_result_callback(
                app->text_input,
                mikey2_text_entered,
                app,
                app->text_buf,
                sizeof(app->text_buf),
                false);
            view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewText);
            return true;
        }
        if(app->flow_step == FlowRoutineWait) {
            app->text_for = Mikey2TextRoutine;
            app->text_buf[0] = '\0';
            text_input_reset(app->text_input);
            text_input_set_header_text(app->text_input, "Routine hex or skip");
            text_input_set_result_callback(
                app->text_input,
                mikey2_text_entered,
                app,
                app->text_buf,
                sizeof(app->text_buf),
                false);
            view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewText);
            return true;
        }
        if(app->flow_step == FlowVerify) {
            snprintf(app->flow_detail, sizeof(app->flow_detail), "key starts car");
            mikey2_flow_finish(
                app,
                app->demo ? Mikey2ResultDemoSuccess : Mikey2ResultSuccess,
                app->demo ? "DEMO SUCCESS" : "SUCCESS - key works");
            return true;
        }
        if(app->flow_step == FlowDone || app->flow_step == FlowFailed) {
            view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
            return true;
        }
    }
    return false;
}

static uint32_t mikey2_flow_previous(void* context) {
    Mikey2App* app = context;
    mikey2_flow_abort(app);
    return Mikey2ViewMenu;
}

static void mikey2_flow_exit(void* context) {
    Mikey2App* app = context;
    if(app->flow_active) {
        app->flow_active = false;
        mikey2_link_stop(app);
    }
}

/* ------------------------------------------------------------------ */
/* Guide view                                                          */
/* ------------------------------------------------------------------ */

static void mikey2_guide_draw(Canvas* canvas, void* context) {
    Mikey2GuideModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "GUIDED ADD-KEY");
    canvas_draw_str(canvas, 2, 22, model->line1);
    canvas_draw_str(canvas, 2, 34, model->line2);
    canvas_draw_str(canvas, 2, 46, model->line3);
    canvas_draw_str(canvas, 2, 64, "OK = next  Back = stop");
}

static void mikey2_guide_finish(Mikey2App* app, const char* flow, const char* detail) {
    app->guide_done = true;
    app->guide_active = false;
    mikey2_log_result(
        app,
        app->demo ? "DEMO-GUIDE" : flow,
        app->demo ? Mikey2ResultDemoSuccess : Mikey2ResultSuccess,
        detail);
    mikey2_beep(app);
    snprintf(app->guide_line1, sizeof(app->guide_line1), "Done - key learned");
    snprintf(app->guide_line2, sizeof(app->guide_line2), "OK = back to menu");
    snprintf(app->guide_line3, sizeof(app->guide_line3), "%s", app->demo ? "DEMO" : "");
    mikey2_push_guide_model(app);
}

static bool mikey2_guide_input(InputEvent* event, void* context) {
    Mikey2App* app = context;
    if(event->type != InputTypeShort) return false;
    if(event->key == InputKeyBack) {
        if(app->guide_active) {
            mikey2_log_result(
                app, app->demo ? "DEMO-GUIDE" : "GUIDE", Mikey2ResultAborted, "stopped by user");
            app->guide_active = false;
        }
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
        return true;
    }
    if(event->key != InputKeyOk) return false;
    if(app->guide_done) {
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
        return true;
    }
    if(!app->guide_active) return false;

    if(app->guide_kind == GuideLearn) {
        switch(app->learn_step) {
        case Mikey2LearnKey1On:
            if(!app->demo && app->guide_elapsed_s < MIKEY2_LEARN_KEY1_MIN_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Hold 3s min");
                break;
            }
            if(!app->demo && app->guide_elapsed_s > MIKEY2_LEARN_KEY1_MAX_S) {
                app->guide_elapsed_s = 0;
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Too slow - restart");
                break;
            }
            app->learn_step = mikey2_learn_next(app->learn_step);
            app->guide_elapsed_s = 0;
            break;
        case Mikey2LearnKey2On:
            if(!app->demo && app->guide_elapsed_s < MIKEY2_LEARN_WAIT_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Wait for chime+flash");
                break;
            }
            if(!app->demo && app->guide_elapsed_s > 30) {
                app->guide_elapsed_s = 0;
                app->learn_step = Mikey2LearnKey1On;
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Too slow - restart");
                break;
            }
            app->learn_step = mikey2_learn_next(app->learn_step);
            app->guide_elapsed_s = 0;
            break;
        case Mikey2LearnBlankOn:
            if(!app->demo && app->guide_elapsed_s < MIKEY2_LEARN_WAIT_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Wait for chime");
                break;
            }
            if(!app->demo && app->guide_elapsed_s > MIKEY2_LEARN_BLANK_WITHIN_S) {
                app->guide_elapsed_s = 0;
                app->learn_step = Mikey2LearnKey1On;
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Too slow - restart");
                break;
            }
            app->learn_step = mikey2_learn_next(app->learn_step);
            mikey2_guide_finish(app, "GUIDE-LEARN", "customer learn, user confirmed");
            return true;
        default:
            break;
        }
    } else if(app->guide_kind == GuideGm) {
        switch(app->gm_step) {
        case Mikey2GmCycleOn:
            if(!app->demo && app->guide_elapsed_s < MIKEY2_GM_CYCLE_ON_S) {
                snprintf(
                    app->guide_line3,
                    sizeof(app->guide_line3),
                    "Wait - %lu min left",
                    (unsigned long)((MIKEY2_GM_CYCLE_ON_S - app->guide_elapsed_s) / 60));
                break;
            }
            app->gm_step = mikey2_gm_next(app->gm_step, app->gm_cycle);
            app->guide_elapsed_s = 0;
            break;
        case Mikey2GmCycleOff:
            if(!app->demo && app->guide_elapsed_s < MIKEY2_GM_OFF_S) {
                snprintf(app->guide_line3, sizeof(app->guide_line3), "Wait 5s");
                break;
            }
            app->gm_step = mikey2_gm_next(app->gm_step, app->gm_cycle);
            if(app->gm_step == Mikey2GmCycleOn) app->gm_cycle++;
            app->guide_elapsed_s = 0;
            break;
        case Mikey2GmStart:
            mikey2_guide_finish(app, "GUIDE-GM", "30-min relearn, user confirmed");
            return true;
        default:
            break;
        }
    }
    mikey2_guide_refresh_lines(app);
    mikey2_push_guide_model(app);
    return true;
}

static uint32_t mikey2_guide_previous(void* context) {
    Mikey2App* app = context;
    if(app->guide_active) {
        mikey2_log_result(app, "GUIDE", Mikey2ResultAborted, "stopped by user");
        app->guide_active = false;
    }
    return Mikey2ViewMenu;
}

static void mikey2_guide_exit(void* context) {
    Mikey2App* app = context;
    app->guide_active = false;
}

/* ------------------------------------------------------------------ */
/* Text input (model / year / key hex / routine id)                    */
/* ------------------------------------------------------------------ */

static void mikey2_ask_text(Mikey2App* app, Mikey2TextFor for_what, const char* header) {
    app->text_for = for_what;
    app->text_buf[0] = '\0';
    text_input_reset(app->text_input);
    text_input_set_header_text(app->text_input, header);
    text_input_set_result_callback(
        app->text_input, mikey2_text_entered, app, app->text_buf, sizeof(app->text_buf), false);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewText);
}

static void mikey2_show_info(Mikey2App* app, const char* text) {
    snprintf(app->info_text, sizeof(app->info_text), "%s", text);
    text_box_set_text(app->text_box, app->info_text);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewInfo);
}

static void mikey2_text_entered(void* context) {
    Mikey2App* app = context;
    switch(app->text_for) {
    case Mikey2TextModel: {
        if(app->text_buf[0] == '\0') {
            mikey2_show_info(app, "Enter a model first.");
            return;
        }
        strncpy(app->profile.model, app->text_buf, sizeof(app->profile.model) - 1);
        app->profile.model[sizeof(app->profile.model) - 1] = '\0';
        mikey2_ask_text(app, Mikey2TextYear, "Year e.g. 2012");
        return;
    }
    case Mikey2TextYear: {
        int year = atoi(app->text_buf);
        if(year < 1980 || year > 2030) {
            mikey2_show_info(app, "Year must be 1980-2030.");
            return;
        }
        app->profile.year = (uint16_t)year;
        mikey2_save_profile(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
        return;
    }
    case Mikey2TextKeyHex: {
        /* The key comes from the user's own licensed tool. One
         * send per session, no retry — enforced by the session. */
        uint8_t key[8];
        int n = mikey2_parse_hex_bytes(app->text_buf, key, sizeof(key));
        if(n < 1 || !mikey2_key_send_allowed(&app->session)) {
            mikey2_show_info(app, "Bad key hex, or key already sent this session.");
            return;
        }
        app->key_len = (size_t)n;
        memcpy(app->key_bytes, key, app->key_len);
        app->session.key_sent = true;
        char cmd[32];
        char hex[20];
        mikey2_hex_format(hex, sizeof(hex), key, app->key_len);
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
        mikey2_send(app, spaced);
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewFlow);
        return;
    }
    case Mikey2TextRoutine: {
        if(app->text_buf[0] == '\0' || strcmp(app->text_buf, "skip") == 0) {
            /* No routine: go straight to verify. */
            app->flow_step = FlowVerify;
            snprintf(app->flow_step_text, sizeof(app->flow_step_text), "Try the new key");
            snprintf(app->flow_status, sizeof(app->flow_status), "No routine - try key");
            mikey2_push_flow_model(app);
            view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewFlow);
            return;
        }
        uint32_t rid = 0;
        if(!mikey2_hex_parse(app->text_buf, &rid) || rid > 0xFFFF) {
            mikey2_show_info(app, "Bad routine ID hex.");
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
        mikey2_send(app, cmd);
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewFlow);
        return;
    }
    default:
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
        return;
    }
}

static uint32_t mikey2_text_previous(void* context) {
    Mikey2App* app = context;
    if(app->text_for == Mikey2TextKeyHex || app->text_for == Mikey2TextRoutine) {
        return Mikey2ViewFlow;
    }
    return Mikey2ViewMenu;
}

/* ------------------------------------------------------------------ */
/* Info screens: About / Support table / Why no guessing               */
/* ------------------------------------------------------------------ */

static void mikey2_show_about(Mikey2App* app) {
    snprintf(
        app->info_text,
        sizeof(app->info_text),
        "Mikey2 / Add Key v1.1\n"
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
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewInfo);
}

static void mikey2_show_support(Mikey2App* app) {
    size_t pos = 0;
    pos += (size_t)snprintf(
        app->info_text + pos, sizeof(app->info_text) - pos, "SUPPORT TABLE\nMade by UR2EZ\n\n");
    for(int m = 0; m < Mikey2MakeCount && pos < sizeof(app->info_text) - 200; m++) {
        const Mikey2Support* s = mikey2_support((Mikey2Make)m);
        if(s == NULL) continue;
        pos += (size_t)snprintf(
            app->info_text + pos,
            sizeof(app->info_text) - pos,
            "%s\nLive: %s\nGuide: %s\n%s\n%s\n\n",
            s->label,
            s->live == Mikey2LiveDiag ? "DIAG ONLY" : "NO",
            s->guide == Mikey2GuideCustomerLearn ? "Customer Learn" :
            s->guide == Mikey2GuideGmRelearn30   ? "GM 30-min relearn" :
                                                 "none",
            mikey2_pin_read_label(s->pin_read),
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
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewInfo);
}

static void mikey2_show_no_pin(Mikey2App* app) {
    /* v1.1 BusFault fix — the crash point. Was:
     *     char text[1800];
     *     mikey2_no_guess_text(text, sizeof(text));
     *     mikey2_show_info(app, text);
     * That is an 1808-byte stack frame (measured with
     * -fstack-usage) on a 4096-byte app thread, on top of the
     * ViewDispatcher + submenu frames, on the exact path
     * splash -> menu -> "No PIN? Read This". The stack blew out
     * and the Cortex-M raised a BusFault. The text (~1.4 KB)
     * lives in the heap info_text[2400] instead. Do NOT route
     * it through mikey2_show_info: snprintf with src == dst is
     * undefined behaviour, so the text box is set directly. */
    mikey2_no_guess_text(app->info_text, sizeof(app->info_text));
    text_box_set_text(app->text_box, app->info_text);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewInfo);
}

/* ------------------------------------------------------------------ */
/* Menu                                                                */
/* ------------------------------------------------------------------ */

static void mikey2_update_menu_labels(Mikey2App* app) {
    char buf[32];
    if(app->profile.has_pin) {
        char mask[16];
        mikey2_pin_mask(mask, sizeof(mask), strlen(app->profile.pin));
        snprintf(buf, sizeof(buf), "PIN: %s", mask);
    } else {
        snprintf(buf, sizeof(buf), "PIN: not set");
    }
    submenu_change_item_label(app->submenu, Mikey2MenuPin, buf);
    snprintf(buf, sizeof(buf), "Demo Mode: %s", app->demo ? "ON" : "OFF");
    submenu_change_item_label(app->submenu, Mikey2MenuDemo, buf);
}

static void mikey2_start_live(Mikey2App* app) {
    if(app->profile.model[0] == '\0') {
        mikey2_show_info(app, "Select vehicle first.");
        return;
    }
    /* Chrysler + Generic UDS need a dealer PIN before anything is
     * sent. GM needs no PIN (its live path is not supported
     * anyway, and the guided relearn is the working route). */
    if(!app->profile.has_pin && app->profile.make != Mikey2MakeGmPasskey) {
        mikey2_show_info(
            app,
            "Need dealer PIN - cannot proceed.\n\nNo PIN and no PIN read for this make: the app stops here. It never guesses. See 'No PIN? Read This'.");
        return;
    }
    mikey2_session_init(&app->session);
    app->flow_active = true;
    app->flow_step = FlowElmInit;
    app->flow_init_idx = 0;
    app->flow_logged = false;
    app->flow_result = Mikey2ResultAborted;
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
        app->flow_title, sizeof(app->flow_title), "LIVE: %s", mikey2_make_label(app->profile.make));
    snprintf(app->flow_step_text, sizeof(app->flow_step_text), "ELM init");
    snprintf(app->flow_status, sizeof(app->flow_status), "Connecting...");
    if(!app->demo && !mikey2_link_start(app)) {
        app->flow_active = false;
        mikey2_show_info(
            app,
            "No ELM327 adapter on UART.\n\nPlug the 3.3V TTL ELM327 into GPIO 13/14 and try again.");
        return;
    }
    mikey2_push_flow_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewFlow);
}

static void mikey2_start_guide(Mikey2App* app) {
    if(app->profile.model[0] == '\0') {
        mikey2_show_info(app, "Select vehicle first.");
        return;
    }
    const Mikey2Support* s = mikey2_support(app->profile.make);
    if(s == NULL || s->guide == Mikey2GuideNone) {
        mikey2_show_info(
            app,
            "No guided procedure for this make.\n\nGeneric UDS has no documented no-tool add-key procedure.");
        return;
    }
    app->guide_active = true;
    app->guide_done = false;
    app->guide_elapsed_s = 0;
    app->guide_tick_acc = 0;
    if(s->guide == Mikey2GuideCustomerLearn) {
        app->guide_kind = GuideLearn;
        app->learn_step = Mikey2LearnKey1On;
    } else {
        app->guide_kind = GuideGm;
        app->gm_step = Mikey2GmCycleOn;
        app->gm_cycle = 0;
    }
    mikey2_guide_refresh_lines(app);
    mikey2_push_guide_model(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewGuide);
}

static void mikey2_make_callback(void* context, uint32_t index) {
    Mikey2App* app = context;
    if(index >= Mikey2MakeCount) return;
    /* New vehicle: fresh profile, then model + year. */
    mikey2_profile_init(&app->profile);
    app->profile.make = (Mikey2Make)index;
    mikey2_ask_text(app, Mikey2TextModel, "Model e.g. Ram 1500");
}

static uint32_t mikey2_make_previous(void* context) {
    (void)context;
    return Mikey2ViewMenu;
}

static void mikey2_menu_callback(void* context, uint32_t index) {
    Mikey2App* app = context;
    switch(index) {
    case Mikey2MenuVehicle:
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMake);
        break;
    case Mikey2MenuPin:
        view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewPin);
        break;
    case Mikey2MenuLive:
        mikey2_start_live(app);
        break;
    case Mikey2MenuGuide:
        mikey2_start_guide(app);
        break;
    case Mikey2MenuDemo:
        app->demo = !app->demo;
        mikey2_update_menu_labels(app);
        break;
    case Mikey2MenuSupport:
        mikey2_show_support(app);
        break;
    case Mikey2MenuNoPin:
        mikey2_show_no_pin(app);
        break;
    case Mikey2MenuAbout:
        mikey2_show_about(app);
        break;
    case Mikey2MenuExit:
        view_dispatcher_stop(app->view_dispatcher);
        break;
    default:
        break;
    }
}

static bool mikey2_navigation_callback(void* context) {
    (void)context;
    /* Back from the menu returns to the hub. */
    return false;
}

static uint32_t mikey2_info_previous(void* context) {
    (void)context;
    return Mikey2ViewMenu;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / entry                                                */
/* ------------------------------------------------------------------ */

static Mikey2App* mikey2_app_alloc(HubState* hub) {
    Mikey2App* app = malloc(sizeof(Mikey2App));
    memset(app, 0, sizeof(Mikey2App));
    app->hub = hub;
    app->muted = (hub != NULL) && hub->beep_muted;
    mikey2_profile_init(&app->profile);
    mikey2_session_init(&app->session);
    app->target_id = 0x7E0; /* ISO 15765-4 physical request ID */
    for(int i = 0; i < MIKEY2_PIN_MAX_LEN; i++)
        app->pin_digits[i] = -1;

    app->gui = furi_record_open(RECORD_GUI);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->storage = furi_record_open(RECORD_STORAGE);

    app->timer = furi_timer_alloc(mikey2_timer_callback, FuriTimerTypePeriodic, app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, mikey2_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    /* Menu. */
    app->submenu = submenu_alloc();
    submenu_set_header(app->submenu, "Mikey2 / Add Key");
    submenu_add_item(app->submenu, "Select Vehicle", Mikey2MenuVehicle, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "PIN: not set", Mikey2MenuPin, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "Program Key (Live)", Mikey2MenuLive, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "Guided Add-Key", Mikey2MenuGuide, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "Demo Mode: OFF", Mikey2MenuDemo, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "Support Table", Mikey2MenuSupport, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "No PIN? Read This", Mikey2MenuNoPin, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "About & Limits", Mikey2MenuAbout, mikey2_menu_callback, app);
    submenu_add_item(app->submenu, "Back to Hub", Mikey2MenuExit, mikey2_menu_callback, app);
    view_dispatcher_add_view(app->view_dispatcher, Mikey2ViewMenu, submenu_get_view(app->submenu));

    /* Vehicle picker. */
    app->make_submenu = submenu_alloc();
    submenu_set_header(app->make_submenu, "Select Vehicle");
    for(int m = 0; m < Mikey2MakeCount; m++) {
        submenu_add_item(
            app->make_submenu, mikey2_make_label((Mikey2Make)m), (uint32_t)m, mikey2_make_callback, app);
    }
    view_dispatcher_add_view(
        app->view_dispatcher, Mikey2ViewMake, submenu_get_view(app->make_submenu));
    view_set_previous_callback(submenu_get_view(app->make_submenu), mikey2_make_previous);

    /* PIN editor. */
    app->pin_view = view_alloc();
    view_allocate_model(app->pin_view, ViewModelTypeLocking, sizeof(Mikey2PinModel));
    with_view_model(app->pin_view, Mikey2PinModel * model, { model->app = app; }, false);
    view_set_context(app->pin_view, app);
    view_set_draw_callback(app->pin_view, mikey2_pin_draw);
    view_set_input_callback(app->pin_view, mikey2_pin_input);
    view_set_enter_callback(app->pin_view, mikey2_pin_enter);
    view_set_previous_callback(app->pin_view, mikey2_pin_previous);
    view_dispatcher_add_view(app->view_dispatcher, Mikey2ViewPin, app->pin_view);

    /* Live flow. */
    app->flow_view = view_alloc();
    view_allocate_model(app->flow_view, ViewModelTypeLocking, sizeof(Mikey2FlowModel));
    with_view_model(app->flow_view, Mikey2FlowModel * model, { model->app = app; }, false);
    view_set_context(app->flow_view, app);
    view_set_draw_callback(app->flow_view, mikey2_flow_draw);
    view_set_input_callback(app->flow_view, mikey2_flow_input);
    view_set_exit_callback(app->flow_view, mikey2_flow_exit);
    view_set_previous_callback(app->flow_view, mikey2_flow_previous);
    view_dispatcher_add_view(app->view_dispatcher, Mikey2ViewFlow, app->flow_view);

    /* Guided procedure. */
    app->guide_view = view_alloc();
    view_allocate_model(app->guide_view, ViewModelTypeLocking, sizeof(Mikey2GuideModel));
    with_view_model(app->guide_view, Mikey2GuideModel * model, { model->app = app; }, false);
    view_set_context(app->guide_view, app);
    view_set_draw_callback(app->guide_view, mikey2_guide_draw);
    view_set_input_callback(app->guide_view, mikey2_guide_input);
    view_set_exit_callback(app->guide_view, mikey2_guide_exit);
    view_set_previous_callback(app->guide_view, mikey2_guide_previous);
    view_dispatcher_add_view(app->view_dispatcher, Mikey2ViewGuide, app->guide_view);

    /* Text input (model / year / key hex / routine id). */
    app->text_input = text_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, Mikey2ViewText, text_input_get_view(app->text_input));
    view_set_previous_callback(text_input_get_view(app->text_input), mikey2_text_previous);

    /* Info text. */
    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_dispatcher_add_view(app->view_dispatcher, Mikey2ViewInfo, text_box_get_view(app->text_box));
    view_set_previous_callback(text_box_get_view(app->text_box), mikey2_info_previous);

    furi_timer_start(app->timer, furi_ms_to_ticks(MIKEY2_TIMER_MS));
    return app;
}

static void mikey2_app_free(Mikey2App* app) {
    /* Sync the global hub beep setting back before freeing. */
    if(app->hub != NULL) app->hub->beep_muted = app->muted;
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
    mikey2_link_stop(app);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2ViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2ViewMake);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2ViewPin);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2ViewFlow);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2ViewGuide);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2ViewText);
    view_dispatcher_remove_view(app->view_dispatcher, Mikey2ViewInfo);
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

int32_t mikey2_run(HubState* hub) {
    /* Gated by the hub toggle (default OFF). If it is OFF the hub
     * shows the locked message and this never runs. */
    if(hub == NULL || !hub->mikey2_enabled) return 0;
    Mikey2App* app = mikey2_app_alloc(hub);
    view_dispatcher_switch_to_view(app->view_dispatcher, Mikey2ViewMenu);
    view_dispatcher_run(app->view_dispatcher);
    mikey2_app_free(app);
    return 0;
}
