/*
 * can_switches.c — "CAN Switches" Flipper Zero app (.fap, uFBT).
 *
 * A switch panel for a vehicle over CAN bus, with switches that
 * actually send — comfort functions ONLY (door lock/unlock,
 * windows, lights, trunk, horn). No brakes, steering, throttle,
 * airbags or transmission switches exist in this app, by design.
 *
 * SAFETY, by design (gates also in can_logic.c, unit-tested):
 *  - Default mode is LISTEN-ONLY. TX is OFF until the user
 *    explicitly enables "Allow Send" in the menu, through a
 *    warning screen. Every send needs TWO OK presses (arm, then
 *    send). No single-press sends, no auto-send, no hold-to-send.
 *  - One frame per confirmed press (max 3 ELM327 commands: protocol
 *    select, header, data — one CAN frame). Never continuous
 *    flooding. Every sent frame is logged to SD with a timestamp.
 *  - Every send screen says PARKED ONLY: vehicle parked, parking
 *    brake set, never send while driving.
 *
 * TRANSPORT — verified, not invented:
 *  - Flipper USART (GPIO 13 TX / 14 RX, 3.3 V TTL) at 38400 baud
 *    to an ELM327/STN-compatible UART adapter. ATSPn selects the
 *    CAN protocol, ATSH sets the transmit header (CAN ID), the
 *    data bytes that follow are sent as one CAN frame. ATMA is
 *    the listen/monitor mode. This is the documented ELM327
 *    AT-command set.
 *  - The Rabbit-Labs CAN Commander has its own Flipper app and
 *    firmware, and no documented command protocol for a
 *    third-party .fap to send arbitrary CAN frames through it was
 *    found in the workspace. This app does NOT claim CAN
 *    Commander integration. Its docs list Flipper UART 921600 /
 *    USB CLI 115200 / WiFi TCP 7777, but no send-frame command set.
 *  - ELM327 protocols top out at 500 kbit/s. 1 Mbit/s is listed
 *    in the bitrate menu and refused honestly (no ELM327 protocol).
 *  - Anthony's 2003 Dodge Ram 1500 has no CAN on its OBD2 port
 *    (Chrysler PCI / J1850 VPW, pin 2). CAN switches only work on
 *    2006+ CAN vehicles. The app shows NO DATA on that truck.
 *
 * A switch with no configured CAN ID shows NOT SET and does
 * nothing. IDs are learned in Listen mode (last seen ID -> a
 * switch slot) or edited on the Configure screen, and saved to
 * SD at /ext/apps_data/can_switches/config.txt. Demo mode
 * simulates the bus so the UI can be tested with no car — the
 * screen always says DEMO and nothing is sent.
 */
#include <furi.h>
#include <furi_hal_rtc.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_box.h>
#include <gui/modules/text_input.h>
#include <gui/canvas.h>
#include <lib/datetime/datetime.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>
#include <string.h>

#include "can_logic.h"
#include "hub_logic.h"

#define TAG              "CanSwitches"
#define CAN_TIMER_MS     100
#define CAN_CONFIG_DIR   "/ext/apps_data/can_switches"
#define CAN_CONFIG_PATH  "/ext/apps_data/can_switches/config.txt"
#define CAN_LOG_PATH     "/ext/apps_data/can_switches/sent.log"
#define CAN_UART_BAUD    38400
#define CAN_RX_RING_SIZE 512
#define CAN_LINE_SIZE    160
#define CAN_SEEN_MAX     8
#define CAN_DEMO_IDS     4

typedef enum {
    CanViewMenu,
    CanViewSwitches,
    CanViewListen,
    CanViewWinTest,
    CanViewConfig,
    CanViewWarn,
    CanViewInfo,
    CanViewName,
} CanView;

typedef enum {
    LinkOff,
    LinkInit,
    LinkReady,
    LinkMonitor,
    LinkSending,
    LinkError,
} LinkState;

/* Menu item indices — keep in sync with the submenu setup and
 * can_update_menu_labels(). */
#define CAN_MENU_SWITCHES 0
#define CAN_MENU_LISTEN   1
#define CAN_MENU_WINTEST  2
#define CAN_MENU_CONFIG   3
#define CAN_MENU_TX       4
#define CAN_MENU_BITRATE  5
#define CAN_MENU_SOUND    6
#define CAN_MENU_DEMO     7
#define CAN_MENU_ABOUT    8
#define CAN_MENU_EXIT     9

typedef struct {
    uint32_t id;
    bool ext;
    uint8_t dlc;
    uint8_t data[CAN_DATA_MAX];
    uint32_t count;
    uint32_t last_tick; /* timer tick of the last sighting */
} CanSeen;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    TextBox* text_box;
    View* switches_view;
    View* listen_view;
    View* wintest_view;
    View* config_view;
    View* warn_view;
    FuriTimer* timer;
    NotificationApp* notification;
    Storage* storage;
    HubState* hub; /* shared hub state: global beep setting */

    CanConfig cfg;
    CanConfig demo_cfg; /* demo-mode edits land here, never on SD */
    bool demo_cfg_loaded;
    bool cfg_dirty;

    /* Switch panel state. */
    int selected; /* 0..CAN_SWITCH_COUNT-1 */
    int scroll; /* first visible row */
    int armed; /* -1 = none, else switch idx awaiting confirm */
    char status[48]; /* bottom-line status text */

    /* Link / UART state. */
    LinkState link;
    FuriHalSerialHandle* uart;
    int init_step;
    int send_step;
    int send_idx; /* switch being sent, -1 = window frame */
    CanSwitchCfg send_frame; /* frame being sent (switch or window) */
    char send_label[24]; /* "Door Lock" or "Driver Up" */
    char send_sp[8];
    char send_hdr[24];
    char send_dat[32];
    uint32_t link_wait; /* ticks waiting for '>' prompt */
    bool prompt_seen;
    uint32_t last_sent_tick;
    char last_sent[64]; /* "Door Lock 0x123 01 00" */
    char last_sent_time[20];

    /* RX ring (written in ISR callback, drained by the timer). */
    uint8_t rx_ring[CAN_RX_RING_SIZE];
    volatile uint16_t rx_head;
    volatile uint16_t rx_tail;
    char rx_line[CAN_LINE_SIZE];
    size_t rx_line_len;

    /* Listen / learn state. */
    CanSeen seen[CAN_SEEN_MAX];
    uint8_t seen_count;
    int learn_target; /* switch slot OK will learn into */
    bool listen_active; /* true while the Listen view is open */
    uint32_t demo_tick;

    /* Configure screen state. */
    int cfg_sel; /* switch selected in the list */
    bool cfg_edit; /* true = editing one switch */
    int cfg_field; /* 0=NAME 1=FUNC 2=ID 3=EXT 4=DLC 5..12=D0..D7 13=SAVE 14=RESET */
    int cfg_digit; /* ID nibble position 0..7 (0 = MSB) */
    int cfg_edit_request; /* switch to open in edit mode, or -1 */
    char cfg_error[48]; /* validation error shown on the edit screen */
    char cfg_saved[24]; /* "Saved" / "Saved (DEMO)" confirmation */
    CanSwitchCfg cfg_edit_copy;

    /* Name editor (TextInput) — used by Configure (rename) and
     * Listen (learn with a typed name). */
    TextInput* text_input;
    char name_buf[16];
    int name_for; /* 0 = configure rename, 1 = learn switch */

    /* Window Motor Test state. */
    int win_sel; /* 0..CanWindowCount-1 */
    int win_dir; /* 0 = Up, 1 = Down */
    int win_armed; /* -1 = none, else 1 when armed */
    bool win_waiting; /* listening for a response after a send */
    uint32_t win_wait_until; /* tick when the 2 s listen ends */
    uint8_t win_seen_before; /* seen_count when the test send went out */
    bool win_resp_seen;
    char win_resp_id[16];
    char win_result[48];
    uint32_t win_sent_tick;

    uint32_t tick;
} CanSwitchesApp;

/* View models (written by the timer, drawn by the GUI). */
typedef struct {
    CanSwitchesApp* app;
    CanConfig cfg;
    int selected;
    int scroll;
    int armed;
    LinkState link;
    char status[48];
    char last_sent[64];
    char last_sent_time[20];
} CanSwitchesModel;

typedef struct {
    CanSwitchesApp* app;
    CanConfig cfg;
    CanSeen seen[CAN_SEEN_MAX];
    uint8_t seen_count;
    int learn_target;
    int match; /* switch index matching seen[0], or -1 */
    uint32_t tick;
    LinkState link;
    bool demo;
    char last_id[24];
} CanListenModel;

/* Learn targets: 0..7 = switches, 8..15 = window frames
 * (Driver Up/Down, Passenger Up/Down, Rear L Up/Down,
 * Rear R Up/Down). */
#define CAN_LEARN_COUNT (CAN_SWITCH_COUNT + CanWindowCount * 2)

typedef struct {
    CanSwitchesApp* app;
    CanConfig cfg;
    int sel;
    bool edit;
    int field;
    int digit;
    CanSwitchCfg edit_copy;
    char error[48];
    char saved[24];
} CanConfigModel;

static const NotificationSequence can_seq_beep = {
    &message_note_c6,
    &message_delay_50,
    &message_sound_off,
    NULL,
};

static const char* can_link_label(LinkState link) {
    switch(link) {
    case LinkOff:
        return "OFF";
    case LinkInit:
        return "LINKING";
    case LinkReady:
        return "READY";
    case LinkMonitor:
        return "LISTEN";
    case LinkSending:
        return "SENDING";
    case LinkError:
        return "LINK ERR";
    default:
        return "?";
    }
}

/* One switch row that fits the 128 px screen (~21 chars at
 * FontSecondary): prefix + name (truncated to fit) + ID. */
static void can_row_str(
    char* dst,
    size_t size,
    const char* prefix,
    const CanSwitchCfg* sw,
    int idx,
    const char* id_buf) {
    char name[24];
    can_switch_display_name(sw, idx, name, sizeof(name));
    int id_len = (int)strlen(id_buf);
    int name_w = 21 - 2 - id_len; /* prefix + space + name + space + id */
    if(name_w < 6) name_w = 6;
    if(name_w > 13) name_w = 13;
    char name_buf[16];
    /* Truncate the name to name_w chars (bounded copy, no warning). */
    size_t copy = (size_t)name_w;
    size_t len = strlen(name);
    if(len > copy) len = copy;
    memcpy(name_buf, name, len);
    name_buf[len] = '\0';
    snprintf(dst, size, "%s %s %s", prefix, name_buf, id_buf);
}

/* ------------------------------------------------------------------ */
/* SD: config save/load + sent-frame log                               */
/* ------------------------------------------------------------------ */

static void can_save_config(CanSwitchesApp* app) {
    char text[1024];
    if(!can_config_serialize(&app->cfg, text, sizeof(text))) return;
    if(app->storage == NULL) return;
    storage_simply_mkdir(app->storage, CAN_CONFIG_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, CAN_CONFIG_PATH, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        storage_file_write(file, text, strlen(text));
        storage_file_close(file);
    }
    storage_file_free(file);
    app->cfg_dirty = false;
}

static void can_load_config(CanSwitchesApp* app) {
    can_config_defaults(&app->cfg);
    if(app->storage == NULL) return;
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, CAN_CONFIG_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char text[1024];
        size_t n = storage_file_read(file, text, sizeof(text) - 1);
        text[n] = '\0';
        storage_file_close(file);
        can_config_parse(text, &app->cfg);
    }
    storage_file_free(file);
}

/* --- Active config (live vs demo) --- */

/* The config the UI reads/writes: the demo copy while Demo mode
 * is on (edits touch demo_cfg only, never SD), the real config
 * otherwise. */
static CanConfig* can_active_cfg(CanSwitchesApp* app) {
    if(app->cfg.demo && app->demo_cfg_loaded) return &app->demo_cfg;
    return &app->cfg;
}

/* Save the active config: in Demo mode there is no SD save at
 * all (demo edits are session-only); otherwise the real config
 * is written to config.txt immediately. */
static void can_active_save(CanSwitchesApp* app) {
    if(app->cfg.demo) {
        app->cfg_dirty = false;
        return;
    }
    can_save_config(app);
}

/* Entering Demo mode snapshots the real config into demo_cfg;
 * leaving Demo mode drops it. */
static void can_demo_sync(CanSwitchesApp* app) {
    if(app->cfg.demo) {
        app->demo_cfg = app->cfg;
        app->demo_cfg_loaded = true;
    } else {
        app->demo_cfg_loaded = false;
    }
}

static void can_log_sent_frame(
    CanSwitchesApp* app,
    const CanSwitchCfg* frame,
    const char* label,
    bool demo) {
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    char id_buf[16], data_buf[32];
    can_fmt_id(id_buf, sizeof(id_buf), frame->id, frame->ext);
    can_fmt_data(data_buf, sizeof(data_buf), frame->data, frame->dlc);
    snprintf(
        app->last_sent_time,
        sizeof(app->last_sent_time),
        "%02u-%02u %02u:%02u:%02u",
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second);
    snprintf(app->last_sent, sizeof(app->last_sent), "%s %s %s", label, id_buf, data_buf);
    if(app->storage == NULL) return;
    storage_simply_mkdir(app->storage, CAN_CONFIG_DIR);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, CAN_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        char line[160];
        snprintf(
            line,
            sizeof(line),
            "%s, %s, %s, %s, %s\n",
            app->last_sent_time,
            label,
            id_buf,
            data_buf,
            demo ? "DEMO" : "TX");
        storage_file_write(file, line, strlen(line));
        storage_file_close(file);
    }
    storage_file_free(file);
}

/* ------------------------------------------------------------------ */
/* UART link (ELM327/STN over Flipper USART, 38400 baud)               */
/* ------------------------------------------------------------------ */

static void
    can_rx_callback(FuriHalSerialHandle* handle, FuriHalSerialRxEvent event, void* context) {
    CanSwitchesApp* app = context;
    if((event & FuriHalSerialRxEventData) == 0) return;
    while(furi_hal_serial_async_rx_available(handle)) {
        uint8_t b = furi_hal_serial_async_rx(handle);
        uint16_t next = (uint16_t)((app->rx_head + 1) % CAN_RX_RING_SIZE);
        if(next == app->rx_tail) break; /* ring full: drop */
        app->rx_ring[app->rx_head] = b;
        app->rx_head = next;
    }
}

static void can_uart_send(CanSwitchesApp* app, const char* cmd) {
    if(app->uart == NULL || cmd == NULL) return;
    furi_hal_serial_tx(app->uart, (const uint8_t*)cmd, strlen(cmd));
    furi_hal_serial_tx(app->uart, (const uint8_t*)"\r", 1);
    furi_hal_serial_tx_wait_complete(app->uart);
}

/* Init commands, one per timer step, waiting for the '>' prompt:
 * ATZ reset, ATE0 echo off, ATS0 spaces off, ATH1 headers on
 * (so ATMA lines carry the CAN ID), ATSPn protocol select. */
static const char* can_init_cmds(int step, CanSwitchesApp* app, char* sp_buf, size_t sp_size) {
    switch(step) {
    case 0:
        return "ATZ";
    case 1:
        return "ATE0";
    case 2:
        return "ATS0";
    case 3:
        return "ATH1";
    case 4:
        if(can_bitrate_sp_cmd(app->cfg.bitrate_kbps, false, sp_buf, sp_size)) return sp_buf;
        return NULL;
    default:
        return NULL;
    }
}
#define CAN_INIT_STEPS 5

static bool can_link_start(CanSwitchesApp* app) {
    if(app->cfg.demo) {
        app->link = LinkReady; /* demo pretends the link is up */
        return true;
    }
    if(app->cfg.bitrate_kbps == CAN_BITRATE_1000) {
        /* No ELM327 protocol for 1M — refuse before touching UART. */
        app->link = LinkError;
        snprintf(app->status, sizeof(app->status), "1M NOT SUPPORTED");
        return false;
    }
    app->uart = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(app->uart == NULL) {
        app->link = LinkError;
        snprintf(app->status, sizeof(app->status), "UART BUSY");
        return false;
    }
    furi_hal_serial_init(app->uart, CAN_UART_BAUD);
    app->rx_head = 0;
    app->rx_tail = 0;
    app->rx_line_len = 0;
    app->prompt_seen = false;
    furi_hal_serial_async_rx_start(app->uart, can_rx_callback, app, false);
    app->link = LinkInit;
    app->init_step = 0;
    app->link_wait = 0;
    char sp[8];
    const char* cmd = can_init_cmds(0, app, sp, sizeof(sp));
    if(cmd != NULL) can_uart_send(app, cmd);
    return true;
}

static void can_link_stop(CanSwitchesApp* app) {
    if(app->link == LinkMonitor && app->uart != NULL) {
        /* Any character stops ATMA monitoring. */
        furi_hal_serial_tx(app->uart, (const uint8_t*)"\r", 1);
        furi_hal_serial_tx_wait_complete(app->uart);
    }
    if(app->uart != NULL) {
        furi_hal_serial_async_rx_stop(app->uart);
        furi_hal_serial_deinit(app->uart);
        furi_hal_serial_control_release(app->uart);
        app->uart = NULL;
    }
    app->link = LinkOff;
}

/* Record a seen CAN ID (newest first, count repeats). */
static void
    can_record_seen(CanSwitchesApp* app, uint32_t id, bool ext, uint8_t dlc, uint8_t* data) {
    for(uint8_t i = 0; i < app->seen_count; i++) {
        if(app->seen[i].id == id && app->seen[i].ext == ext) {
            app->seen[i].count++;
            app->seen[i].dlc = dlc;
            app->seen[i].last_tick = app->tick;
            if(data != NULL) memcpy(app->seen[i].data, data, dlc);
            return;
        }
    }
    if(app->seen_count < CAN_SEEN_MAX) {
        memmove(&app->seen[1], &app->seen[0], app->seen_count * sizeof(CanSeen));
        app->seen[0].id = id;
        app->seen[0].ext = ext;
        app->seen[0].dlc = dlc;
        app->seen[0].count = 1;
        app->seen[0].last_tick = app->tick;
        if(data != NULL) memcpy(app->seen[0].data, data, dlc);
        app->seen_count++;
    } else {
        memmove(&app->seen[1], &app->seen[0], (CAN_SEEN_MAX - 1) * sizeof(CanSeen));
        app->seen[0].id = id;
        app->seen[0].ext = ext;
        app->seen[0].dlc = dlc;
        app->seen[0].count = 1;
        app->seen[0].last_tick = app->tick;
        if(data != NULL) memcpy(app->seen[0].data, data, dlc);
    }
}

static void can_handle_rx_line(CanSwitchesApp* app, const char* line) {
    if(line == NULL || line[0] == '\0') return;
    if(app->link == LinkMonitor) {
        uint32_t id = 0;
        bool ext = false;
        uint8_t data[CAN_DATA_MAX];
        uint8_t dlc = 0;
        if(can_parse_monitor_line(line, &id, &ext, data, &dlc)) {
            can_record_seen(app, id, ext, dlc, data);
        }
    }
}

/* Drain the ISR ring into lines; '>' sets prompt_seen. */
static void can_drain_rx(CanSwitchesApp* app) {
    while(app->rx_tail != app->rx_head) {
        uint8_t b = app->rx_ring[app->rx_tail];
        app->rx_tail = (uint16_t)((app->rx_tail + 1) % CAN_RX_RING_SIZE);
        if(b == '>') {
            app->prompt_seen = true;
            continue;
        }
        if(b == '\r' || b == '\n') {
            if(app->rx_line_len > 0) {
                app->rx_line[app->rx_line_len] = '\0';
                can_handle_rx_line(app, app->rx_line);
                app->rx_line_len = 0;
            }
            continue;
        }
        if(app->rx_line_len < sizeof(app->rx_line) - 1) {
            app->rx_line[app->rx_line_len++] = (char)b;
        }
    }
}

/* One confirmed send: build the frame, then the timer walks the
 * steps (protocol select -> header -> data), waiting for '>'
 * after each. Demo mode never touches the UART. */
static bool
    can_start_send_frame(CanSwitchesApp* app, const CanSwitchCfg* frame, const char* label) {
    if(app->cfg.demo) {
        can_log_sent_frame(app, frame, label, true);
        app->last_sent_tick = app->tick;
        snprintf(app->status, sizeof(app->status), "DEMO SENT");
        if(app->cfg.sound) notification_message(app->notification, &can_seq_beep);
        notification_message(app->notification, &sequence_single_vibro);
        return true;
    }
    if(!can_frame_build(
           frame, app->send_hdr, sizeof(app->send_hdr), app->send_dat, sizeof(app->send_dat))) {
        return false;
    }
    if(!can_bitrate_sp_cmd(app->cfg.bitrate_kbps, frame->ext, app->send_sp, sizeof(app->send_sp))) {
        snprintf(app->status, sizeof(app->status), "1M NOT SUPPORTED");
        return false;
    }
    app->send_frame = *frame;
    snprintf(app->send_label, sizeof(app->send_label), "%s", label);
    app->send_step = 0;
    app->link_wait = 0;
    app->prompt_seen = false;
    app->link = LinkSending;
    can_uart_send(app, app->send_sp);
    return true;
}

static bool can_start_send(CanSwitchesApp* app, int idx) {
    CanConfig* cfg = can_active_cfg(app);
    char label[24];
    can_switch_display_name(&cfg->sw[idx], idx, label, sizeof(label));
    app->send_idx = idx;
    return can_start_send_frame(app, &cfg->sw[idx], label);
}

static void can_finish_send(CanSwitchesApp* app) {
    can_log_sent_frame(app, &app->send_frame, app->send_label, false);
    app->last_sent_tick = app->tick;
    snprintf(app->status, sizeof(app->status), "SENT OK");
    if(app->cfg.sound) notification_message(app->notification, &can_seq_beep);
    notification_message(app->notification, &sequence_single_vibro);
    app->link = LinkReady;
}

/* ------------------------------------------------------------------ */
/* Timer (100 ms): drain RX, walk the link state machine, demo bus   */
/* ------------------------------------------------------------------ */

static void can_push_switches_model(CanSwitchesApp* app);
static void can_push_listen_model(CanSwitchesApp* app);
static void can_push_config_model(CanSwitchesApp* app);
static void can_push_wintest_model(CanSwitchesApp* app);
static void can_name_entered(void* context);

static const uint32_t can_demo_ids[CAN_DEMO_IDS] = {0x123, 0x2F0, 0x18DAF101u, 0x7E8};

static void can_timer_callback(void* context) {
    CanSwitchesApp* app = context;
    app->tick++;

    if(app->cfg.demo) {
        /* Simulated bus: a new fake ID every ~2 s in Listen. */
        if(app->link == LinkMonitor && (app->tick % 20) == 0) {
            uint32_t id = can_demo_ids[(app->demo_tick++) % CAN_DEMO_IDS];
            uint8_t data[2] = {0x01, 0x00};
            can_record_seen(app, id, id > CAN_ID_11BIT_MAX, 2, data);
        }
    } else if(app->link != LinkOff && app->link != LinkError) {
        can_drain_rx(app);
        app->link_wait++;
        if(app->link == LinkInit) {
            if(app->prompt_seen || app->link_wait > 30) {
                app->prompt_seen = false;
                app->link_wait = 0;
                app->init_step++;
                if(app->init_step >= CAN_INIT_STEPS) {
                    app->link = LinkReady;
                    snprintf(app->status, sizeof(app->status), "READY");
                } else {
                    char sp[8];
                    const char* cmd = can_init_cmds(app->init_step, app, sp, sizeof(sp));
                    if(cmd != NULL) {
                        can_uart_send(app, cmd);
                    } else {
                        app->link = LinkError;
                        snprintf(app->status, sizeof(app->status), "LINK ERR");
                    }
                }
            }
        } else if(app->link == LinkSending) {
            if(app->prompt_seen || app->link_wait > 30) {
                app->prompt_seen = false;
                app->link_wait = 0;
                app->send_step++;
                if(app->send_step == 1) {
                    can_uart_send(app, app->send_hdr);
                } else if(app->send_step == 2) {
                    can_uart_send(app, app->send_dat);
                } else if(app->send_step >= 3) {
                    can_finish_send(app);
                }
            }
        }
    }

    /* Listen view open and link ready: start ATMA monitoring. */
    if(app->listen_active && !app->cfg.demo && app->link == LinkReady) {
        can_uart_send(app, "ATMA");
        app->link = LinkMonitor;
    }

    /* Window Motor Test: after a send, listen 2 s for a response. */
    if(app->win_waiting) {
        if(app->cfg.demo) {
            /* Demo simulates a response a moment after the send. */
            if(app->tick >= app->win_wait_until - 15) {
                app->win_resp_seen = true;
                snprintf(app->win_resp_id, sizeof(app->win_resp_id), "0x2F0");
                snprintf(app->win_result, sizeof(app->win_result), "Response seen (DEMO)");
                app->win_waiting = false;
            }
        } else {
            if(app->link == LinkReady) {
                can_uart_send(app, "ATMA");
                app->link = LinkMonitor;
            }
            if(app->seen_count > app->win_seen_before) {
                char id_buf[16];
                can_fmt_id(id_buf, sizeof(id_buf), app->seen[0].id, app->seen[0].ext);
                app->win_resp_seen = true;
                snprintf(app->win_resp_id, sizeof(app->win_resp_id), "%s", id_buf);
                snprintf(app->win_result, sizeof(app->win_result), "Response seen");
                app->win_waiting = false;
            } else if(app->tick >= app->win_wait_until) {
                app->win_resp_seen = false;
                snprintf(
                    app->win_result, sizeof(app->win_result), "No response — check ID/wiring");
                app->win_waiting = false;
            }
        }
    }

    can_push_switches_model(app);
    can_push_listen_model(app);
    can_push_config_model(app);
    can_push_wintest_model(app);
}

/* ------------------------------------------------------------------ */
/* Switch panel view                                                   */
/* ------------------------------------------------------------------ */

static void can_push_switches_model(CanSwitchesApp* app) {
    with_view_model(
        app->switches_view,
        CanSwitchesModel * model,
        {
            model->cfg = *can_active_cfg(app);
            model->selected = app->selected;
            model->scroll = app->scroll;
            model->armed = app->armed;
            model->link = app->cfg.demo ? LinkReady : app->link;
            snprintf(model->status, sizeof(model->status), "%s", app->status);
            snprintf(model->last_sent, sizeof(model->last_sent), "%s", app->last_sent);
            snprintf(
                model->last_sent_time, sizeof(model->last_sent_time), "%s", app->last_sent_time);
        },
        true);
}

static void can_switches_draw(Canvas* canvas, void* context) {
    CanSwitchesModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    /* Line 1: title + bus state + TX state. */
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    snprintf(
        buf,
        sizeof(buf),
        "SWITCHES %s %s",
        model->cfg.demo ? "DEMO" : can_link_label(model->link),
        model->cfg.tx_enabled ? "TX ON" : "TX OFF");
    canvas_draw_str(canvas, 2, 9, buf);

    /* Rows: 4 visible, selected marked ">", armed marked "!". */
    for(int row = 0; row < 4; row++) {
        int idx = model->scroll + row;
        if(idx >= CAN_SWITCH_COUNT) break;
        int y = 20 + row * 10;
        const CanSwitchCfg* sw = &model->cfg.sw[idx];
        char id_buf[16];
        if(sw->configured) {
            can_fmt_id(id_buf, sizeof(id_buf), sw->id, sw->ext);
        } else {
            snprintf(id_buf, sizeof(id_buf), "NOT SET");
        }
        can_row_str(
            buf,
            sizeof(buf),
            (idx == model->armed)    ? "!" :
            (idx == model->selected) ? ">" :
                                       " ",
            sw,
            idx,
            id_buf);
        canvas_draw_str(canvas, 2, y, buf);
    }

    /* Last sent + status. */
    canvas_set_font(canvas, FontSecondary);
    if(model->last_sent_time[0] != '\0') {
        snprintf(buf, sizeof(buf), "Last: %s", model->last_sent_time);
        canvas_draw_str(canvas, 2, 55, buf);
    }
    canvas_draw_str(canvas, 2, 64, model->status[0] != '\0' ? model->status : "PARKED ONLY");
}

static bool can_switches_input(InputEvent* event, void* context) {
    CanSwitchesApp* app = context;
    /* Long OK: jump to the edit screen for the selected switch. */
    if(event->type == InputTypeLong && event->key == InputKeyOk) {
        app->cfg_edit_request = app->selected;
        app->cfg_sel = app->selected;
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewConfig);
        return true;
    }
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;

    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        int dir = (event->key == InputKeyUp) ? -1 : 1;
        app->armed = -1;
        app->selected += dir;
        if(app->selected < 0) app->selected = CAN_SWITCH_COUNT - 1;
        if(app->selected >= CAN_SWITCH_COUNT) app->selected = 0;
        if(app->selected < app->scroll) app->scroll = app->selected;
        if(app->selected > app->scroll + 3) app->scroll = app->selected - 3;
        snprintf(app->status, sizeof(app->status), "PARKED ONLY");
        can_push_switches_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        int dir = (event->key == InputKeyRight) ? 4 : -4;
        app->armed = -1;
        app->selected += dir;
        if(app->selected < 0) app->selected = 0;
        if(app->selected >= CAN_SWITCH_COUNT) app->selected = CAN_SWITCH_COUNT - 1;
        if(app->selected < app->scroll) app->scroll = app->selected;
        if(app->selected > app->scroll + 3) app->scroll = app->selected - 3;
        can_push_switches_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        int idx = app->selected;
        CanConfig* cfg = can_active_cfg(app);
        if(app->armed == idx) {
            /* Second OK: the confirm press — send (or refuse). */
            app->armed = -1;
            CanSendReason reason = CanSendOk;
            if(app->cfg.demo) {
                can_start_send(app, idx);
            } else if(can_send_allowed(cfg, idx, true, &reason)) {
                if(app->link != LinkReady) {
                    snprintf(app->status, sizeof(app->status), "LINK NOT READY");
                } else {
                    can_start_send(app, idx);
                }
            } else {
                snprintf(app->status, sizeof(app->status), "%s", can_send_reason_label(reason));
            }
        } else {
            /* First OK: arm, or explain why it cannot arm. */
            CanSendReason reason = CanSendOk;
            if(app->cfg.demo) {
                app->armed = idx;
                snprintf(app->status, sizeof(app->status), "DEMO ARMED");
            } else if(can_send_allowed(cfg, idx, true, &reason)) {
                app->armed = idx;
                snprintf(app->status, sizeof(app->status), "ARMED - OK AGAIN");
            } else if(reason == CanSendNotArmed) {
                app->armed = idx;
                snprintf(app->status, sizeof(app->status), "ARMED - OK AGAIN");
            } else {
                snprintf(app->status, sizeof(app->status), "%s", can_send_reason_label(reason));
            }
        }
        can_push_switches_model(app);
        return true;
    }
    return false;
}

static void can_switches_enter(void* context) {
    CanSwitchesApp* app = context;
    app->armed = -1;
    snprintf(app->status, sizeof(app->status), "PARKED ONLY");
    if(app->cfg.demo) {
        app->link = LinkReady;
    } else {
        can_link_start(app);
    }
    furi_timer_start(app->timer, furi_ms_to_ticks(CAN_TIMER_MS));
}

static void can_switches_exit(void* context) {
    CanSwitchesApp* app = context;
    furi_timer_stop(app->timer);
    app->armed = -1;
    if(!app->cfg.demo)
        can_link_stop(app);
    else
        app->link = LinkOff;
}

static uint32_t can_switches_previous(void* context) {
    (void)context;
    return CanViewMenu;
}

/* ------------------------------------------------------------------ */
/* Listen / learn view                                                 */
/* ------------------------------------------------------------------ */

static void can_push_listen_model(CanSwitchesApp* app) {
    with_view_model(
        app->listen_view,
        CanListenModel * model,
        {
            model->cfg = *can_active_cfg(app);
            model->demo = app->cfg.demo;
            model->link = app->cfg.demo ? LinkMonitor : app->link;
            model->seen_count = app->seen_count;
            model->learn_target = app->learn_target;
            model->tick = app->tick;
            model->match = -1;
            if(app->seen_count > 0) {
                CanConfig* cfg = can_active_cfg(app);
                model->match = can_switch_match(
                    cfg, app->seen[0].id, app->seen[0].ext, app->seen[0].data, app->seen[0].dlc);
            }
            for(uint8_t i = 0; i < CAN_SEEN_MAX; i++)
                model->seen[i] = app->seen[i];
            if(app->seen_count > 0) {
                char id_buf[16];
                can_fmt_id(id_buf, sizeof(id_buf), app->seen[0].id, app->seen[0].ext);
                snprintf(model->last_id, sizeof(model->last_id), "%s", id_buf);
            } else {
                snprintf(model->last_id, sizeof(model->last_id), "none yet");
            }
        },
        true);
}

static void can_listen_draw(Canvas* canvas, void* context) {
    CanListenModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    snprintf(
        buf, sizeof(buf), "SWITCH TEST %s", model->demo ? "DEMO" : can_link_label(model->link));
    canvas_draw_str(canvas, 2, 9, buf);

    if(model->seen_count == 0) {
        canvas_draw_str(canvas, 2, 22, "No CAN IDs seen yet.");
        canvas_draw_str(canvas, 2, 32, "Press a switch in the");
        canvas_draw_str(canvas, 2, 42, "car - its frame shows");
        canvas_draw_str(canvas, 2, 52, "here live. Listen-only,");
        canvas_draw_str(canvas, 2, 62, "nothing is sent.");
    } else {
        /* Most recent frame, with match + age + hit count. */
        char id_buf[16], data_buf[16];
        can_fmt_id(id_buf, sizeof(id_buf), model->seen[0].id, model->seen[0].ext);
        can_fmt_data(data_buf, sizeof(data_buf), model->seen[0].data, model->seen[0].dlc);
        uint32_t age_s = (model->tick - model->seen[0].last_tick) / 10;
        snprintf(
            buf,
            sizeof(buf),
            "%s x%lu %lus",
            id_buf,
            (unsigned long)model->seen[0].count,
            (unsigned long)age_s);
        canvas_draw_str(canvas, 2, 20, buf);
        canvas_draw_str(canvas, 2, 30, data_buf);
        if(model->match >= 0) {
            char name[24];
            can_switch_display_name(
                &model->cfg.sw[model->match], model->match, name, sizeof(name));
            snprintf(buf, sizeof(buf), "Likely: %s", name);
        } else {
            snprintf(buf, sizeof(buf), "Unknown switch");
        }
        canvas_draw_str(canvas, 2, 40, buf);
        /* Two more recent frames. */
        for(uint8_t i = 1; i < model->seen_count && i < 3; i++) {
            can_fmt_id(id_buf, sizeof(id_buf), model->seen[i].id, model->seen[i].ext);
            uint8_t n = model->seen[i].dlc > 3 ? 3 : model->seen[i].dlc;
            can_fmt_data(data_buf, sizeof(data_buf), model->seen[i].data, n);
            snprintf(
                buf,
                sizeof(buf),
                "%s x%lu %s",
                id_buf,
                (unsigned long)model->seen[i].count,
                data_buf);
            canvas_draw_str(canvas, 2, 50 + (i - 1) * 10, buf);
        }
    }

    char target[24];
    /* The learn target label needs the app, not the model copy:
     * rebuild it from the model's config. */
    if(model->learn_target < CAN_SWITCH_COUNT) {
        can_switch_display_name(
            &model->cfg.sw[model->learn_target], model->learn_target, target, sizeof(target));
    } else {
        int w = (model->learn_target - CAN_SWITCH_COUNT) / 2;
        int d = (model->learn_target - CAN_SWITCH_COUNT) % 2;
        snprintf(
            target,
            sizeof(target),
            "%s %s",
            can_window_label((CanWindow)w),
            d == 0 ? "Up" : "Down");
    }
    snprintf(buf, sizeof(buf), "Learn -> %s  OK=learn", target);
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool can_listen_input(InputEvent* event, void* context) {
    CanSwitchesApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        int dir = (event->key == InputKeyUp) ? -1 : 1;
        app->learn_target += dir;
        if(app->learn_target < 0) app->learn_target = CAN_LEARN_COUNT - 1;
        if(app->learn_target >= CAN_LEARN_COUNT) app->learn_target = 0;
        can_push_listen_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        if(app->seen_count == 0) {
            snprintf(app->status, sizeof(app->status), "NO ID SEEN YET");
            can_push_listen_model(app);
            return true;
        }
        if(app->learn_target < CAN_SWITCH_COUNT) {
            /* Learn as a switch: ask for a name first. */
            CanConfig* cfg = can_active_cfg(app);
            app->name_for = 1;
            can_switch_display_name(
                &cfg->sw[app->learn_target],
                app->learn_target,
                app->name_buf,
                sizeof(app->name_buf));
            text_input_reset(app->text_input);
            text_input_set_header_text(app->text_input, "Name this switch");
            text_input_set_result_callback(
                app->text_input,
                can_name_entered,
                app,
                app->name_buf,
                sizeof(app->name_buf),
                false);
            view_dispatcher_switch_to_view(app->view_dispatcher, CanViewName);
        } else {
            /* Learn as a window frame: no name needed. */
            CanConfig* cfg = can_active_cfg(app);
            int w = (app->learn_target - CAN_SWITCH_COUNT) / 2;
            int d = (app->learn_target - CAN_SWITCH_COUNT) % 2;
            CanSwitchCfg* fr = (d == 0) ? &cfg->win_up[w] : &cfg->win_down[w];
            fr->id = app->seen[0].id;
            fr->ext = app->seen[0].ext;
            fr->dlc = app->seen[0].dlc;
            if(fr->dlc < 1) fr->dlc = 1;
            memcpy(fr->data, app->seen[0].data, fr->dlc);
            fr->configured = true;
            can_active_save(app);
            char id_buf[16];
            can_fmt_id(id_buf, sizeof(id_buf), fr->id, fr->ext);
            snprintf(app->status, sizeof(app->status), "LEARNED %s", id_buf);
            can_push_listen_model(app);
        }
        return true;
    }
    return false;
}

static void can_listen_enter(void* context) {
    CanSwitchesApp* app = context;
    app->seen_count = 0;
    app->listen_active = true;
    if(app->cfg.demo) {
        app->link = LinkMonitor;
    } else {
        /* Real link: init runs in the timer; once Ready the
         * timer sends ATMA (see can_timer_callback). */
        can_link_start(app);
    }
    furi_timer_start(app->timer, furi_ms_to_ticks(CAN_TIMER_MS));
}

static void can_listen_exit(void* context) {
    CanSwitchesApp* app = context;
    app->listen_active = false;
    furi_timer_stop(app->timer);
    if(!app->cfg.demo)
        can_link_stop(app);
    else
        app->link = LinkOff;
}

static uint32_t can_listen_previous(void* context) {
    (void)context;
    return CanViewMenu;
}

/* ------------------------------------------------------------------ */
/* Window Motor Test view                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    CanConfig cfg;
    int win_sel;
    int win_dir;
    int armed;
    bool waiting;
    bool resp_seen;
    char resp_id[16];
    char result[48];
    bool demo;
    LinkState link;
} CanWinTestModel;

static void can_push_wintest_model(CanSwitchesApp* app) {
    with_view_model(
        app->wintest_view,
        CanWinTestModel * model,
        {
            model->cfg = *can_active_cfg(app);
            model->win_sel = app->win_sel;
            model->win_dir = app->win_dir;
            model->armed = app->win_armed;
            model->waiting = app->win_waiting;
            model->resp_seen = app->win_resp_seen;
            snprintf(model->resp_id, sizeof(model->resp_id), "%s", app->win_resp_id);
            snprintf(model->result, sizeof(model->result), "%s", app->win_result);
            model->demo = app->cfg.demo;
            model->link = app->cfg.demo ? LinkReady : app->link;
        },
        true);
}

static void can_wintest_draw(Canvas* canvas, void* context) {
    CanWinTestModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    snprintf(
        buf, sizeof(buf), "WINDOW TEST %s", model->demo ? "DEMO" : can_link_label(model->link));
    canvas_draw_str(canvas, 2, 9, buf);
    for(int w = 0; w < CanWindowCount; w++) {
        int y = 19 + w * 9;
        const CanSwitchCfg* fr = (model->win_dir == 0) ? &model->cfg.win_up[w] :
                                                         &model->cfg.win_down[w];
        char id_buf[16];
        if(fr->configured) {
            can_fmt_id(id_buf, sizeof(id_buf), fr->id, fr->ext);
        } else {
            snprintf(id_buf, sizeof(id_buf), "NOT SET");
        }
        snprintf(
            buf,
            sizeof(buf),
            "%s %s %s",
            (w == model->win_sel) ? ">" : " ",
            can_window_label((CanWindow)w),
            id_buf);
        canvas_draw_str(canvas, 2, y, buf);
    }
    /* Result line (response replaces the plain result). */
    if(model->resp_seen) {
        snprintf(buf, sizeof(buf), "Response: %s", model->resp_id);
        canvas_draw_str(canvas, 2, 55, buf);
    } else if(model->result[0] != '\0') {
        canvas_draw_str(canvas, 2, 55, model->result);
    }
    snprintf(
        buf,
        sizeof(buf),
        "%s %s  OK %s",
        model->win_dir == 0 ? "Up" : "Down",
        model->armed >= 0 ? "ARMED" : "     ",
        model->armed >= 0 ? "send" : "arm");
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool can_wintest_input(InputEvent* event, void* context) {
    CanSwitchesApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        int dir = (event->key == InputKeyUp) ? -1 : 1;
        app->win_armed = -1;
        app->win_sel += dir;
        if(app->win_sel < 0) app->win_sel = CanWindowCount - 1;
        if(app->win_sel >= CanWindowCount) app->win_sel = 0;
        can_push_wintest_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        app->win_armed = -1;
        app->win_dir = 1 - app->win_dir;
        can_push_wintest_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        CanConfig* cfg = can_active_cfg(app);
        const CanSwitchCfg* fr = (app->win_dir == 0) ? &cfg->win_up[app->win_sel] :
                                                       &cfg->win_down[app->win_sel];
        char label[24];
        snprintf(
            label,
            sizeof(label),
            "%s %s",
            can_window_label((CanWindow)app->win_sel),
            app->win_dir == 0 ? "Up" : "Down");
        if(app->win_armed < 0) {
            /* First OK: arm, or explain why it cannot arm. */
            if(!fr->configured) {
                snprintf(
                    app->win_result, sizeof(app->win_result), "Not set - learn in Switch Test");
            } else if(app->cfg.demo) {
                app->win_armed = 1;
                snprintf(app->win_result, sizeof(app->win_result), "DEMO ARMED");
            } else {
                CanSendReason reason = CanSendOk;
                if(can_frame_send_allowed(cfg, fr, true, &reason)) {
                    app->win_armed = 1;
                    snprintf(app->win_result, sizeof(app->win_result), "ARMED - OK AGAIN");
                } else if(reason == CanSendNotArmed) {
                    app->win_armed = 1;
                    snprintf(app->win_result, sizeof(app->win_result), "ARMED - OK AGAIN");
                } else {
                    snprintf(
                        app->win_result,
                        sizeof(app->win_result),
                        "%s",
                        can_send_reason_label(reason));
                }
            }
            can_push_wintest_model(app);
            return true;
        }
        /* Second OK: send one frame, then listen 2 s. */
        app->win_armed = -1;
        if(app->cfg.demo) {
            can_start_send_frame(app, fr, label);
            app->win_waiting = true;
            app->win_wait_until = app->tick + 20;
            app->win_resp_seen = false;
            snprintf(app->win_result, sizeof(app->win_result), "SENT (DEMO) - listening...");
            can_push_wintest_model(app);
            return true;
        }
        CanSendReason reason = CanSendOk;
        if(!can_frame_send_allowed(cfg, fr, true, &reason)) {
            snprintf(
                app->win_result, sizeof(app->win_result), "%s", can_send_reason_label(reason));
            can_push_wintest_model(app);
            return true;
        }
        if(app->link != LinkReady) {
            snprintf(app->win_result, sizeof(app->win_result), "LINK NOT READY");
            can_push_wintest_model(app);
            return true;
        }
        if(can_start_send_frame(app, fr, label)) {
            app->win_waiting = true;
            app->win_seen_before = app->seen_count;
            app->win_wait_until = app->tick + 20;
            app->win_resp_seen = false;
            snprintf(app->win_result, sizeof(app->win_result), "SENT - listening 2s...");
        } else {
            snprintf(app->win_result, sizeof(app->win_result), "SEND FAILED");
        }
        can_push_wintest_model(app);
        return true;
    }
    return false;
}

static void can_wintest_enter(void* context) {
    CanSwitchesApp* app = context;
    app->win_armed = -1;
    app->win_waiting = false;
    app->win_resp_seen = false;
    snprintf(app->win_result, sizeof(app->win_result), "PARKED ONLY");
    if(app->cfg.demo) {
        app->link = LinkReady;
    } else {
        can_link_start(app);
    }
    furi_timer_start(app->timer, furi_ms_to_ticks(CAN_TIMER_MS));
    can_push_wintest_model(app);
}

static void can_wintest_exit(void* context) {
    CanSwitchesApp* app = context;
    furi_timer_stop(app->timer);
    app->win_waiting = false;
    app->win_armed = -1;
    if(!app->cfg.demo)
        can_link_stop(app);
    else
        app->link = LinkOff;
}

static uint32_t can_wintest_previous(void* context) {
    (void)context;
    return CanViewMenu;
}

/* ------------------------------------------------------------------ */
/* Configure view: list, then one-field-at-a-time edit                */
/* ------------------------------------------------------------------ */

static void can_push_config_model(CanSwitchesApp* app) {
    with_view_model(
        app->config_view,
        CanConfigModel * model,
        {
            model->cfg = *can_active_cfg(app);
            model->sel = app->cfg_sel;
            model->edit = app->cfg_edit;
            model->field = app->cfg_field;
            model->digit = app->cfg_digit;
            model->edit_copy = app->cfg_edit_copy;
            snprintf(model->error, sizeof(model->error), "%s", app->cfg_error);
            snprintf(model->saved, sizeof(model->saved), "%s", app->cfg_saved);
        },
        true);
}

static void can_config_draw(Canvas* canvas, void* context) {
    CanConfigModel* model = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    char buf[64];

    if(!model->edit) {
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 9, "CONFIGURE - OK to edit");
        int start = (model->sel < 5) ? 0 : model->sel - 4;
        for(int row = 0; row < 5; row++) {
            int idx = start + row;
            if(idx >= CAN_SWITCH_COUNT) break;
            int y = 20 + row * 10;
            const CanSwitchCfg* sw = &model->cfg.sw[idx];
            char id_buf[16];
            if(sw->configured) {
                can_fmt_id(id_buf, sizeof(id_buf), sw->id, sw->ext);
            } else {
                snprintf(id_buf, sizeof(id_buf), "NOT SET");
            }
            can_row_str(buf, sizeof(buf), (idx == model->sel) ? ">" : " ", sw, idx, id_buf);
            canvas_draw_str(canvas, 2, y, buf);
        }
        canvas_draw_str(canvas, 2, 64, "Up/Dn pick  OK edit");
        return;
    }

    /* Edit mode: one field at a time, big value. */
    const CanSwitchCfg* sw = &model->edit_copy;
    canvas_set_font(canvas, FontSecondary);
    char name[24];
    can_switch_display_name(sw, model->sel, name, sizeof(name));
    snprintf(buf, sizeof(buf), "%s - EDIT%s", name, model->cfg.demo ? " DEMO" : "");
    canvas_draw_str(canvas, 2, 9, buf);

    canvas_set_font(canvas, FontPrimary);
    switch(model->field) {
    case 0:
        canvas_draw_str(canvas, 2, 26, "NAME");
        canvas_draw_str(
            canvas, 2, 42, sw->name[0] != '\0' ? sw->name : can_switch_name(model->sel));
        break;
    case 1:
        canvas_draw_str(canvas, 2, 26, "FUNCTION");
        canvas_draw_str(canvas, 2, 42, can_function_label(sw->function));
        break;
    case 2: {
        char id_buf[16];
        if(sw->ext)
            snprintf(id_buf, sizeof(id_buf), "%08lX", (unsigned long)sw->id);
        else
            snprintf(id_buf, sizeof(id_buf), "%03lX", (unsigned long)sw->id);
        canvas_draw_str(canvas, 2, 26, "CAN ID");
        canvas_draw_str(canvas, 2, 42, id_buf);
        /* Caret under the edited nibble. */
        canvas_set_font(canvas, FontSecondary);
        uint16_t w = canvas_string_width(canvas, "0x");
        for(int i = 0; i < model->digit; i++) {
            char one[2] = {id_buf[i], '\0'};
            w += canvas_string_width(canvas, one);
        }
        canvas_draw_str(canvas, 2 + w, 52, "^");
        break;
    }
    case 3:
        canvas_draw_str(canvas, 2, 26, "ID SIZE");
        canvas_draw_str(canvas, 2, 42, sw->ext ? "29-bit" : "11-bit");
        break;
    case 4: {
        canvas_draw_str(canvas, 2, 26, "DATA LENGTH");
        snprintf(buf, sizeof(buf), "%d bytes", sw->dlc);
        canvas_draw_str(canvas, 2, 42, buf);
        break;
    }
    case 13:
        canvas_draw_str(canvas, 2, 26, "SAVE");
        canvas_draw_str(canvas, 2, 42, "OK to save");
        break;
    case 14:
        canvas_draw_str(canvas, 2, 26, "RESET");
        canvas_draw_str(canvas, 2, 42, "OK to reset");
        break;
    default: {
        int b = model->field - 5;
        snprintf(buf, sizeof(buf), "DATA BYTE %d", b);
        canvas_draw_str(canvas, 2, 26, buf);
        snprintf(buf, sizeof(buf), "0x%02X", sw->data[b]);
        canvas_draw_str(canvas, 2, 42, buf);
        break;
    }
    }
    canvas_set_font(canvas, FontSecondary);
    if(model->error[0] != '\0') {
        canvas_draw_str(canvas, 2, 55, model->error);
    } else if(model->saved[0] != '\0') {
        canvas_draw_str(canvas, 2, 55, model->saved);
    }
    canvas_draw_str(canvas, 2, 64, "OK next  Long OK save");
}

static void can_cfg_edit_change(CanSwitchesApp* app, int dir) {
    CanSwitchCfg* sw = &app->cfg_edit_copy;
    if(app->cfg_field == 1) {
        /* FUNCTION: cycle Lock/Unlock/Windows/Lights/Trunk/Horn/Custom. */
        int f = (int)sw->function + dir;
        if(f < 0) f = CanFuncCount - 1;
        if(f >= CanFuncCount) f = 0;
        sw->function = (CanFunction)f;
    } else if(app->cfg_field == 2) {
        /* Change one hex nibble of the ID. */
        int digits = sw->ext ? 8 : 3;
        int pos = app->cfg_digit;
        if(pos >= digits) pos = digits - 1;
        int shift = (digits - 1 - pos) * 4;
        int nib = (int)((sw->id >> shift) & 0xF);
        nib += dir;
        if(nib < 0) nib = 15;
        if(nib > 15) nib = 0;
        sw->id = (sw->id & ~(0xFu << shift)) | ((uint32_t)nib << shift);
        if(!sw->ext && sw->id > CAN_ID_11BIT_MAX) sw->id = CAN_ID_11BIT_MAX;
    } else if(app->cfg_field == 3) {
        sw->ext = !sw->ext;
        if(!sw->ext && sw->id > CAN_ID_11BIT_MAX) sw->id = CAN_ID_11BIT_MAX;
        app->cfg_digit = 0;
    } else if(app->cfg_field == 4) {
        int d = (int)sw->dlc + dir;
        if(d < 0) d = 0;
        if(d > (int)CAN_DATA_MAX) d = (int)CAN_DATA_MAX;
        sw->dlc = (uint8_t)d;
    } else if(app->cfg_field >= 5 && app->cfg_field <= 12) {
        int b = app->cfg_field - 5;
        int v = (int)sw->data[b] + dir;
        if(v < 0) v = 255;
        if(v > 255) v = 0;
        sw->data[b] = (uint8_t)v;
    }
    /* NAME (0), SAVE (13), RESET (14): no Up/Down change. */
}

/* Save the edit copy into the active config, after validation.
 * A bad value shows the error on screen and does NOT save. */
static void can_cfg_save(CanSwitchesApp* app) {
    CanConfig* cfg = can_active_cfg(app);
    CanSwitchCfg* sw = &app->cfg_edit_copy;
    sw->configured =
        (sw->dlc >= 1 && sw->dlc <= CAN_DATA_MAX && can_id_valid(sw->id, sw->ext) && sw->id != 0);
    CanConfig tmp = *cfg;
    tmp.sw[app->cfg_sel] = *sw;
    CanEditError err = can_edit_validate(&tmp, app->cfg_sel);
    if(err != CanEditOk) {
        snprintf(app->cfg_error, sizeof(app->cfg_error), "%s", can_edit_error_label(err));
        app->cfg_saved[0] = '\0';
        can_push_config_model(app);
        return;
    }
    cfg->sw[app->cfg_sel] = *sw;
    can_active_save(app);
    app->cfg_error[0] = '\0';
    snprintf(app->cfg_saved, sizeof(app->cfg_saved), "Saved%s", app->cfg.demo ? " (DEMO)" : "");
    app->cfg_edit = false;
    can_push_config_model(app);
}

/* TextInput result for a switch name (configure rename or learn).
 * Sanitized: spaces become '_', other odd characters dropped. */
static void can_name_entered(void* context) {
    CanSwitchesApp* app = context;
    char clean[16];
    size_t j = 0;
    for(size_t i = 0; app->name_buf[i] != '\0' && j + 1 < sizeof(clean); i++) {
        char c = app->name_buf[i];
        if(c == ' ') c = '_';
        if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-')
            clean[j++] = c;
    }
    clean[j] = '\0';
    if(app->name_for == 0) {
        /* Configure rename: into the edit copy (saved on Long OK). */
        snprintf(app->cfg_edit_copy.name, sizeof(app->cfg_edit_copy.name), "%s", clean);
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewConfig);
        can_push_config_model(app);
    } else {
        /* Learn: save the seen frame as the target switch. */
        CanConfig* cfg = can_active_cfg(app);
        CanSwitchCfg* sw = &cfg->sw[app->learn_target];
        sw->id = app->seen[0].id;
        sw->ext = app->seen[0].ext;
        sw->dlc = app->seen[0].dlc;
        if(sw->dlc < 1) sw->dlc = 1;
        memcpy(sw->data, app->seen[0].data, sw->dlc);
        sw->configured = true;
        snprintf(sw->name, sizeof(sw->name), "%s", clean);
        can_active_save(app);
        char id_buf[16];
        can_fmt_id(id_buf, sizeof(id_buf), sw->id, sw->ext);
        snprintf(app->status, sizeof(app->status), "LEARNED %s", id_buf);
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewListen);
        can_push_listen_model(app);
    }
}

static bool can_config_input(InputEvent* event, void* context) {
    CanSwitchesApp* app = context;

    if(!app->cfg_edit) {
        bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
        if(!press) return false;
        if(event->key == InputKeyUp || event->key == InputKeyDown) {
            int dir = (event->key == InputKeyUp) ? -1 : 1;
            app->cfg_sel += dir;
            if(app->cfg_sel < 0) app->cfg_sel = CAN_SWITCH_COUNT - 1;
            if(app->cfg_sel >= CAN_SWITCH_COUNT) app->cfg_sel = 0;
            can_push_config_model(app);
            return true;
        }
        if(event->key == InputKeyOk) {
            CanConfig* cfg = can_active_cfg(app);
            app->cfg_edit_copy = cfg->sw[app->cfg_sel];
            app->cfg_edit = true;
            app->cfg_field = 0;
            app->cfg_digit = 0;
            app->cfg_error[0] = '\0';
            app->cfg_saved[0] = '\0';
            can_push_config_model(app);
            return true;
        }
        return false;
    }

    /* Edit mode. */
    if(event->type == InputTypeLong && event->key == InputKeyOk) {
        can_cfg_save(app);
        return true;
    }
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp || event->key == InputKeyDown) {
        can_cfg_edit_change(app, (event->key == InputKeyUp) ? 1 : -1);
        can_push_config_model(app);
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        if(app->cfg_field == 2) {
            /* Move the edited nibble. */
            int digits = app->cfg_edit_copy.ext ? 8 : 3;
            app->cfg_digit += (event->key == InputKeyRight) ? 1 : -1;
            if(app->cfg_digit < 0) app->cfg_digit = digits - 1;
            if(app->cfg_digit >= digits) app->cfg_digit = 0;
        }
        can_push_config_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        if(app->cfg_field == 0) {
            /* NAME: open the on-screen keyboard. */
            app->name_for = 0;
            snprintf(app->name_buf, sizeof(app->name_buf), "%s", app->cfg_edit_copy.name);
            text_input_reset(app->text_input);
            text_input_set_header_text(app->text_input, "Switch name");
            text_input_set_result_callback(
                app->text_input,
                can_name_entered,
                app,
                app->name_buf,
                sizeof(app->name_buf),
                false);
            view_dispatcher_switch_to_view(app->view_dispatcher, CanViewName);
            return true;
        }
        if(app->cfg_field == 13) {
            /* SAVE field. */
            can_cfg_save(app);
            return true;
        }
        if(app->cfg_field == 14) {
            /* RESET: restore this switch to default, save, exit edit. */
            CanConfig* cfg = can_active_cfg(app);
            can_switch_reset(cfg, app->cfg_sel);
            can_active_save(app);
            app->cfg_error[0] = '\0';
            snprintf(
                app->cfg_saved, sizeof(app->cfg_saved), "Reset%s", app->cfg.demo ? " (DEMO)" : "");
            app->cfg_edit = false;
            can_push_config_model(app);
            return true;
        }
        /* Next field (NAME -> FUNC -> ID -> EXT -> DLC -> D0..D7 -> SAVE -> RESET). */
        app->cfg_field++;
        if(app->cfg_field > 14) app->cfg_field = 0;
        app->cfg_digit = 0;
        can_push_config_model(app);
        return true;
    }
    return false;
}

static void can_config_enter(void* context) {
    CanSwitchesApp* app = context;
    if(app->cfg_edit_request >= 0 && app->cfg_edit_request < CAN_SWITCH_COUNT) {
        /* Long OK on the switch list: open straight into edit. */
        CanConfig* cfg = can_active_cfg(app);
        app->cfg_sel = app->cfg_edit_request;
        app->cfg_edit_copy = cfg->sw[app->cfg_sel];
        app->cfg_edit = true;
        app->cfg_field = 0;
        app->cfg_digit = 0;
        app->cfg_error[0] = '\0';
        app->cfg_saved[0] = '\0';
        app->cfg_edit_request = -1;
    } else {
        app->cfg_edit = false;
    }
    can_push_config_model(app);
}

static uint32_t can_config_previous(void* context) {
    CanSwitchesApp* app = context;
    if(app->cfg_edit) {
        /* Back in edit mode cancels the edit, stays on the list. */
        app->cfg_edit = false;
        can_push_config_model(app);
        return CanViewConfig;
    }
    return CanViewMenu;
}

/* Back from the name editor: return to the screen that asked
 * for the name (Configure, or Switch Test / Learn). */
static uint32_t can_name_previous(void* context) {
    CanSwitchesApp* app = context;
    return (app->name_for == 0) ? CanViewConfig : CanViewListen;
}

/* ------------------------------------------------------------------ */
/* Warning view (shown when enabling Allow Send)                       */
/* ------------------------------------------------------------------ */

static void can_warn_draw(Canvas* canvas, void* context) {
    (void)context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 14, "ENABLE SEND?");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 26, "This sends REAL CAN");
    canvas_draw_str(canvas, 2, 36, "frames to the vehicle.");
    canvas_draw_str(canvas, 2, 46, "PARKED ONLY. Never");
    canvas_draw_str(canvas, 2, 56, "send while driving.");
    canvas_draw_str(canvas, 2, 64, "OK enable  Back cancel");
}

static bool can_warn_input(InputEvent* event, void* context) {
    CanSwitchesApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        app->cfg.tx_enabled = true;
        can_save_config(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewMenu);
        return true;
    }
    return false;
}

static uint32_t can_warn_previous(void* context) {
    (void)context;
    return CanViewMenu;
}

/* ------------------------------------------------------------------ */
/* About + menu                                                        */
/* ------------------------------------------------------------------ */

static const char* can_about_text = "CAN Switches v1.0\n"
                                    "Made by UR2EZ\n"
                                    "\n"
                                    "Comfort switches ONLY:\n"
                                    "lock, unlock, windows,\n"
                                    "lights, trunk, horn.\n"
                                    "NO brakes, steering,\n"
                                    "throttle, airbags or\n"
                                    "transmission — those\n"
                                    "switches do not exist.\n"
                                    "\n"
                                    "SAFETY\n"
                                    "Default is LISTEN-ONLY.\n"
                                    "TX needs Allow Send +\n"
                                    "two OK presses per send.\n"
                                    "One frame per press.\n"
                                    "PARKED ONLY — never\n"
                                    "send while driving.\n"
                                    "Every send is logged\n"
                                    "to SD: sent.log.\n"
                                    "\n"
                                    "EDIT BUTTONS LIVE\n"
                                    "Switches view: Long OK\n"
                                    "on a switch opens its\n"
                                    "edit screen. Or menu >\n"
                                    "Configure Switches.\n"
                                    "Edit: NAME (keyboard),\n"
                                    "FUNCTION (Lock/Unlock/\n"
                                    "Windows/Lights/Trunk/\n"
                                    "Horn/Custom), CAN ID\n"
                                    "(hex, 11/29-bit), data\n"
                                    "bytes, SAVE, RESET.\n"
                                    "Long OK saves (checks:\n"
                                    "bad ID, bad DLC, dup\n"
                                    "name — bad values are\n"
                                    "rejected on screen, not\n"
                                    "saved). Back cancels.\n"
                                    "Saves to SD immediately\n"
                                    "and takes effect at\n"
                                    "once, no rebuild.\n"
                                    "Slot 8 is a free Custom\n"
                                    "switch. Editing never\n"
                                    "enables sending: TX stays\n"
                                    "OFF, double-confirm\n"
                                    "still required.\n"
                                    "Demo edits touch the\n"
                                    "demo config only.\n"
                                    "\n"
                                    "WINDOW MOTOR TEST\n"
                                    "Menu > Window Test.\n"
                                    "Pick a window (Driver /\n"
                                    "Passenger / Rear L / R),\n"
                                    "L/R picks Up/Down, OK\n"
                                    "arms, OK again sends one\n"
                                    "frame (same safety gates).\n"
                                    "Listens 2 s after: a\n"
                                    "window-state frame means\n"
                                    "\"Response seen\" — no\n"
                                    "response means check the\n"
                                    "ID / wiring / support.\n"
                                    "Never claims the motor\n"
                                    "moved without a response.\n"
                                    "Frames are learned in\n"
                                    "Switch Test Mode.\n"
                                    "\n"
                                    "SWITCH TEST MODE\n"
                                    "Menu > Switch Test.\n"
                                    "Listen-only, nothing sent.\n"
                                    "Press a physical switch\n"
                                    "in the car: the app shows\n"
                                    "the CAN ID + data live,\n"
                                    "which switch it most\n"
                                    "likely is (or \"Unknown\n"
                                    "switch\"), timestamp and\n"
                                    "hit count. OK learns the\n"
                                    "seen frame: pick a switch\n"
                                    "slot (type a name) or a\n"
                                    "window frame (Driver Up,\n"
                                    "etc.).\n"
                                    "\n"
                                    "TRANSPORT\n"
                                    "Flipper USART (GPIO 13\n"
                                    "TX / 14 RX, 3.3V TTL)\n"
                                    "at 38400 baud to an\n"
                                    "ELM327/STN UART adapter.\n"
                                    "ATSPn protocol, ATSH\n"
                                    "header, data = 1 frame.\n"
                                    "ATMA = listen mode.\n"
                                    "CAN Commander is NOT\n"
                                    "used: no documented\n"
                                    "send protocol for a\n"
                                    "third-party app exists.\n"
                                    "ELM327 max 500 kbit/s.\n"
                                    "1M is refused.\n"
                                    "\n"
                                    "VEHICLES\n"
                                    "CAN vehicles only\n"
                                    "(2006+). A 2003 Dodge\n"
                                    "Ram 1500 has NO CAN on\n"
                                    "OBD2 (Chrysler PCI /\n"
                                    "J1850 VPW) — this app\n"
                                    "shows NO DATA on it.\n"
                                    "\n"
                                    "CONFIG\n"
                                    "Saved to SD:\n"
                                    "apps_data/can_switches\n"
                                    "/config.txt — you can\n"
                                    "edit it on a computer.\n"
                                    "A NOT SET switch does\n"
                                    "nothing.\n"
                                    "\n"
                                    "DEMO MODE\n"
                                    "Simulated bus, screen\n"
                                    "always says DEMO,\n"
                                    "nothing is ever sent.\n"
                                    "Demo edits stay in the\n"
                                    "demo config and are\n"
                                    "never written to SD.\n";

static void can_show_about(CanSwitchesApp* app) {
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, can_about_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, CanViewInfo);
}

static uint32_t can_info_previous(void* context) {
    (void)context;
    return CanViewMenu;
}

static void can_update_menu_labels(CanSwitchesApp* app) {
    char buf[48];
    snprintf(buf, sizeof(buf), "Allow Send: %s", app->cfg.tx_enabled ? "ON" : "OFF");
    submenu_change_item_label(app->submenu, CAN_MENU_TX, buf);
    snprintf(buf, sizeof(buf), "Bitrate: %dk", app->cfg.bitrate_kbps);
    submenu_change_item_label(app->submenu, CAN_MENU_BITRATE, buf);
    snprintf(buf, sizeof(buf), "Sound: %s", app->cfg.sound ? "ON" : "OFF");
    submenu_change_item_label(app->submenu, CAN_MENU_SOUND, buf);
    snprintf(buf, sizeof(buf), "Demo Mode: %s", app->cfg.demo ? "ON" : "OFF");
    submenu_change_item_label(app->submenu, CAN_MENU_DEMO, buf);
}

static void can_menu_callback(void* context, uint32_t index) {
    CanSwitchesApp* app = context;
    switch(index) {
    case CAN_MENU_SWITCHES:
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewSwitches);
        break;
    case CAN_MENU_LISTEN:
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewListen);
        break;
    case CAN_MENU_WINTEST:
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewWinTest);
        break;
    case CAN_MENU_CONFIG:
        view_dispatcher_switch_to_view(app->view_dispatcher, CanViewConfig);
        break;
    case CAN_MENU_TX:
        if(app->cfg.tx_enabled) {
            app->cfg.tx_enabled = false;
            can_save_config(app);
            can_update_menu_labels(app);
        } else {
            /* Enabling goes through the warning screen. */
            view_dispatcher_switch_to_view(app->view_dispatcher, CanViewWarn);
        }
        break;
    case CAN_MENU_BITRATE: {
        /* 125 -> 250 -> 500 -> 1000 -> 125. */
        int rates[4] = {125, 250, 500, 1000};
        int cur = 2;
        for(int i = 0; i < 4; i++) {
            if(rates[i] == app->cfg.bitrate_kbps) cur = i;
        }
        app->cfg.bitrate_kbps = rates[(cur + 1) % 4];
        can_save_config(app);
        can_update_menu_labels(app);
        break;
    }
    case CAN_MENU_SOUND:
        app->cfg.sound = !app->cfg.sound;
        can_save_config(app);
        can_update_menu_labels(app);
        break;
    case CAN_MENU_DEMO:
        app->cfg.demo = !app->cfg.demo;
        if(app->cfg.demo) app->cfg.tx_enabled = false; /* demo never sends */
        can_demo_sync(app);
        can_save_config(app);
        can_update_menu_labels(app);
        break;
    case CAN_MENU_ABOUT:
        can_show_about(app);
        break;
    case CAN_MENU_EXIT:
        view_dispatcher_stop(app->view_dispatcher);
        break;
    default:
        break;
    }
}

static bool can_nav_callback(void* context) {
    CanSwitchesApp* app = context;
    /* Back from the menu exits the app; from anywhere else the
     * view's own previous callback returns to the menu. The
     * dispatcher stops only when this returns false — check the
     * current view via the submenu: if we are on the menu view,
     * exit. ViewDispatcher has no getter, so track it: the menu
     * is the view shown after every previous callback, and the
     * only view without a previous callback is the menu itself.
     * Returning false here is only reached from the menu. */
    (void)app;
    return false;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / main                                                 */
/* ------------------------------------------------------------------ */

static CanSwitchesApp* can_app_alloc(HubState* hub) {
    CanSwitchesApp* app = malloc(sizeof(CanSwitchesApp));
    memset(app, 0, sizeof(CanSwitchesApp));
    app->hub = hub;
    app->selected = 0;
    app->scroll = 0;
    app->armed = -1;
    app->learn_target = 0;
    app->cfg_sel = 0;
    app->cfg_edit_request = -1;
    app->win_sel = 0;
    app->win_dir = 0;
    app->win_armed = -1;
    app->link = LinkOff;
    snprintf(app->status, sizeof(app->status), "PARKED ONLY");

    app->gui = furi_record_open(RECORD_GUI);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->storage = furi_record_open(RECORD_STORAGE);
    can_load_config(app);
    /* Hub beep setting is the single source of truth: it
     * overrides the saved Sound flag on entry. */
    app->cfg.sound = (hub == NULL) || !hub->beep_muted;
    can_demo_sync(app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_enable_queue(app->view_dispatcher);
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, can_nav_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    submenu_add_item(app->submenu, "Switches", CAN_MENU_SWITCHES, can_menu_callback, app);
    submenu_add_item(app->submenu, "Switch Test", CAN_MENU_LISTEN, can_menu_callback, app);
    submenu_add_item(app->submenu, "Window Test", CAN_MENU_WINTEST, can_menu_callback, app);
    submenu_add_item(app->submenu, "Configure Switches", CAN_MENU_CONFIG, can_menu_callback, app);
    submenu_add_item(app->submenu, "Allow Send: OFF", CAN_MENU_TX, can_menu_callback, app);
    submenu_add_item(app->submenu, "Bitrate: 500k", CAN_MENU_BITRATE, can_menu_callback, app);
    submenu_add_item(app->submenu, "Sound: ON", CAN_MENU_SOUND, can_menu_callback, app);
    submenu_add_item(app->submenu, "Demo Mode: OFF", CAN_MENU_DEMO, can_menu_callback, app);
    submenu_add_item(app->submenu, "About & Limits", CAN_MENU_ABOUT, can_menu_callback, app);
    submenu_add_item(app->submenu, "Back to Hub", CAN_MENU_EXIT, can_menu_callback, app);
    view_dispatcher_add_view(app->view_dispatcher, CanViewMenu, submenu_get_view(app->submenu));

    app->text_box = text_box_alloc();
    view_set_previous_callback(text_box_get_view(app->text_box), can_info_previous);
    view_dispatcher_add_view(app->view_dispatcher, CanViewInfo, text_box_get_view(app->text_box));

    app->switches_view = view_alloc();
    view_allocate_model(app->switches_view, ViewModelTypeLocking, sizeof(CanSwitchesModel));
    view_set_context(app->switches_view, app);
    view_set_draw_callback(app->switches_view, can_switches_draw);
    view_set_input_callback(app->switches_view, can_switches_input);
    view_set_enter_callback(app->switches_view, can_switches_enter);
    view_set_exit_callback(app->switches_view, can_switches_exit);
    view_set_previous_callback(app->switches_view, can_switches_previous);
    view_dispatcher_add_view(app->view_dispatcher, CanViewSwitches, app->switches_view);

    app->listen_view = view_alloc();
    view_allocate_model(app->listen_view, ViewModelTypeLocking, sizeof(CanListenModel));
    view_set_context(app->listen_view, app);
    view_set_draw_callback(app->listen_view, can_listen_draw);
    view_set_input_callback(app->listen_view, can_listen_input);
    view_set_enter_callback(app->listen_view, can_listen_enter);
    view_set_exit_callback(app->listen_view, can_listen_exit);
    view_set_previous_callback(app->listen_view, can_listen_previous);
    view_dispatcher_add_view(app->view_dispatcher, CanViewListen, app->listen_view);

    app->config_view = view_alloc();
    view_allocate_model(app->config_view, ViewModelTypeLocking, sizeof(CanConfigModel));
    view_set_context(app->config_view, app);
    view_set_draw_callback(app->config_view, can_config_draw);
    view_set_input_callback(app->config_view, can_config_input);
    view_set_enter_callback(app->config_view, can_config_enter);
    view_set_previous_callback(app->config_view, can_config_previous);
    view_dispatcher_add_view(app->view_dispatcher, CanViewConfig, app->config_view);

    app->wintest_view = view_alloc();
    view_allocate_model(app->wintest_view, ViewModelTypeLocking, sizeof(CanWinTestModel));
    view_set_context(app->wintest_view, app);
    view_set_draw_callback(app->wintest_view, can_wintest_draw);
    view_set_input_callback(app->wintest_view, can_wintest_input);
    view_set_enter_callback(app->wintest_view, can_wintest_enter);
    view_set_exit_callback(app->wintest_view, can_wintest_exit);
    view_set_previous_callback(app->wintest_view, can_wintest_previous);
    view_dispatcher_add_view(app->view_dispatcher, CanViewWinTest, app->wintest_view);

    app->text_input = text_input_alloc();
    view_set_previous_callback(text_input_get_view(app->text_input), can_name_previous);
    view_dispatcher_add_view(
        app->view_dispatcher, CanViewName, text_input_get_view(app->text_input));

    app->warn_view = view_alloc();
    view_set_context(app->warn_view, app);
    view_set_draw_callback(app->warn_view, can_warn_draw);
    view_set_input_callback(app->warn_view, can_warn_input);
    view_set_previous_callback(app->warn_view, can_warn_previous);
    view_dispatcher_add_view(app->view_dispatcher, CanViewWarn, app->warn_view);

    can_update_menu_labels(app);
    app->timer = furi_timer_alloc(can_timer_callback, FuriTimerTypePeriodic, app);
    return app;
}

static void can_app_free(CanSwitchesApp* app) {
    /* Sync the global hub beep setting back before freeing. */
    if(app->hub != NULL) app->hub->beep_muted = !app->cfg.sound;
    furi_timer_free(app->timer);
    if(app->uart != NULL) can_link_stop(app);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewInfo);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewSwitches);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewListen);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewWinTest);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewConfig);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewName);
    view_dispatcher_remove_view(app->view_dispatcher, CanViewWarn);
    submenu_free(app->submenu);
    text_box_free(app->text_box);
    view_free(app->switches_view);
    view_free(app->listen_view);
    view_free(app->wintest_view);
    view_free(app->config_view);
    text_input_free(app->text_input);
    view_free(app->warn_view);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_STORAGE);
    free(app);
}

int32_t can_switches_run(HubState* hub) {
    CanSwitchesApp* app = can_app_alloc(hub);
    view_dispatcher_switch_to_view(app->view_dispatcher, CanViewMenu);
    view_dispatcher_run(app->view_dispatcher);
    can_app_free(app);
    return 0;
}
