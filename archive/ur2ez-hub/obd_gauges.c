/*
 * obd_gauges.c — "OBD Gauges" Flipper Zero app (.fap, uFBT).
 *
 * Live OBD-II gauges on the Flipper screen, read-only, over the
 * Flipper UART (GPIO) to an ELM327-compatible adapter.
 *
 * TRANSPORT (verified in the SDK, not guessed):
 *  - furi_hal_serial_control_acquire(FuriHalSerialIdUsart) gives
 *    the USART handle; furi_hal_serial_init(handle, baud) sets
 *    8N1 framing by default; async RX callback feeds a ring
 *    buffer drained by the 50 ms timer. See furi_hal_serial.h /
 *    furi_hal_serial_control.h in SDK 1.5.1.
 *  - Wiring (Flipper GPIO header): pin 13 = USART TX, pin 14 =
 *    USART RX, pin 18 = GND. Flipper UART is 3.3 V logic — use a
 *    3.3 V TTL ELM327 UART module; do NOT feed 5 V / 12 V into
 *    the GPIO pins, level-shift a 5 V adapter first.
 *  - ELM327 init: ATZ, ATE0, ATL0, ATS0, ATH0, ATSP0, then 0100
 *    to prove a car answers. One Mode 01 PID per round-robin
 *    step (~2 s per gauge refresh). ATRV for battery voltage.
 *
 * READ-ONLY: Mode 01 live PIDs + Mode 03 DTC read only. No
 * clearing codes, no Mode 08/09 writes, no bus injection.
 *
 * HONEST LIMITS (also in README and About):
 *  - Live gauges need CAN on the OBD2 port (US 2006+). Anthony's
 *    2003 Dodge Ram 1500 is Chrysler PCI / J1850 VPW on pin 2 —
 *    NO CAN — so this app shows NO DATA on that truck. That is
 *    the truck, not a bug.
 *  - The Rabbit-Labs CAN Commander is a separate board with its
 *    own app/firmware; no documented UART ELM327 protocol for it
 *    was found in the workspace, so this app does NOT claim CAN
 *    Commander integration. If the Commander is in hand later,
 *    its protocol gets verified first, then a transport is added.
 *  - DTC meanings come from a 120-code embedded subset of the
 *    4,452-code database (obd_dtc.h) — the full 839 KB JSON does
 *    not fit a .fap. Codes outside the table still show the code.
 *  - No live-car test yet: Demo Mode is the on-Flipper test.
 *    The ELM327 path is untested on real hardware.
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

#include "obd_logic.h"
#include "hub_logic.h"

#define TAG                    "ObdGauges"
#define OBD_TIMER_MS           50
#define OBD_LOG_DIR            "/ext/apps_data/obd_gauges"
#define OBD_LOG_PATH           "/ext/apps_data/obd_gauges/log.csv"
#define OBD_DIAG_PATH          "/ext/apps_data/obd_gauges/diag.txt"
#define OBD_SWAP_PATH          "/ext/apps_data/obd_gauges/swap.txt"
#define OBD_CLEAR_LOG_PATH     "/ext/apps_data/obd_gauges/clear.log"
#define OBD_SALE_PATH          "/ext/apps_data/obd_gauges/sale_sheet.txt"
#define OBD_CLUSTER_LOG_PATH   "/ext/apps_data/obd_gauges/cluster.log"
#define OBD_LOG_TICKS          (5 * 1000 / OBD_TIMER_MS) /* every 5 s */
#define OBD_RESP_TIMEOUT_TICKS (2000 / OBD_TIMER_MS) /* 2 s per command */
#define OBD_MAX_DTCS           8
#define OBD_RX_RING_SIZE       1024
#define OBD_RESP_SIZE          256
#define OBD_JOB_MAX            16
#define OBD_HIST_LEN           32

typedef enum {
    ObdViewMenu,
    ObdViewGauges,
    ObdViewDtcList,
    ObdViewDtcMenu,
    ObdViewDiagList,
    ObdViewDiagSettings,
    ObdViewHealth,
    ObdViewMisfire,
    ObdViewMode06,
    ObdViewReadiness,
    ObdViewVehicle,
    ObdViewOdo,
    ObdViewOdoEdit,
    ObdViewClear,
    ObdViewCustom,
    ObdViewSettings,
    ObdViewInfo,
} ObdView;

typedef enum {
    ObdLinkOff,
    ObdLinkInit, /* AT init sequence running */
    ObdLinkLive, /* polling PIDs */
    ObdLinkNoAdapter, /* USART busy / nothing answered ATZ */
    ObdLinkNoData, /* adapter answered, car did not (0100 NO DATA) */
    ObdLinkDemo,
} ObdLink;

typedef enum {
    ObdMenuLive = 0,
    ObdMenuDiag,
    ObdMenuHealth,
    ObdMenuMisfire,
    ObdMenuDtc,
    ObdMenuReadiness,
    ObdMenuVehicle,
    ObdMenuMode06,
    ObdMenuOdo,
    ObdMenuDiagSettings,
    ObdMenuCustom,
    ObdMenuDemo,
    ObdMenuSettings,
    ObdMenuAbout,
    ObdMenuExit,
} ObdMenuItem;

/* DTC menu items (the DTC submenu). */
typedef enum {
    ObdDtcMenuConf = 0,
    ObdDtcMenuPend,
    ObdDtcMenuPerm,
    ObdDtcMenuReadAll,
    ObdDtcMenuClear,
    ObdDtcMenuBack,
} ObdDtcMenuItem;

/* On-demand job queue (Mode 03/07/0A, Mode 06, Mode 09, support
 * scans, odometer, clear). One job per poll tick. */
typedef enum {
    ObdJobNone = 0,
    ObdJobSup, /* arg = base pid 0x00/0x20/0x40/0x60/0xA0 */
    ObdJobMsup, /* arg = base mid 0x00/0x20/0x40/0x60/0x80/0xA0 */
    ObdJobInfoSup,
    ObdJobDtc03,
    ObdJobDtc07,
    ObdJobDtc0A,
    ObdJobM06, /* arg = MID */
    ObdJobM09, /* arg = info type 0x02/0x04/0x06/0x0A */
    ObdJobOdo, /* 01 A6 */
    ObdJobClear, /* 04 */
} ObdJobKind;

typedef struct {
    ObdJobKind kind;
    uint8_t arg;
} ObdJob;

typedef enum {
    ObdSetUnits = 0,
    ObdSetTemp,
    ObdSetRedline,
    ObdSetBeep,
    ObdSetBaud,
    ObdSetBack,
} ObdSetItem;

/* Baud options, cycled in Settings. 38400 is the common ELM327
 * UART default; 9600 and 115200 cover the other common modules. */
static const uint32_t obd_bauds[3] = {38400, 9600, 115200};
static const int obd_redlines[4] = {4000, 5000, 6000, 7000};

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    Submenu* settings_submenu;
    Submenu* dtc_submenu;
    TextBox* text_box;
    View* gauges_view;
    Submenu* dtc_menu_submenu;
    View* diag_view;
    View* diagset_view;
    View* health_view;
    View* misfire_view;
    View* m06_view;
    View* readiness_view;
    View* odo_view;
    View* odo_edit_view;
    View* clear_view;
    View* custom_view;
    TextInput* text_input;
    FuriTimer* timer;
    NotificationApp* notification;
    Storage* storage;
    HubState* hub; /* shared hub state: global beep setting */

    /* Settings (defaults: US units). */
    bool units_mph;
    bool temp_f;
    int redline;
    bool muted;
    size_t baud_idx;

    /* Link / UART. */
    ObdLink link;
    FuriHalSerialHandle* uart;
    uint8_t rx_ring[OBD_RX_RING_SIZE];
    volatile size_t rx_head;
    volatile size_t rx_tail;
    char resp_buf[OBD_RESP_SIZE];
    size_t resp_len;
    bool resp_ready;
    uint32_t wait_ticks;
    int init_step;
    int init_retries;
    uint8_t poll_idx;
    uint8_t poll_since_volt;
    bool busy; /* a command is outstanding */
    char pending_cmd[16];
    int no_data_streak;

    /* Live values + freshness (ticks since last good sample). */
    int rpm, speed_kmh, coolant_c, throttle, load, iat_c, fuel;
    int volts_x10;
    bool has_rpm, has_speed, has_coolant, has_throttle, has_load, has_iat, has_fuel, has_volts;
    uint32_t last_update_tick;
    bool frozen;

    /* Min / max / peak hold. */
    int min_rpm, max_rpm, min_coolant_c, max_coolant_c, max_speed_kmh;
    bool warned; /* warning state, for edge-triggered vibrate */
    uint32_t last_warn_beep_tick;

    uint8_t gauge_page; /* 0 = RPM/speed/coolant, 1 = rest */
    bool demo;
    uint32_t tick;
    uint32_t demo_tick;
    uint32_t last_log_tick;
    bool log_header_done;

    char dtc_codes[OBD_MAX_DTCS][6];
    int dtc_count;
    bool dtc_read_done;
    char dtc_detail[1200];
    char info_text[3600];

    /* Diagnostics (item table in obd_logic.h). */
    uint8_t diag_mask[OBD_DIAG_MASK_BYTES];
    ObdCustomPid custom;
    int32_t diag_val[OBD_DIAG_COUNT];
    bool diag_has[OBD_DIAG_COUNT];
    bool diag_sup[OBD_DIAG_COUNT];
    int32_t diag_min[OBD_DIAG_COUNT];
    int32_t diag_max[OBD_DIAG_COUNT];
    uint32_t diag_samples[OBD_DIAG_COUNT];
    uint8_t sup[16];
    uint8_t sup_hi[4]; /* PIDs A1-C0 support (from 01A0) */
    uint8_t msup[24];
    uint8_t info_sup[4];
    bool sup_scanned;
    ObdMonitor monitors[OBD_MONITOR_COUNT];
    bool has_monitors;
    bool mil_on;
    int mil_dtcs;
    bool is_ci;
    char dtc_pend[OBD_MAX_DTCS][6];
    int dtc_pend_count;
    char dtc_perm[OBD_MAX_DTCS][6];
    int dtc_perm_count;
    int dtc_view_kind; /* 0 conf, 1 pend, 2 perm */
    uint16_t misfire[OBD_MISFIRE_MAX_CYL];
    bool has_misfire;
    ObdMode06Rec m06_recs[24];
    int m06_count;
    bool has_m06;
    char vin[18], calid[17], cvn[9], ecu_name[21];
    bool has_vin, has_calid, has_cvn, has_ecu;
    ObdClearState clear_state;
    bool clear_await_verify; /* re-read in flight after Mode 04 */
    char clear_before[160];
    char clear_result[64];
    ObdJob jobs[OBD_JOB_MAX];
    uint8_t job_head, job_tail;
    ObdJobKind pending_job;
    uint8_t pending_job_arg;
    uint8_t poll_fast_idx;
    int poll_slow_idx;
    /* Odometer + swap tracker. */
    uint32_t odo_tenths_km;
    bool has_odo;
    bool odo_supported; /* false after 01 A6 NO DATA / 01A0 says no */
    ObdSwap swap;
    /* View state. */
    int diag_scroll;
    int diagset_scroll;
    int health_scroll;
    int m06_scroll;
    int readiness_scroll;
    int diag_detail_id;
    int odo_sel; /* odometer view: 0 edit, 1 sale sheet, 2 cluster */
    int odo_edit_field; /* 0 date, 1 chassis, 2 engine, 3 cluster, 4 save */
    int odo_edit_digit; /* digit position in the editor */
    int32_t odo_edit_chassis;
    int32_t odo_edit_engine;
    int32_t odo_edit_cluster;
    char odo_edit_date[12];
    bool odo_editing;
    bool odo_edit_saved;
    int custom_field; /* custom PID: 0 mode, 1 pid, 2 formula, 3 save, 4 clear */
    int custom_digit;
    bool custom_editing;
    bool custom_saved;
    /* Sparklines (last 32 samples). */
    int16_t hist_rpm[OBD_HIST_LEN];
    int16_t hist_clt[OBD_HIST_LEN];
    int16_t hist_spd[OBD_HIST_LEN];
    int16_t hist_map[OBD_HIST_LEN];
    int16_t hist_maf[OBD_HIST_LEN];
    uint8_t hist_idx;
    bool hist_full;
} ObdApp;

typedef struct {
    ObdApp* app;
    int rpm, speed_kmh, coolant_c, throttle, load, iat_c, fuel, volts_x10;
    int map_kpa, maf_x10;
    bool has_data, has_map, has_maf;
    ObdLink link;
    uint8_t page;
    bool frozen, demo, units_mph, temp_f;
    int redline, min_rpm, max_rpm, min_coolant_c, max_coolant_c, max_speed_kmh;
    bool warning;
    uint32_t tick;
    int16_t hist_rpm[OBD_HIST_LEN];
    int16_t hist_clt[OBD_HIST_LEN];
    int16_t hist_spd[OBD_HIST_LEN];
    int16_t hist_map[OBD_HIST_LEN];
    int16_t hist_maf[OBD_HIST_LEN];
    uint8_t hist_n;
    bool hist_full;
    uint8_t hist_start; /* index of the oldest sample when full */
} ObdGaugeModel;

static const NotificationSequence obd_seq_beep = {
    &message_note_c6,
    &message_delay_50,
    &message_sound_off,
    NULL,
};

/* Forward: used in obd_handle_response, defined in the DTC section. */
static void obd_dtc_list_callback(void* context, uint32_t index);
static void obd_diag_save(ObdApp* app);
static void obd_push_diag_models(ObdApp* app);
static void obd_push_clear_model(ObdApp* app);

/* ------------------------------------------------------------------ */
/* UART: async RX into a lock-free ring (ISR producer, timer consumer) */
/* ------------------------------------------------------------------ */

static void
    obd_rx_callback(FuriHalSerialHandle* handle, FuriHalSerialRxEvent event, void* context) {
    ObdApp* app = context;
    (void)handle;
    if(!(event & FuriHalSerialRxEventData)) return;
    while(furi_hal_serial_async_rx_available(handle)) {
        uint8_t b = furi_hal_serial_async_rx(handle);
        size_t next = (app->rx_head + 1) % OBD_RX_RING_SIZE;
        if(next == app->rx_tail) break; /* ring full: drop, never block ISR */
        app->rx_ring[app->rx_head] = b;
        app->rx_head = next;
    }
}

/* Drain the ring into resp_buf. The ELM327 prompt '>' ends a
 * response; that sets resp_ready. Returns true when a response
 * completed on this drain. */
static bool obd_drain_rx(ObdApp* app) {
    bool done = false;
    while(app->rx_tail != app->rx_head) {
        uint8_t b = app->rx_ring[app->rx_tail];
        app->rx_tail = (app->rx_tail + 1) % OBD_RX_RING_SIZE;
        if(b == '>') {
            app->resp_buf[app->resp_len] = '\0';
            app->resp_ready = true;
            done = true;
            break;
        }
        if(b == '\r' || b == '\n') {
            /* Keep lines separated by a space for the parser. */
            if(app->resp_len > 0 && app->resp_buf[app->resp_len - 1] != ' ' &&
               app->resp_len + 1 < OBD_RESP_SIZE) {
                app->resp_buf[app->resp_len++] = ' ';
            }
            continue;
        }
        if(app->resp_len + 1 < OBD_RESP_SIZE) {
            app->resp_buf[app->resp_len++] = (char)b;
        }
    }
    return done;
}

static void obd_send_cmd(ObdApp* app, const char* cmd) {
    snprintf(app->pending_cmd, sizeof(app->pending_cmd), "%s", cmd);
    furi_hal_serial_tx(app->uart, (const uint8_t*)cmd, strlen(cmd));
    furi_hal_serial_tx(app->uart, (const uint8_t*)"\r", 1);
    furi_hal_serial_tx_wait_complete(app->uart);
    app->resp_len = 0;
    app->resp_buf[0] = '\0';
    app->resp_ready = false;
    app->wait_ticks = 0;
    app->busy = true;
}

/* ------------------------------------------------------------------ */
/* Link management                                                     */
/* ------------------------------------------------------------------ */

static void obd_link_stop(ObdApp* app) {
    if(app->uart != NULL) {
        furi_hal_serial_async_rx_stop(app->uart);
        furi_hal_serial_deinit(app->uart);
        furi_hal_serial_control_release(app->uart);
        app->uart = NULL;
    }
    app->busy = false;
    if(app->link != ObdLinkDemo) app->link = ObdLinkOff;
}

static bool obd_link_start(ObdApp* app) {
    app->link = ObdLinkInit;
    app->init_step = 0;
    app->init_retries = 0;
    app->no_data_streak = 0;
    app->rx_head = 0;
    app->rx_tail = 0;
    app->uart = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(app->uart == NULL) {
        app->link = ObdLinkNoAdapter;
        return false;
    }
    furi_hal_serial_init(app->uart, obd_bauds[app->baud_idx]);
    furi_hal_serial_async_rx_start(app->uart, obd_rx_callback, app, false);
    obd_send_cmd(app, OBD_INIT_CMDS[0]);
    return true;
}

/* Find the diagnostics item id for a Mode 01 PID (first match).
 * Returns -1 when the PID has no table row. */
static int obd_diag_id_for_pid(uint8_t pid) {
    for(int i = 0; i < OBD_DIAG_COUNT; i++) {
        if(OBD_DIAG_ITEMS[i].mode == 1 && OBD_DIAG_ITEMS[i].pid == pid) return i;
    }
    return -1;
}

/* Apply one parsed Mode 01 value to the diagnostics table + the
 * legacy gauge fields + min/max/sample counts. */
static void obd_apply_diag(ObdApp* app, int id, const uint8_t* d, int n) {
    if(id < 0 || id >= OBD_DIAG_COUNT) return;
    const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
    int32_t v = 0;
    if(!obd_diag_compute(it, d, n, &v)) return;
    app->last_update_tick = app->tick;
    app->diag_val[id] = v;
    if(!app->diag_has[id]) {
        app->diag_min[id] = v;
        app->diag_max[id] = v;
    } else {
        if(v < app->diag_min[id]) app->diag_min[id] = v;
        if(v > app->diag_max[id]) app->diag_max[id] = v;
    }
    app->diag_has[id] = true;
    app->diag_sup[id] = true;
    app->diag_samples[id]++;
    /* Keep the legacy gauge fields in sync for the gauges view. */
    switch(id) {
    case OBD_D_RPM:
        app->rpm = (int)v;
        app->has_rpm = true;
        if(app->rpm < app->min_rpm) app->min_rpm = app->rpm;
        if(app->rpm > app->max_rpm) app->max_rpm = app->rpm;
        break;
    case OBD_D_SPEED:
        app->speed_kmh = (int)v;
        app->has_speed = true;
        if(app->speed_kmh > app->max_speed_kmh) app->max_speed_kmh = app->speed_kmh;
        break;
    case OBD_D_COOLANT:
        app->coolant_c = (int)v;
        app->has_coolant = true;
        if(app->coolant_c < app->min_coolant_c) app->min_coolant_c = app->coolant_c;
        if(app->coolant_c > app->max_coolant_c) app->max_coolant_c = app->coolant_c;
        break;
    case OBD_D_THROTTLE:
        app->throttle = (int)v;
        app->has_throttle = true;
        break;
    case OBD_D_LOAD:
        app->load = (int)v;
        app->has_load = true;
        break;
    case OBD_D_IAT:
        app->iat_c = (int)v;
        app->has_iat = true;
        break;
    case OBD_D_FUEL_LVL:
        app->fuel = (int)v;
        app->has_fuel = true;
        break;
    default:
        break;
    }
}

/* Apply one parsed Mode 01 value to the live state + min/max. */

/* --- Job queue (on-demand reads: DTCs, Mode 06, Mode 09, support scans) --- */

static bool obd_queue_job(ObdApp* app, ObdJobKind kind, uint8_t arg) {
    uint8_t next = (uint8_t)((app->job_tail + 1) % OBD_JOB_MAX);
    if(next == app->job_head) return false; /* full */
    app->jobs[app->job_tail].kind = kind;
    app->jobs[app->job_tail].arg = arg;
    app->job_tail = next;
    return true;
}

static void obd_send_job(ObdApp* app, ObdJob j) {
    char cmd[16];
    app->pending_job = j.kind;
    app->pending_job_arg = j.arg;
    switch(j.kind) {
    case ObdJobSup:
        snprintf(cmd, sizeof(cmd), "01 %02X", j.arg);
        break;
    case ObdJobMsup:
        snprintf(cmd, sizeof(cmd), "06 %02X", j.arg);
        break;
    case ObdJobInfoSup:
        snprintf(cmd, sizeof(cmd), "09 00");
        break;
    case ObdJobDtc03:
        snprintf(cmd, sizeof(cmd), "03");
        break;
    case ObdJobDtc07:
        snprintf(cmd, sizeof(cmd), "07");
        break;
    case ObdJobDtc0A:
        snprintf(cmd, sizeof(cmd), "0A");
        break;
    case ObdJobM06:
        snprintf(cmd, sizeof(cmd), "06 %02X", j.arg);
        break;
    case ObdJobM09:
        snprintf(cmd, sizeof(cmd), "09 %02X", j.arg);
        break;
    case ObdJobOdo:
        snprintf(cmd, sizeof(cmd), "01 A6");
        break;
    case ObdJobClear:
        snprintf(cmd, sizeof(cmd), "04");
        break;
    default:
        app->pending_job = ObdJobNone;
        return;
    }
    obd_send_cmd(app, cmd);
}

static void obd_queue_support_scan(ObdApp* app) {
    obd_queue_job(app, ObdJobSup, 0x20);
    obd_queue_job(app, ObdJobSup, 0x40);
    obd_queue_job(app, ObdJobSup, 0x60);
    obd_queue_job(app, ObdJobSup, 0xA0);
    obd_queue_job(app, ObdJobInfoSup, 0);
    obd_queue_job(app, ObdJobMsup, 0x00);
    obd_queue_job(app, ObdJobMsup, 0x20);
    obd_queue_job(app, ObdJobMsup, 0x40);
    obd_queue_job(app, ObdJobMsup, 0x60);
    obd_queue_job(app, ObdJobMsup, 0x80);
    obd_queue_job(app, ObdJobMsup, 0xA0);
}

static void obd_queue_dtc_read_all(ObdApp* app) {
    obd_queue_job(app, ObdJobDtc03, 0);
    obd_queue_job(app, ObdJobDtc07, 0);
    obd_queue_job(app, ObdJobDtc0A, 0);
}

static void obd_queue_misfire_read(ObdApp* app) {
    app->has_misfire = false;
    for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++)
        app->misfire[i] = 0;
    app->m06_count = 0;
    /* General + cylinders 1-8. Unsupported MIDs answer NO DATA
     * and are simply skipped. */
    obd_queue_job(app, ObdJobM06, OBD_M06_MID_MISFIRE_GEN);
    for(int cyl = 0; cyl < OBD_MISFIRE_MAX_CYL; cyl++)
        obd_queue_job(app, ObdJobM06, (uint8_t)(OBD_M06_MID_MISFIRE_CYL1 + cyl));
}

static void obd_queue_mode06_read_all(ObdApp* app) {
    app->m06_count = 0;
    int queued = 0;
    for(int mid = 1; mid <= 0xAD && queued < 12; mid++) {
        if(!app->sup_scanned || obd_mid_supported(app->msup, (uint8_t)mid)) {
            if(obd_queue_job(app, ObdJobM06, (uint8_t)mid)) queued++;
        }
    }
}

static void obd_queue_vehicle_read(ObdApp* app) {
    if(!app->has_vin) obd_queue_job(app, ObdJobM09, 0x02);
    if(!app->has_calid) obd_queue_job(app, ObdJobM09, 0x04);
    if(!app->has_cvn) obd_queue_job(app, ObdJobM09, 0x06);
    if(!app->has_ecu) obd_queue_job(app, ObdJobM09, 0x0A);
}

/* Rebuild the DTC code list submenu for the open list kind. */
static void obd_rebuild_dtc_list(ObdApp* app) {
    submenu_reset(app->dtc_submenu);
    const char(*codes)[6] = NULL;
    int count = 0;
    if(app->dtc_view_kind == 0) {
        codes = app->dtc_codes;
        count = app->dtc_count;
    } else if(app->dtc_view_kind == 1) {
        codes = app->dtc_pend;
        count = app->dtc_pend_count;
    } else {
        codes = app->dtc_perm;
        count = app->dtc_perm_count;
    }
    if(count == 0) {
        submenu_add_item(app->dtc_submenu, "No codes found", 0, NULL, NULL);
    } else {
        for(int i = 0; i < count; i++) {
            submenu_add_item(app->dtc_submenu, codes[i], (uint32_t)i, obd_dtc_list_callback, app);
        }
    }
}

/* Log a Mode 04 clear to SD (timestamp + codes that were present
 * before clearing). Never the PIN — the OBD module has no PIN. */
static void obd_log_clear(ObdApp* app, bool ok) {
    if(app->storage == NULL) return;
    storage_simply_mkdir(app->storage, OBD_LOG_DIR);
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    char line[256];
    snprintf(
        line,
        sizeof(line),
        "%02u-%02u %02u:%02u:%02u clear %s before: %s\n",
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second,
        ok ? "OK" : "FAILED",
        app->clear_before[0] ? app->clear_before : "none");
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, OBD_CLEAR_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        storage_file_write(f, line, strlen(line));
        storage_file_close(f);
    }
    storage_file_free(f);
}

/* Handle a completed response for the outstanding command. */
static void obd_handle_response(ObdApp* app) {
    app->busy = false;
    const char* resp = app->resp_buf;

    if(app->link == ObdLinkInit) {
        if(app->init_step == 0) {
            /* ATZ: expect the ELM327 banner. Anything else after
             * a retry means no adapter is really there. */
            if(strstr(resp, "ELM327") == NULL && strstr(resp, "ELM") == NULL) {
                if(app->init_retries == 0) {
                    app->init_retries++;
                    obd_send_cmd(app, OBD_INIT_CMDS[0]);
                    return;
                }
                app->link = ObdLinkNoAdapter;
                obd_link_stop(app);
                app->link = ObdLinkNoAdapter;
                return;
            }
        }
        if(app->init_step == OBD_INIT_CMD_COUNT - 1) {
            /* 0100: "41 00 ..." proves the car answers. NO DATA
             * here = adapter OK, car silent — the 2003 Ram case. */
            if(obd_resp_is_error(resp)) {
                app->link = ObdLinkNoData;
                obd_link_stop(app);
                app->link = ObdLinkNoData;
                return;
            }
            /* Fold the 0100 support bits, go live, and queue the
             * rest of the support scan (0120/0140/0160/01A0,
             * 0900, Mode 06 MID blocks). */
            obd_sup_fold_41(resp, 0x00, app->sup);
            app->link = ObdLinkLive;
            app->poll_idx = 0;
            app->poll_since_volt = 0;
            obd_queue_support_scan(app);
            return;
        }
        app->init_step++;
        obd_send_cmd(app, OBD_INIT_CMDS[app->init_step]);
        return;
    }

    /* --- Job responses --- */
    if(app->pending_job != ObdJobNone) {
        ObdJobKind kind = app->pending_job;
        uint8_t arg = app->pending_job_arg;
        app->pending_job = ObdJobNone;
        switch(kind) {
        case ObdJobSup:
            if(arg == 0xA0) {
                /* PIDs A1-C0 into sup_hi (bit for PID n is
                 * sup_hi[(n-0xA1)/8] bit 7-((n-0xA1)%8)). */
                uint8_t d[4];
                int n = 0;
                if(obd_parse_41x(resp, 0xA0, d, &n) && n >= 4) {
                    for(int i = 0; i < 4; i++)
                        app->sup_hi[i] = d[i];
                    app->odo_supported = (app->sup_hi[(0xA6 - 0xA1) / 8] &
                                          (uint8_t)(0x80u >> ((0xA6 - 0xA1) % 8))) != 0;
                }
            } else {
                obd_sup_fold_41(resp, arg, app->sup);
                if(arg == 0x60) app->sup_scanned = true;
            }
            return;
        case ObdJobMsup:
            obd_msup_fold_46(resp, arg, app->msup);
            return;
        case ObdJobInfoSup:
            obd_parse_info_support(resp, app->info_sup);
            return;
        case ObdJobDtc03:
        case ObdJobDtc07:
        case ObdJobDtc0A: {
            char(*dst)[6] = NULL;
            int* dst_count = NULL;
            uint8_t sid = 0x43;
            if(kind == ObdJobDtc03) {
                dst = app->dtc_codes;
                dst_count = &app->dtc_count;
                sid = 0x43;
            } else if(kind == ObdJobDtc07) {
                dst = app->dtc_pend;
                dst_count = &app->dtc_pend_count;
                sid = 0x47;
            } else {
                dst = app->dtc_perm;
                dst_count = &app->dtc_perm_count;
                sid = 0x4A;
            }
            *dst_count =
                obd_resp_is_error(resp) ? 0 : obd_parse_mode_dtcs(resp, sid, dst, OBD_MAX_DTCS);
            app->dtc_read_done = true;
            obd_rebuild_dtc_list(app);
            if(app->clear_await_verify) {
                app->clear_await_verify = false;
                bool all_clear = (app->dtc_count == 0) && (app->dtc_pend_count == 0) &&
                                 (app->dtc_perm_count == 0);
                app->clear_state = obd_clear_next(app->clear_state, all_clear ? 2 : 3);
                snprintf(
                    app->clear_result,
                    sizeof(app->clear_result),
                    all_clear ? "Codes cleared — 0 codes" : "Clear failed — codes still present");
                obd_log_clear(app, all_clear);
                obd_push_clear_model(app);
            }
            return;
        }
        case ObdJobM06: {
            if(obd_resp_is_error(resp)) return;
            ObdMode06Rec recs[8];
            int n = obd_parse_mode06(resp, recs, 8);
            for(int i = 0; i < n && app->m06_count < 24; i++)
                app->m06_recs[app->m06_count++] = recs[i];
            app->has_m06 = app->m06_count > 0;
            /* Refresh misfire counts from all records so far. */
            uint16_t counts[OBD_MISFIRE_MAX_CYL];
            int found = obd_misfire_counts(app->m06_recs, app->m06_count, counts);
            if(found > 0) {
                for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++)
                    app->misfire[i] = counts[i];
                app->has_misfire = true;
            }
            return;
        }
        case ObdJobM09:
            if(obd_resp_is_error(resp)) return;
            if(arg == 0x02) app->has_vin = obd_parse_vin(resp, app->vin, sizeof(app->vin));
            if(arg == 0x04) app->has_calid = obd_parse_calid(resp, app->calid, sizeof(app->calid));
            if(arg == 0x06) app->has_cvn = obd_parse_cvn(resp, app->cvn, sizeof(app->cvn));
            if(arg == 0x0A)
                app->has_ecu = obd_parse_ecu_name(resp, app->ecu_name, sizeof(app->ecu_name));
            return;
        case ObdJobOdo: {
            if(obd_resp_is_error(resp)) {
                app->odo_supported = false;
                app->has_odo = false;
                return;
            }
            uint8_t d[4];
            int n = 0;
            if(obd_parse_41x(resp, 0xA6, d, &n) && n >= 4) {
                app->odo_tenths_km = obd_odometer_tenths_km(d[0], d[1], d[2], d[3]);
                app->has_odo = true;
                app->odo_supported = true;
            } else {
                app->odo_supported = false;
            }
            return;
        }
        case ObdJobClear: {
            bool ok = obd_clear_resp_ok(resp);
            if(!ok) {
                /* The car refused the clear. Fail now. */
                app->clear_state = obd_clear_next(app->clear_state, 3);
                snprintf(
                    app->clear_result, sizeof(app->clear_result), "Clear failed — car refused");
                obd_log_clear(app, false);
                return;
            }
            /* Positive response: verify with a fresh read before
             * claiming success. */
            app->clear_await_verify = true;
            obd_queue_dtc_read_all(app);
            return;
        }
        default:
            return;
        }
    }

    /* Live polling response. */
    if(strncmp(app->pending_cmd, "ATRV", 4) == 0) {
        int v = 0;
        if(obd_parse_voltage(resp, &v)) {
            app->volts_x10 = v;
            app->has_volts = true;
            app->last_update_tick = app->tick;
            app->diag_val[OBD_D_BATTERY] = v;
            if(!app->diag_has[OBD_D_BATTERY]) {
                app->diag_min[OBD_D_BATTERY] = v;
                app->diag_max[OBD_D_BATTERY] = v;
            } else {
                if(v < app->diag_min[OBD_D_BATTERY]) app->diag_min[OBD_D_BATTERY] = v;
                if(v > app->diag_max[OBD_D_BATTERY]) app->diag_max[OBD_D_BATTERY] = v;
            }
            app->diag_has[OBD_D_BATTERY] = true;
            app->diag_sup[OBD_D_BATTERY] = true;
            app->diag_samples[OBD_D_BATTERY]++;
        }
        return;
    }
    if(strncmp(app->pending_cmd, "22 ", 3) == 0) {
        /* Custom PID, Mode 22: "62 <DID> <data>". */
        uint8_t d[4];
        int n = 0;
        if(obd_resp_is_error(resp)) return;
        if(obd_parse_62(resp, app->custom.pid, d, &n)) {
            int32_t v = 0;
            if(obd_custom_compute(&app->custom, d[0], n > 1 ? d[1] : 0, &v)) {
                app->diag_val[OBD_D_CUSTOM] = v;
                app->diag_has[OBD_D_CUSTOM] = true;
                app->diag_sup[OBD_D_CUSTOM] = true;
                app->diag_samples[OBD_D_CUSTOM]++;
            }
        }
        return;
    }
    if(app->pending_cmd[0] == '0' && app->pending_cmd[1] == '1' && app->pending_cmd[2] == ' ') {
        uint8_t pid = (uint8_t)strtol(app->pending_cmd + 3, NULL, 16);
        if(obd_resp_is_error(resp)) {
            app->no_data_streak++;
            if(app->sup_scanned) {
                int id = obd_diag_id_for_pid(pid);
                if(id >= 0) app->diag_sup[id] = false;
            }
            if(app->no_data_streak >= (int)(OBD_PID_COUNT * 2)) {
                app->link = ObdLinkNoData;
            }
            return;
        }
        app->no_data_streak = 0;
        uint8_t d[4];
        int n = 0;
        if(!obd_parse_41x(resp, pid, d, &n)) return;
        if(pid == 0x01) {
            /* Readiness: parse the monitor block. */
            bool mil = false;
            int dtcs = 0;
            bool ci = false;
            if(obd_parse_monitor_status(resp, &mil, &dtcs, &ci, app->monitors)) {
                app->mil_on = mil;
                app->mil_dtcs = dtcs;
                app->is_ci = ci;
                app->has_monitors = true;
                app->diag_val[OBD_D_READINESS] = dtcs;
                app->diag_has[OBD_D_READINESS] = true;
                app->diag_sup[OBD_D_READINESS] = true;
            }
            return;
        }
        if(pid == 0x02) {
            /* Freeze-frame DTC: 2 bytes, J2012. */
            if(n >= 2) {
                char code[6];
                obd_dtc_from_bytes(d[0], d[1], code, sizeof(code));
                app->diag_val[OBD_D_FREEZE_DTC] = (int32_t)((d[0] << 8) | d[1]);
                app->diag_has[OBD_D_FREEZE_DTC] = true;
                app->diag_sup[OBD_D_FREEZE_DTC] = true;
            }
            return;
        }
        int id = obd_diag_id_for_pid(pid);
        if(id >= 0) obd_apply_diag(app, id, d, n);
    }
}

static void obd_poll_next(ObdApp* app) {
    /* On-demand jobs first, one per tick. */
    if(app->job_head != app->job_tail) {
        ObdJob j = app->jobs[app->job_head];
        app->job_head = (uint8_t)((app->job_head + 1) % OBD_JOB_MAX);
        obd_send_job(app, j);
        return;
    }
    app->poll_since_volt++;
    if(app->poll_since_volt >= 20 && obd_diag_is_on(app->diag_mask, OBD_D_BATTERY)) {
        app->poll_since_volt = 0;
        obd_send_cmd(app, "ATRV");
        return;
    }
    /* Fast set every 3rd poll tick: RPM / Speed / Coolant. */
    if((app->tick % 3) == 0) {
        static const int fast_ids[3] = {OBD_D_RPM, OBD_D_SPEED, OBD_D_COOLANT};
        int id = fast_ids[app->poll_fast_idx % 3];
        app->poll_fast_idx++;
        if(obd_diag_is_on(app->diag_mask, id) &&
           (!app->sup_scanned || obd_pid_supported(app->sup, OBD_DIAG_ITEMS[id].pid))) {
            char cmd[8];
            snprintf(cmd, sizeof(cmd), "01 %02X", OBD_DIAG_ITEMS[id].pid);
            obd_send_cmd(app, cmd);
            return;
        }
    }
    /* Slow set: round-robin over enabled pollable items. */
    for(int step = 0; step < OBD_DIAG_COUNT; step++) {
        int id = (app->poll_slow_idx + step) % OBD_DIAG_COUNT;
        app->poll_slow_idx = (id + 1) % OBD_DIAG_COUNT;
        const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
        if(!obd_diag_is_on(app->diag_mask, id)) continue;
        if(it->mode != 1 || it->pid == 0) continue; /* not a Mode 01 poll */
        if(it->kind != OBD_DIAG_READ && it->kind != OBD_DIAG_HEALTH && it->kind != OBD_DIAG_STATUS)
            continue;
        if(app->sup_scanned && !obd_pid_supported(app->sup, it->pid)) {
            app->diag_sup[id] = false;
            continue;
        }
        char cmd[8];
        snprintf(cmd, sizeof(cmd), "01 %02X", it->pid);
        obd_send_cmd(app, cmd);
        return;
    }
    /* Custom PID slot, when enabled + configured. */
    if(app->custom.enabled && obd_diag_is_on(app->diag_mask, OBD_D_CUSTOM)) {
        char cmd[16];
        if(obd_custom_cmd(&app->custom, cmd, sizeof(cmd))) {
            obd_send_cmd(app, cmd);
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* SD log (best effort)                                                */
/* ------------------------------------------------------------------ */

static void obd_log_line(ObdApp* app) {
    if(app->storage == NULL || app->link != ObdLinkLive) return;
    if(!app->has_rpm && !app->has_speed) return;
    storage_simply_mkdir(app->storage, OBD_LOG_DIR);
    if(!app->log_header_done) {
        File* chk = storage_file_alloc(app->storage);
        bool exists = storage_file_open(chk, OBD_LOG_PATH, FSAM_READ, FSOM_OPEN_EXISTING);
        if(exists) storage_file_close(chk);
        storage_file_free(chk);
        if(!exists) {
            File* f = storage_file_alloc(app->storage);
            if(storage_file_open(f, OBD_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
                const char* hdr = "time,rpm,speed_kmh,coolant_c,throttle,load,iat_c,fuel,volts\n";
                storage_file_write(f, hdr, strlen(hdr));
                storage_file_close(f);
            }
            storage_file_free(f);
        }
        app->log_header_done = true;
    }
    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    char line[160];
    snprintf(
        line,
        sizeof(line),
        "%02u-%02u %02u:%02u:%02u,%d,%d,%d,%d,%d,%d,%d,%d.%d\n",
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second,
        app->has_rpm ? app->rpm : -1,
        app->has_speed ? app->speed_kmh : -1,
        app->has_coolant ? app->coolant_c : -1,
        app->has_throttle ? app->throttle : -1,
        app->has_load ? app->load : -1,
        app->has_iat ? app->iat_c : -1,
        app->has_fuel ? app->fuel : -1,
        app->volts_x10 / 10,
        app->volts_x10 % 10);
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, OBD_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        storage_file_write(f, line, strlen(line));
        storage_file_close(f);
    }
    storage_file_free(f);
}

/* ------------------------------------------------------------------ */
/* Timer (50 ms): UART state machine, demo, warnings, model push      */
/* ------------------------------------------------------------------ */

static void obd_push_model(ObdApp* app);

static void obd_timer_callback(void* context) {
    ObdApp* app = context;
    app->tick++;

    if(app->demo) {
        if(app->tick % 5 == 0) {
            app->demo_tick++;
            /* Demo: every ON item gets a plausible simulated value
             * (mostly GOOD, O2 B1S2 stuck, EGR error high — see
             * obd_logic.c). Items with no demo value stay
             * unsupported/UNKNOWN, like a real car that lacks them. */
            for(int id = 0; id < OBD_DIAG_COUNT; id++) {
                int32_t v = 0;
                if(!obd_diag_is_on(app->diag_mask, id)) continue;
                if(!obd_demo_value(id, app->demo_tick, &v)) continue;
                const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
                if(it->kind != OBD_DIAG_READ && it->kind != OBD_DIAG_HEALTH &&
                   it->kind != OBD_DIAG_STATUS)
                    continue;
                app->diag_val[id] = v;
                if(!app->diag_has[id]) {
                    app->diag_min[id] = v;
                    app->diag_max[id] = v;
                } else {
                    if(v < app->diag_min[id]) app->diag_min[id] = v;
                    if(v > app->diag_max[id]) app->diag_max[id] = v;
                }
                app->diag_has[id] = true;
                app->diag_sup[id] = true;
                app->diag_samples[id]++;
            }
            /* Legacy gauge fields from the demo table. */
            app->rpm = (int)app->diag_val[OBD_D_RPM];
            app->speed_kmh = (int)app->diag_val[OBD_D_SPEED];
            app->coolant_c = (int)app->diag_val[OBD_D_COOLANT];
            app->throttle = (int)app->diag_val[OBD_D_THROTTLE];
            app->load = (int)app->diag_val[OBD_D_LOAD];
            app->iat_c = (int)app->diag_val[OBD_D_IAT];
            app->fuel = (int)app->diag_val[OBD_D_FUEL_LVL];
            app->volts_x10 = (int)app->diag_val[OBD_D_BATTERY];
            app->has_rpm = app->has_speed = app->has_coolant = app->has_throttle = app->has_load =
                app->has_iat = app->has_fuel = app->has_volts = true;
            app->last_update_tick = app->tick;
            if(app->rpm < app->min_rpm) app->min_rpm = app->rpm;
            if(app->rpm > app->max_rpm) app->max_rpm = app->rpm;
            if(app->coolant_c < app->min_coolant_c) app->min_coolant_c = app->coolant_c;
            if(app->coolant_c > app->max_coolant_c) app->max_coolant_c = app->coolant_c;
            if(app->speed_kmh > app->max_speed_kmh) app->max_speed_kmh = app->speed_kmh;
            /* Demo readiness + odometer (set once). */
            if(!app->has_monitors) {
                obd_demo_readiness(app->monitors);
                app->mil_on = true;
                app->mil_dtcs = 2;
                app->has_monitors = true;
            }
            app->odo_tenths_km = 2293315; /* 142,500 mi */
            app->has_odo = true;
            app->odo_supported = true;
        }
    } else if(app->link == ObdLinkInit || app->link == ObdLinkLive) {
        if(app->uart != NULL) {
            obd_drain_rx(app);
            if(app->resp_ready) {
                app->resp_ready = false;
                obd_handle_response(app);
            } else if(app->busy) {
                app->wait_ticks++;
                if(app->wait_ticks >= OBD_RESP_TIMEOUT_TICKS) {
                    /* Command timed out: drop it, move on. During
                     * init a timeout means no adapter. */
                    app->busy = false;
                    if(app->link == ObdLinkInit) {
                        app->link = ObdLinkNoAdapter;
                        obd_link_stop(app);
                        app->link = ObdLinkNoAdapter;
                    }
                }
            }
            if(!app->busy && app->link == ObdLinkLive) {
                obd_poll_next(app);
            }
        }
        if(app->tick - app->last_log_tick >= OBD_LOG_TICKS) {
            app->last_log_tick = app->tick;
            obd_log_line(app);
        }
    }

    /* History ring (250 ms per sample) for the sparklines. */
    if(app->tick % 5 == 0) {
        uint8_t idx = app->hist_idx;
        app->hist_rpm[idx] = (int16_t)app->rpm;
        app->hist_clt[idx] = (int16_t)app->coolant_c;
        app->hist_spd[idx] = (int16_t)app->speed_kmh;
        app->hist_map[idx] = (int16_t)(app->diag_has[OBD_D_MAP] ? app->diag_val[OBD_D_MAP] : 0);
        app->hist_maf[idx] = (int16_t)(app->diag_has[OBD_D_MAF] ? app->diag_val[OBD_D_MAF] : 0);
        app->hist_idx = (uint8_t)((idx + 1) % OBD_HIST_LEN);
        if(app->hist_idx == 0) app->hist_full = true;
    }

    /* Warnings: coolant > 230 F or RPM over redline. Edge-trigger
     * the vibrate; beep at most once a second while warning. */
    bool warning = false;
    if(app->has_coolant && app->temp_f && obd_c_to_f(app->coolant_c) > OBD_COOLANT_WARN_F)
        warning = true;
    if(app->has_coolant && !app->temp_f && app->coolant_c > 110) warning = true;
    if(app->has_rpm && app->rpm > app->redline) warning = true;
    if(warning && !app->warned) {
        notification_message(app->notification, &sequence_single_vibro);
    }
    if(warning && !app->muted && app->tick - app->last_warn_beep_tick >= (1000 / OBD_TIMER_MS)) {
        app->last_warn_beep_tick = app->tick;
        notification_message(app->notification, &obd_seq_beep);
    }
    app->warned = warning;

    obd_push_model(app);
}

/* ------------------------------------------------------------------ */
/* Gauges view                                                         */
/* ------------------------------------------------------------------ */

static void obd_push_model(ObdApp* app) {
    with_view_model(
        app->gauges_view,
        ObdGaugeModel * model,
        {
            model->rpm = app->rpm;
            model->speed_kmh = app->speed_kmh;
            model->coolant_c = app->coolant_c;
            model->throttle = app->throttle;
            model->load = app->load;
            model->iat_c = app->iat_c;
            model->fuel = app->fuel;
            model->volts_x10 = app->volts_x10;
            model->has_data = app->has_rpm || app->has_speed || app->has_coolant;
            model->link = app->link;
            model->page = app->gauge_page;
            model->frozen = app->frozen;
            model->demo = app->demo;
            model->units_mph = app->units_mph;
            model->temp_f = app->temp_f;
            model->redline = app->redline;
            model->min_rpm = app->min_rpm;
            model->max_rpm = app->max_rpm;
            model->min_coolant_c = app->min_coolant_c;
            model->max_coolant_c = app->max_coolant_c;
            model->max_speed_kmh = app->max_speed_kmh;
            model->warning = app->warned;
            model->tick = app->tick;
            model->map_kpa = app->diag_has[OBD_D_MAP] ? (int)app->diag_val[OBD_D_MAP] : 0;
            model->maf_x10 = app->diag_has[OBD_D_MAF] ? (int)app->diag_val[OBD_D_MAF] : 0;
            model->has_map = app->diag_has[OBD_D_MAP];
            model->has_maf = app->diag_has[OBD_D_MAF];
            for(int i = 0; i < OBD_HIST_LEN; i++) {
                model->hist_rpm[i] = app->hist_rpm[i];
                model->hist_clt[i] = app->hist_clt[i];
                model->hist_spd[i] = app->hist_spd[i];
                model->hist_map[i] = app->hist_map[i];
                model->hist_maf[i] = app->hist_maf[i];
            }
            model->hist_n = app->hist_full ? OBD_HIST_LEN : app->hist_idx;
            model->hist_full = app->hist_full;
            model->hist_start = app->hist_full ? app->hist_idx : 0;
        },
        true);
    obd_push_diag_models(app);
}

static void obd_gauges_draw(Canvas* canvas, void* context) {
    ObdGaugeModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    if(m->link == ObdLinkNoAdapter) {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(canvas, 2, 14, "NO ADAPTER");
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 26, "No ELM327 answered on");
        canvas_draw_str(canvas, 2, 36, "Flipper UART (GPIO 13/14).");
        canvas_draw_str(canvas, 2, 46, "Check wiring + power,");
        canvas_draw_str(canvas, 2, 56, "then OK to retry.");
        return;
    }
    if(m->link == ObdLinkNoData) {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(canvas, 2, 14, "NO DATA");
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 26, "Adapter OK, car silent.");
        canvas_draw_str(canvas, 2, 36, "Ignition on? CAN vehicle?");
        canvas_draw_str(canvas, 2, 46, "2003 Ram has NO CAN on");
        canvas_draw_str(canvas, 2, 56, "OBD2 - it will not answer.");
        return;
    }
    if(m->link == ObdLinkInit) {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str(canvas, 2, 14, "CONNECTING...");
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 26, "Talking to ELM327...");
        canvas_draw_str(canvas, 2, 36, "ATZ, ATE0, ATSP0, 0100");
        return;
    }

    /* Header: mode + units + freeze. */
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    snprintf(
        buf,
        sizeof(buf),
        "%s %s%s",
        m->demo ? "DEMO" : "LIVE",
        m->units_mph ? "mph" : "km/h",
        m->frozen ? " HOLD" : "");
    canvas_draw_str(canvas, 2, 9, buf);
    if(m->warning && ((m->tick / 10) % 2 == 0)) {
        canvas_draw_str(canvas, 78, 9, "WARN!");
    } else if(m->warning) {
        canvas_draw_str(canvas, 78, 9, "      ");
    }

    /* Dial trig table: sin/cos x1000 for -120..+120 deg in 15 deg
     * steps. 0 deg = straight up; screen y grows downward. */
    static const int16_t obd_sin15[17] = {
        -866,
        -966,
        -1000,
        -966,
        -866,
        -707,
        -500,
        -259,
        0,
        259,
        500,
        707,
        866,
        966,
        1000,
        966,
        866,
    };
    static const int16_t obd_cos15[17] = {
        -500,
        -259,
        0,
        259,
        500,
        707,
        866,
        966,
        1000,
        966,
        866,
        707,
        500,
        259,
        0,
        -259,
        -500,
    };

    if(m->page == 0) {
        /* RPM dial (left) + big numbers (right). */
        int cx = 30, cy = 40, r = 20;
        for(int i = 0; i < 17; i++) {
            int x1 = cx + (r * obd_sin15[i]) / 1000;
            int y1 = cy - (r * obd_cos15[i]) / 1000;
            int ri = (i % 4 == 0) ? 15 : 17; /* long tick each 2000 rpm */
            int x0 = cx + (ri * obd_sin15[i]) / 1000;
            int y0 = cy - (ri * obd_cos15[i]) / 1000;
            canvas_draw_line(canvas, x0, y0, x1, y1);
        }
        int angle_idx = (m->rpm * 3 / 100 + 120) / 15; /* -120..+120 */
        if(angle_idx < 0) angle_idx = 0;
        if(angle_idx > 16) angle_idx = 16;
        int nx = cx + ((r - 3) * obd_sin15[angle_idx]) / 1000;
        int ny = cy - ((r - 3) * obd_cos15[angle_idx]) / 1000;
        canvas_draw_line(canvas, cx, cy, nx, ny);
        canvas_draw_dot(canvas, cx, cy);
        canvas_draw_dot(canvas, cx + 1, cy);
        canvas_draw_dot(canvas, cx, cy + 1);
        canvas_draw_dot(canvas, cx + 1, cy + 1);
        /* Numbers, right of the dial. */
        canvas_set_font(canvas, FontPrimary);
        snprintf(buf, sizeof(buf), "RPM %d", m->rpm);
        canvas_draw_str(canvas, 58, 22, buf);
        canvas_draw_frame(canvas, 58, 26, 68, 6);
        uint8_t fill = obd_bar(m->rpm, 0, OBD_RPM_MAX, 66);
        if(fill > 0) canvas_draw_box(canvas, 59, 27, fill, 4);
        canvas_set_font(canvas, FontSecondary);
        int spd = m->units_mph ? obd_kmh_to_mph(m->speed_kmh) : m->speed_kmh;
        int clt = m->temp_f ? obd_c_to_f(m->coolant_c) : m->coolant_c;
        snprintf(buf, sizeof(buf), "%s %d", m->units_mph ? "MPH" : "KMH", spd);
        canvas_draw_str(canvas, 58, 42, buf);
        snprintf(buf, sizeof(buf), "CL %d%c", clt, m->temp_f ? 'F' : 'C');
        canvas_draw_str(canvas, 58, 52, buf);
        snprintf(buf, sizeof(buf), "Pk RPM %d  Pg 1/3", m->max_rpm);
        canvas_draw_str(canvas, 2, 64, buf);
    } else if(m->page == 1) {
        canvas_set_font(canvas, FontSecondary);
        int clt_min = m->temp_f ? obd_c_to_f(m->min_coolant_c) : m->min_coolant_c;
        int clt_max = m->temp_f ? obd_c_to_f(m->max_coolant_c) : m->max_coolant_c;
        int iat = m->temp_f ? obd_c_to_f(m->iat_c) : m->iat_c;
        snprintf(buf, sizeof(buf), "THR %d%%", m->throttle);
        canvas_draw_str(canvas, 2, 20, buf);
        canvas_draw_frame(canvas, 2, 23, 124, 6);
        uint8_t f = obd_bar(m->throttle, 0, 100, 122);
        if(f > 0) canvas_draw_box(canvas, 3, 24, f, 4);
        snprintf(buf, sizeof(buf), "LOAD %d%%", m->load);
        canvas_draw_str(canvas, 2, 38, buf);
        canvas_draw_frame(canvas, 2, 41, 124, 6);
        f = obd_bar(m->load, 0, 100, 122);
        if(f > 0) canvas_draw_box(canvas, 3, 42, f, 4);
        snprintf(
            buf,
            sizeof(buf),
            "IAT %d%c  FUEL %d%%  %d.%dV",
            iat,
            m->temp_f ? 'F' : 'C',
            m->fuel,
            m->volts_x10 / 10,
            m->volts_x10 % 10);
        canvas_draw_str(canvas, 2, 55, buf);
        snprintf(
            buf,
            sizeof(buf),
            "CL %d-%d%c PkRPM %d 2/3",
            clt_min,
            clt_max,
            m->temp_f ? 'F' : 'C',
            m->max_rpm);
        canvas_draw_str(canvas, 2, 64, buf);
    } else {
        /* Page 3: sparklines — last 32 samples (~8 s). */
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, 2, 9, "HISTORY (last ~8 s)");
        struct {
            const char* label;
            const int16_t* hist;
            int min_v;
            int max_v;
            int cur;
        } rows[4] = {
            {"RPM", m->hist_rpm, 0, 8000, m->rpm},
            {"SPD", m->hist_spd, 0, 240, m->speed_kmh},
            {"CLT", m->hist_clt, -40, 215, m->coolant_c},
            {"MAP", m->hist_map, 0, 255, m->map_kpa},
        };
        for(int r = 0; r < 4; r++) {
            int y = 22 + r * 11;
            canvas_draw_str(canvas, 2, y, rows[r].label);
            /* Sparkline: x 30..96, height 8 above the baseline. */
            if(m->hist_n >= 2) {
                for(int i = 0; i < m->hist_n; i++) {
                    int16_t v = rows[r].hist[(m->hist_start + i) % OBD_HIST_LEN];
                    int px = 30 + (i * 66) / (m->hist_n - 1);
                    int py = y - 1 - ((v - rows[r].min_v) * 8) / (rows[r].max_v - rows[r].min_v);
                    if(py < y - 9) py = y - 9;
                    if(py > y - 1) py = y - 1;
                    canvas_draw_dot(canvas, px, py);
                }
            }
            snprintf(buf, sizeof(buf), "%d", rows[r].cur);
            canvas_draw_str(canvas, 100, y, buf);
        }
        canvas_draw_str(canvas, 2, 64, "L/R page  3/3");
    }
}

static bool obd_gauges_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    if(!app->demo && (app->link == ObdLinkNoAdapter || app->link == ObdLinkNoData)) {
        bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
        if(press && event->key == InputKeyOk) {
            /* Retry the link. */
            app->rpm = app->speed_kmh = app->coolant_c = 0;
            app->has_rpm = app->has_speed = app->has_coolant = false;
            obd_link_start(app);
            return true;
        }
        return false;
    }
    if(event->type == InputTypeLong && event->key == InputKeyOk) {
        /* Long OK: reset min/max/peak. */
        app->min_rpm = 99999;
        app->max_rpm = 0;
        app->min_coolant_c = 999;
        app->max_coolant_c = -999;
        app->max_speed_kmh = 0;
        return true;
    }
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        app->frozen = !app->frozen;
        return true;
    }
    if(event->key == InputKeyLeft || event->key == InputKeyRight) {
        int dir = (event->key == InputKeyRight) ? 1 : -1;
        app->gauge_page = (uint8_t)((app->gauge_page + dir + 3) % 3);
        return true;
    }
    return false;
}

static void obd_gauges_enter(void* context) {
    ObdApp* app = context;
    app->frozen = false;
    app->gauge_page = 0;
    app->min_rpm = 99999;
    app->max_rpm = 0;
    app->min_coolant_c = 999;
    app->max_coolant_c = -999;
    app->max_speed_kmh = 0;
    app->warned = false;
    if(app->demo) {
        app->link = ObdLinkDemo;
        app->demo_tick = 0;
    } else {
        obd_link_start(app);
    }
    obd_push_model(app);
    furi_timer_start(app->timer, furi_ms_to_ticks(OBD_TIMER_MS));
}

static void obd_gauges_exit(void* context) {
    ObdApp* app = context;
    furi_timer_stop(app->timer);
    if(!app->demo) obd_link_stop(app);
    app->link = ObdLinkOff;
}

static uint32_t obd_gauges_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* ------------------------------------------------------------------ */
/* ------------------------------------------------------------------ */
/* DTC menu (Confirmed / Pending / Permanent / Read All / Clear)       */
/* ------------------------------------------------------------------ */

static void obd_show_dtc_detail(ObdApp* app, int idx) {
    const char(*codes)[6] = NULL;
    int count = 0;
    if(app->dtc_view_kind == 0) {
        codes = app->dtc_codes;
        count = app->dtc_count;
    } else if(app->dtc_view_kind == 1) {
        codes = app->dtc_pend;
        count = app->dtc_pend_count;
    } else {
        codes = app->dtc_perm;
        count = app->dtc_perm_count;
    }
    if(idx < 0 || idx >= count) return;
    const char* code = codes[idx];
    ObdDtcInfo info;
    char* p = app->dtc_detail;
    size_t left = sizeof(app->dtc_detail);
    int n = snprintf(p, left, "%s\n\n", code);
    p += n;
    left -= (size_t)n;
    if(obd_dtc_lookup(code, &info)) {
        n = snprintf(
            p,
            left,
            "%s\n\nSystem: %s\n\nLikely causes:\n%s\n",
            info.meaning,
            info.system,
            info.causes);
        p += n;
        left -= (size_t)n;
    } else {
        snprintf(
            p,
            left,
            "Meaning not in the\nembedded 120-code\ntable. Full 4,452-code\ndatabase is in the goal\nfolder on the PC:\ndtc-database.json\n");
    }
    if(app->demo) {
        size_t used = strlen(app->dtc_detail);
        if(used + 1 < sizeof(app->dtc_detail)) {
            snprintf(
                app->dtc_detail + used,
                sizeof(app->dtc_detail) - used,
                "\n(DEMO codes, not from a car)");
        }
    }
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->dtc_detail);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewInfo);
}

static void obd_dtc_list_callback(void* context, uint32_t index) {
    ObdApp* app = context;
    int count = app->dtc_view_kind == 0 ? app->dtc_count :
                app->dtc_view_kind == 1 ? app->dtc_pend_count :
                                          app->dtc_perm_count;
    if(count == 0) return;
    obd_show_dtc_detail(app, (int)index);
}

static uint32_t obd_dtc_list_previous(void* context) {
    (void)context;
    return ObdViewDtcMenu;
}

static void obd_refresh_dtc_menu_labels(ObdApp* app) {
    char label[48];
    snprintf(label, sizeof(label), "Confirmed (%d)", app->dtc_count);
    submenu_change_item_label(app->dtc_menu_submenu, ObdDtcMenuConf, label);
    snprintf(label, sizeof(label), "Pending (%d)", app->dtc_pend_count);
    submenu_change_item_label(app->dtc_menu_submenu, ObdDtcMenuPend, label);
    snprintf(label, sizeof(label), "Permanent (%d)", app->dtc_perm_count);
    submenu_change_item_label(app->dtc_menu_submenu, ObdDtcMenuPerm, label);
}

static void obd_dtc_menu_callback(void* context, uint32_t index) {
    ObdApp* app = context;
    switch(index) {
    case ObdDtcMenuConf:
        app->dtc_view_kind = 0;
        obd_rebuild_dtc_list(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewDtcList);
        break;
    case ObdDtcMenuPend:
        app->dtc_view_kind = 1;
        obd_rebuild_dtc_list(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewDtcList);
        break;
    case ObdDtcMenuPerm:
        app->dtc_view_kind = 2;
        obd_rebuild_dtc_list(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewDtcList);
        break;
    case ObdDtcMenuReadAll:
        if(app->demo) {
            app->dtc_count = obd_demo_dtcs_confirmed(app->dtc_codes, OBD_MAX_DTCS);
            app->dtc_pend_count = obd_demo_dtcs_pending(app->dtc_pend, OBD_MAX_DTCS);
            app->dtc_perm_count = obd_demo_dtcs_permanent(app->dtc_perm, OBD_MAX_DTCS);
            app->dtc_read_done = true;
        } else {
            obd_queue_dtc_read_all(app);
        }
        obd_refresh_dtc_menu_labels(app);
        break;
    case ObdDtcMenuClear:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewClear);
        break;
    case ObdDtcMenuBack:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewMenu);
        break;
    default:
        break;
    }
}

static void obd_dtc_menu_enter(void* context) {
    ObdApp* app = context;
    obd_refresh_dtc_menu_labels(app);
}

static uint32_t obd_dtc_menu_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

static void obd_dtc_enter(void* context) {
    ObdApp* app = context;
    app->dtc_read_done = false;
    submenu_reset(app->dtc_submenu);
    submenu_add_item(app->dtc_submenu, "Reading codes...", 0, NULL, NULL);
    if(app->demo) {
        app->dtc_count = obd_demo_dtcs_confirmed(app->dtc_codes, OBD_MAX_DTCS);
        app->dtc_pend_count = obd_demo_dtcs_pending(app->dtc_pend, OBD_MAX_DTCS);
        app->dtc_perm_count = obd_demo_dtcs_permanent(app->dtc_perm, OBD_MAX_DTCS);
        app->dtc_read_done = true;
        obd_rebuild_dtc_list(app);
        return;
    }
    /* Live read: start the link, then the timer sends the jobs. */
    obd_link_start(app);
    obd_queue_dtc_read_all(app);
    furi_timer_start(app->timer, furi_ms_to_ticks(OBD_TIMER_MS));
}

static void obd_dtc_exit(void* context) {
    ObdApp* app = context;
    furi_timer_stop(app->timer);
    if(!app->demo) obd_link_stop(app);
}

/* ------------------------------------------------------------------ */
/* Diagnostics views: list, settings, health, misfire, Mode 06,      */
/* readiness, odometer, clear, custom PID                             */
/* ------------------------------------------------------------------ */

/* SD: diagnostics toggles + custom PID. */
static void obd_diag_save(ObdApp* app) {
    if(app->storage == NULL) return;
    char text[256];
    if(!obd_diag_serialize(app->diag_mask, &app->custom, text, sizeof(text))) return;
    storage_simply_mkdir(app->storage, OBD_LOG_DIR);
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, OBD_DIAG_PATH, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        storage_file_write(f, text, strlen(text));
        storage_file_close(f);
    }
    storage_file_free(f);
}

static void obd_diag_load(ObdApp* app) {
    obd_diag_default_mask(app->diag_mask);
    obd_custom_defaults(&app->custom);
    if(app->storage == NULL) return;
    File* f = storage_file_alloc(app->storage);
    if(!storage_file_open(f, OBD_DIAG_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        storage_file_free(f);
        return;
    }
    char text[256];
    uint16_t n = storage_file_read(f, (uint8_t*)text, sizeof(text) - 1);
    storage_file_close(f);
    storage_file_free(f);
    text[n] = '\0';
    obd_diag_parse(text, app->diag_mask, &app->custom);
}

static void obd_swap_save(ObdApp* app) {
    if(app->storage == NULL) return;
    char text[128];
    if(!obd_swap_serialize(&app->swap, text, sizeof(text))) return;
    storage_simply_mkdir(app->storage, OBD_LOG_DIR);
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, OBD_SWAP_PATH, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
        storage_file_write(f, text, strlen(text));
        storage_file_close(f);
    }
    storage_file_free(f);
}

static void obd_swap_load(ObdApp* app) {
    obd_swap_defaults(&app->swap);
    if(app->storage == NULL) return;
    File* f = storage_file_alloc(app->storage);
    if(!storage_file_open(f, OBD_SWAP_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        storage_file_free(f);
        return;
    }
    char text[128];
    uint16_t n = storage_file_read(f, (uint8_t*)text, sizeof(text) - 1);
    storage_file_close(f);
    storage_file_free(f);
    text[n] = '\0';
    obd_swap_parse(text, &app->swap);
}

/* --- Shared list helpers --- */

/* Detail textbox builder (defined in part 2, used by the list and
 * health views). */
void obd_show_diag_detail(ObdApp* app, int id);

/* ON items of READ/HEALTH/STATUS/INFO kind, in table order. */
static int obd_on_list(ObdApp* app, int* ids, int max) {
    int n = 0;
    for(int i = 0; i < OBD_DIAG_COUNT && n < max; i++) {
        if(!obd_diag_is_on(app->diag_mask, i)) continue;
        ObdDiagKind k = OBD_DIAG_ITEMS[i].kind;
        if(k == OBD_DIAG_READ || k == OBD_DIAG_HEALTH || k == OBD_DIAG_STATUS ||
           k == OBD_DIAG_INFO) {
            ids[n++] = i;
        }
    }
    return n;
}

static int obd_health_list(ObdApp* app, int* ids, int max) {
    int n = 0;
    for(int i = 0; i < OBD_DIAG_COUNT && n < max; i++) {
        if(!obd_diag_is_on(app->diag_mask, i)) continue;
        if(OBD_DIAG_ITEMS[i].kind == OBD_DIAG_HEALTH) ids[n++] = i;
    }
    return n;
}

/* Stuck check: a sensor that never moves while the engine runs.
 * Only O2 / MAP / MAF are judged (they must move when running). */
static bool obd_item_stuck(ObdApp* app, int id) {
    if(id != OBD_D_O2_B1S1 && id != OBD_D_O2_B1S2 && id != OBD_D_O2_B2S1 && id != OBD_D_O2_B2S2 &&
       id != OBD_D_MAP && id != OBD_D_MAF)
        return false;
    if(app->diag_samples[id] < 30) return false;
    if(app->rpm < 500) return false;
    return app->diag_min[id] == app->diag_max[id];
}

/* GOOD/BAD/UNKNOWN for a HEALTH item right now (1/-1/0). */
static int obd_health_now(ObdApp* app, int id) {
    const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
    bool dtc = false;
    /* Any DTC in the three lists that maps to this sensor. */
    for(int k = 0; k < app->dtc_count && !dtc; k++)
        if(obd_dtc_sensor(app->dtc_codes[k]) == id) dtc = true;
    for(int k = 0; k < app->dtc_pend_count && !dtc; k++)
        if(obd_dtc_sensor(app->dtc_pend[k]) == id) dtc = true;
    for(int k = 0; k < app->dtc_perm_count && !dtc; k++)
        if(obd_dtc_sensor(app->dtc_perm[k]) == id) dtc = true;
    int h =
        obd_sensor_health(it, app->diag_val[id], app->diag_sup[id], app->diag_has[id], dtc, false);
    if(h == 1 && obd_item_stuck(app, id)) return -1;
    return h;
}

/* Live value + unit into buf, or "NO DATA". */
static void obd_diag_value_str(ObdApp* app, int id, char* buf, size_t size) {
    const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
    if(it->kind == OBD_DIAG_INFO) {
        if(id == OBD_D_INJECTOR) {
            snprintf(buf, size, "NO DATA");
        } else {
            snprintf(buf, size, "NO DATA");
        }
        return;
    }
    if(!app->diag_has[id]) {
        snprintf(buf, size, "NO DATA");
        return;
    }
    if(it->kind == OBD_DIAG_STATUS) {
        switch(id) {
        case OBD_D_FUEL_SYS:
            snprintf(buf, size, "%s", obd_fuel_sys_label((uint8_t)app->diag_val[id]));
            return;
        case OBD_D_FUEL_TYPE:
            snprintf(buf, size, "%s", obd_fuel_type_label((uint8_t)app->diag_val[id]));
            return;
        case OBD_D_OBD_STD:
            snprintf(buf, size, "%s", obd_std_label((uint8_t)app->diag_val[id]));
            return;
        case OBD_D_FREEZE_DTC: {
            char code[6];
            obd_dtc_from_bytes(
                (uint8_t)(app->diag_val[id] >> 8),
                (uint8_t)(app->diag_val[id] & 0xFF),
                code,
                sizeof(code));
            snprintf(buf, size, "%s", code);
            return;
        }
        default:
            break;
        }
    }
    char val[20];
    /* Temperature / speed honour the display units. */
    int32_t v = app->diag_val[id];
    if(id == OBD_D_COOLANT || id == OBD_D_IAT || id == OBD_D_OIL_TEMP || id == OBD_D_AMB_TEMP ||
       id == OBD_D_CAT1 || id == OBD_D_CAT2) {
        if(app->temp_f) {
            int c10 = (id == OBD_D_CAT1 || id == OBD_D_CAT2) ? (int)v : (int)v * 10;
            int f10 = (c10 * 9) / 5 + 320;
            snprintf(val, sizeof(val), "%d.%d", f10 / 10, f10 % 10 < 0 ? -f10 % 10 : f10 % 10);
            snprintf(buf, size, "%s F", val);
            return;
        }
    }
    if(id == OBD_D_SPEED && app->units_mph) {
        snprintf(buf, size, "%d mph", obd_kmh_to_mph((int)v));
        return;
    }
    if(!obd_diag_format(it, v, val, sizeof(val))) {
        snprintf(buf, size, "---");
        return;
    }
    if(it->unit[0] != '\0')
        snprintf(buf, size, "%s %s", val, it->unit);
    else
        snprintf(buf, size, "%s", val);
}

/* --- Diagnostics list view (ON items, live values + bars) --- */

typedef struct {
    int ids[OBD_DIAG_COUNT];
    int count;
    int scroll;
    int32_t vals[OBD_DIAG_COUNT];
    bool has[OBD_DIAG_COUNT];
    bool warn[OBD_DIAG_COUNT];
    int health[OBD_DIAG_COUNT];
    bool demo;
    uint32_t tick;
} ObdDiagListModel;

static void obd_push_diag_list_model(ObdApp* app) {
    with_view_model(
        app->diag_view,
        ObdDiagListModel * model,
        {
            model->count = obd_on_list(app, model->ids, OBD_DIAG_COUNT);
            model->scroll = app->diag_scroll;
            model->demo = app->demo;
            model->tick = app->tick;
            for(int i = 0; i < model->count; i++) {
                int id = model->ids[i];
                model->vals[i] = app->diag_val[id];
                model->has[i] = app->diag_has[id];
                model->warn[i] = app->diag_has[id] &&
                                 obd_diag_warn(&OBD_DIAG_ITEMS[id], app->diag_val[id]);
                model->health[i] =
                    (OBD_DIAG_ITEMS[id].kind == OBD_DIAG_HEALTH) ? obd_health_now(app, id) : 0;
            }
        },
        true);
}

static void obd_diag_list_draw(Canvas* canvas, void* context) {
    ObdDiagListModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[48];
    snprintf(buf, sizeof(buf), "DIAGNOSTICS %s %d on", m->demo ? "DEMO" : "LIVE", m->count);
    canvas_draw_str(canvas, 2, 9, buf);
    if(m->count == 0) {
        canvas_draw_str(canvas, 2, 22, "Nothing turned ON.");
        canvas_draw_str(canvas, 2, 32, "Use Diag ON/OFF in the");
        canvas_draw_str(canvas, 2, 42, "OBD menu to enable items.");
        return;
    }
    int vis = m->count - m->scroll;
    if(vis > 4) vis = 4;
    for(int r = 0; r < vis; r++) {
        int idx = m->scroll + r;
        int id = m->ids[idx];
        const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
        int y = 20 + r * 12;
        /* Name. */
        canvas_draw_str(canvas, 2, y, it->name);
        /* Value, right aligned. */
        char val[24];
        if(it->kind == OBD_DIAG_INFO) {
            snprintf(val, sizeof(val), "NO DATA");
        } else if(!m->has[idx]) {
            snprintf(val, sizeof(val), "NO DATA");
        } else if(it->kind == OBD_DIAG_STATUS) {
            if(id == OBD_D_FUEL_SYS)
                snprintf(val, sizeof(val), "%s", obd_fuel_sys_label((uint8_t)m->vals[idx]));
            else if(id == OBD_D_FUEL_TYPE)
                snprintf(val, sizeof(val), "%s", obd_fuel_type_label((uint8_t)m->vals[idx]));
            else if(id == OBD_D_OBD_STD)
                snprintf(val, sizeof(val), "%s", obd_std_label((uint8_t)m->vals[idx]));
            else
                snprintf(val, sizeof(val), "%d", (int)m->vals[idx]);
        } else {
            char v2[16];
            if(!obd_diag_format(it, m->vals[idx], v2, sizeof(v2))) v2[0] = '\0';
            if(it->unit[0] != '\0')
                snprintf(val, sizeof(val), "%s %s", v2, it->unit);
            else
                snprintf(val, sizeof(val), "%s", v2);
        }
        int vw = (int)strlen(val) * 6;
        canvas_draw_str(canvas, 126 - vw, y, val);
        /* Bar under the row (READ/HEALTH only). */
        if((it->kind == OBD_DIAG_READ || it->kind == OBD_DIAG_HEALTH) && m->has[idx]) {
            canvas_draw_frame(canvas, 2, y + 2, 124, 3);
            uint8_t f = obd_bar((int)m->vals[idx], (int)it->bar_min, (int)it->bar_max, 122);
            if(f > 0) canvas_draw_box(canvas, 3, y + 3, f, 1);
        }
        /* WARN flash on the right of the name row. */
        if(m->warn[idx] && ((m->tick / 10) % 2 == 0)) {
            canvas_draw_str(canvas, 100, y, "!");
        }
    }
    snprintf(buf, sizeof(buf), "%d/%d  OK=detail", m->scroll + 1, m->count);
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool obd_diag_list_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    int ids[OBD_DIAG_COUNT];
    int count = obd_on_list(app, ids, OBD_DIAG_COUNT);
    if(count == 0) return false;
    if(event->key == InputKeyUp) {
        if(app->diag_scroll > 0) app->diag_scroll--;
        obd_push_diag_list_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->diag_scroll < count - 1) app->diag_scroll++;
        obd_push_diag_list_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        app->diag_detail_id = ids[app->diag_scroll];
        obd_show_diag_detail(app, app->diag_detail_id);
        return true;
    }
    return false;
}

static void obd_diag_list_enter(void* context) {
    ObdApp* app = context;
    obd_push_diag_list_model(app);
}

static uint32_t obd_diag_list_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* --- Diagnostics ON/OFF settings view --- */

typedef struct {
    uint8_t mask[OBD_DIAG_MASK_BYTES];
    int scroll;
    bool demo;
} ObdDiagSetModel;

static void obd_push_diagset_model(ObdApp* app) {
    with_view_model(
        app->diagset_view,
        ObdDiagSetModel * model,
        {
            memcpy(model->mask, app->diag_mask, OBD_DIAG_MASK_BYTES);
            model->scroll = app->diagset_scroll;
            model->demo = app->demo;
        },
        true);
}

static void obd_diagset_draw(Canvas* canvas, void* context) {
    ObdDiagSetModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[48];
    int on = obd_diag_on_count(m->mask);
    snprintf(buf, sizeof(buf), "DIAG ON/OFF  %d on", on);
    canvas_draw_str(canvas, 2, 9, buf);
    int total = OBD_DIAG_COUNT + 2; /* All ON / All OFF rows first */
    int vis = total - m->scroll;
    if(vis > 5) vis = 5;
    for(int r = 0; r < vis; r++) {
        int row = m->scroll + r;
        int y = 20 + r * 9;
        if(row == 0) {
            canvas_draw_str(canvas, 2, y, "All ON");
        } else if(row == 1) {
            canvas_draw_str(canvas, 2, y, "All OFF");
        } else {
            int id = row - 2;
            bool is_on = obd_diag_is_on(m->mask, id);
            snprintf(buf, sizeof(buf), "[%c] %s", is_on ? 'x' : ' ', OBD_DIAG_ITEMS[id].name);
            canvas_draw_str(canvas, 2, y, buf);
        }
    }
    canvas_draw_str(canvas, 2, 64, "OK=toggle  Back=done");
}

static bool obd_diagset_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    int total = OBD_DIAG_COUNT + 2;
    if(event->key == InputKeyUp) {
        if(app->diagset_scroll > 0) app->diagset_scroll--;
        obd_push_diagset_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->diagset_scroll < total - 1) app->diagset_scroll++;
        obd_push_diagset_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        int row = app->diagset_scroll;
        if(row == 0) {
            obd_diag_all(app->diag_mask, true);
        } else if(row == 1) {
            obd_diag_all(app->diag_mask, false);
        } else {
            int id = row - 2;
            obd_diag_set(app->diag_mask, id, !obd_diag_is_on(app->diag_mask, id));
        }
        obd_diag_save(app);
        obd_push_diagset_model(app);
        return true;
    }
    return false;
}

static void obd_diagset_enter(void* context) {
    ObdApp* app = context;
    obd_push_diagset_model(app);
}

static uint32_t obd_diagset_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* --- Sensor Health view --- */

typedef struct {
    int ids[OBD_DIAG_COUNT];
    int count;
    int scroll;
    int health[OBD_DIAG_COUNT];
    int32_t vals[OBD_DIAG_COUNT];
    bool has[OBD_DIAG_COUNT];
    bool demo;
    uint32_t tick;
} ObdHealthModel;

static void obd_push_health_model(ObdApp* app) {
    with_view_model(
        app->health_view,
        ObdHealthModel * model,
        {
            model->count = obd_health_list(app, model->ids, OBD_DIAG_COUNT);
            model->scroll = app->health_scroll;
            model->demo = app->demo;
            model->tick = app->tick;
            for(int i = 0; i < model->count; i++) {
                int id = model->ids[i];
                model->health[i] = obd_health_now(app, id);
                model->vals[i] = app->diag_val[id];
                model->has[i] = app->diag_has[id];
            }
        },
        true);
}

/* Draw a checkmark (GOOD), an X (BAD), or "?" (UNKNOWN) at x,y. */
static void obd_health_icon(Canvas* canvas, int x, int y, int h) {
    if(h == 1) {
        canvas_draw_line(canvas, x, y + 3, x + 3, y + 6);
        canvas_draw_line(canvas, x + 3, y + 6, x + 8, y);
    } else if(h == -1) {
        canvas_draw_line(canvas, x, y, x + 7, y + 7);
        canvas_draw_line(canvas, x + 7, y, x, y + 7);
    } else {
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str(canvas, x + 2, y + 7, "?");
    }
}

static void obd_health_draw(Canvas* canvas, void* context) {
    ObdHealthModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[48];
    snprintf(buf, sizeof(buf), "SENSOR HEALTH %s", m->demo ? "DEMO" : "LIVE");
    canvas_draw_str(canvas, 2, 9, buf);
    if(m->count == 0) {
        canvas_draw_str(canvas, 2, 22, "No health sensors ON.");
        canvas_draw_str(canvas, 2, 32, "Use Diag ON/OFF in the");
        canvas_draw_str(canvas, 2, 42, "OBD menu to enable them.");
        return;
    }
    int vis = m->count - m->scroll;
    if(vis > 4) vis = 4;
    for(int r = 0; r < vis; r++) {
        int idx = m->scroll + r;
        int id = m->ids[idx];
        const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
        int y = 20 + r * 12;
        int h = m->health[idx];
        /* BAD flashes: invert the row every other half second. */
        if(h == -1 && ((m->tick / 10) % 2 == 0)) {
            canvas_draw_box(canvas, 0, y - 8, 128, 11);
            canvas_set_color(canvas, ColorWhite);
            obd_health_icon(canvas, 3, y - 6, h);
            canvas_draw_str(canvas, 14, y, it->name);
            canvas_set_color(canvas, ColorBlack);
        } else {
            obd_health_icon(canvas, 3, y - 6, h);
            canvas_draw_str(canvas, 14, y, it->name);
        }
        char val[20];
        if(!m->has[idx]) {
            snprintf(val, sizeof(val), "UNKNOWN");
        } else {
            char v2[16];
            if(!obd_diag_format(it, m->vals[idx], v2, sizeof(v2))) v2[0] = '\0';
            if(it->unit[0] != '\0')
                snprintf(val, sizeof(val), "%s %s", v2, it->unit);
            else
                snprintf(val, sizeof(val), "%s", v2);
        }
        int vw = (int)strlen(val) * 6;
        canvas_draw_str(canvas, 126 - vw, y, val);
    }
    snprintf(buf, sizeof(buf), "%d/%d  OK=detail", m->scroll + 1, m->count);
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool obd_health_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    int ids[OBD_DIAG_COUNT];
    int count = obd_health_list(app, ids, OBD_DIAG_COUNT);
    if(count == 0) return false;
    if(event->key == InputKeyUp) {
        if(app->health_scroll > 0) app->health_scroll--;
        obd_push_health_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->health_scroll < count - 1) app->health_scroll++;
        obd_push_health_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        app->diag_detail_id = ids[app->health_scroll];
        obd_show_diag_detail(app, app->diag_detail_id);
        return true;
    }
    return false;
}

static void obd_health_enter(void* context) {
    ObdApp* app = context;
    obd_push_health_model(app);
}

static uint32_t obd_health_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* --- Misfire view --- */

typedef struct {
    uint16_t counts[OBD_MISFIRE_MAX_CYL];
    bool has;
    bool demo;
    uint32_t tick;
} ObdMisfireModel;

static void obd_push_misfire_model(ObdApp* app) {
    with_view_model(
        app->misfire_view,
        ObdMisfireModel * model,
        {
            for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++)
                model->counts[i] = app->misfire[i];
            model->has = app->has_misfire;
            model->demo = app->demo;
            model->tick = app->tick;
        },
        true);
}

static void obd_misfire_draw(Canvas* canvas, void* context) {
    ObdMisfireModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[48];
    snprintf(buf, sizeof(buf), "MISFIRE %s", m->demo ? "DEMO" : "LIVE");
    canvas_draw_str(canvas, 2, 9, buf);
    if(!m->has) {
        canvas_draw_str(canvas, 2, 22, "NO DATA — vehicle does");
        canvas_draw_str(canvas, 2, 32, "not support Mode 06");
        canvas_draw_str(canvas, 2, 42, "misfire (or not read");
        canvas_draw_str(canvas, 2, 52, "yet). OK to re-read.");
        return;
    }
    int total = 0, worst = -1, worst_v = 0;
    for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++) {
        total += m->counts[i];
        if(m->counts[i] > worst_v) {
            worst_v = m->counts[i];
            worst = i;
        }
    }
    for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++) {
        int col = i % 4, row = i / 4;
        int x = 2 + col * 32, y = 14 + row * 22;
        bool bad = m->counts[i] > 0;
        bool flash = bad && i == worst && ((m->tick / 10) % 2 == 0);
        if(flash) {
            /* Flashing off-phase: hollow frame, so the worst
             * cylinder alternates filled/hollow. */
            canvas_draw_frame(canvas, x, y, 30, 20);
        } else if(bad) {
            canvas_draw_box(canvas, x, y, 30, 20);
            canvas_set_color(canvas, ColorWhite);
        } else {
            canvas_draw_frame(canvas, x, y, 30, 20);
        }
        snprintf(buf, sizeof(buf), "C%d", i + 1);
        canvas_draw_str(canvas, x + 3, y + 9, buf);
        snprintf(buf, sizeof(buf), "%d", m->counts[i]);
        canvas_draw_str(canvas, x + 3, y + 18, buf);
        canvas_set_color(canvas, ColorBlack);
    }
    snprintf(buf, sizeof(buf), "Total %d  Worst C%d (%d)", total, worst + 1, worst_v);
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool obd_misfire_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        if(app->demo) {
            obd_demo_misfire(app->misfire);
            app->has_misfire = true;
        } else {
            obd_queue_misfire_read(app);
        }
        obd_push_misfire_model(app);
        return true;
    }
    return false;
}

static void obd_misfire_enter(void* context) {
    ObdApp* app = context;
    if(app->demo) {
        obd_demo_misfire(app->misfire);
        app->has_misfire = true;
    } else if(!app->has_misfire) {
        obd_queue_misfire_read(app);
    }
    obd_push_misfire_model(app);
}

static uint32_t obd_misfire_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* --- Mode 06 view --- */

typedef struct {
    ObdMode06Rec recs[24];
    int count;
    int scroll;
    bool demo;
} ObdM06Model;

static void obd_push_m06_model(ObdApp* app) {
    with_view_model(
        app->m06_view,
        ObdM06Model * model,
        {
            model->count = app->m06_count;
            for(int i = 0; i < app->m06_count && i < 24; i++)
                model->recs[i] = app->m06_recs[i];
            model->scroll = app->m06_scroll;
            model->demo = app->demo;
        },
        true);
}

static void obd_m06_draw(Canvas* canvas, void* context) {
    ObdM06Model* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    snprintf(buf, sizeof(buf), "MODE 06 TESTS %s", m->demo ? "DEMO" : "LIVE");
    canvas_draw_str(canvas, 2, 9, buf);
    if(m->count == 0) {
        canvas_draw_str(canvas, 2, 22, "No test results yet.");
        canvas_draw_str(canvas, 2, 32, "OK to read Mode 06.");
        canvas_draw_str(canvas, 2, 42, "Unsupported cars show");
        canvas_draw_str(canvas, 2, 52, "NO DATA, not fake data.");
        return;
    }
    int vis = m->count - m->scroll;
    if(vis > 4) vis = 4;
    for(int r = 0; r < vis; r++) {
        const ObdMode06Rec* rec = &m->recs[m->scroll + r];
        bool pass = obd_mode06_pass(rec);
        snprintf(
            buf,
            sizeof(buf),
            "%02X %02X %5d %d-%d %s",
            rec->mid,
            rec->tid,
            rec->value,
            rec->min_v,
            rec->max_v,
            pass ? "PASS" : "FAIL");
        canvas_draw_str(canvas, 2, 20 + r * 11, buf);
    }
    snprintf(buf, sizeof(buf), "%d/%d  OK=re-read", m->scroll + 1, m->count);
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool obd_m06_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp) {
        if(app->m06_scroll > 0) app->m06_scroll--;
        obd_push_m06_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->m06_scroll < app->m06_count - 1) app->m06_scroll++;
        obd_push_m06_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        if(app->demo) {
            /* Demo: two records — one misfire pass, one fail. */
            app->m06_recs[0] = (ObdMode06Rec){0xA2, 0x0C, 0x24, 7, 0, 255};
            app->m06_recs[1] = (ObdMode06Rec){0x21, 0xA9, 0x01, 900, 0, 500};
            app->m06_count = 2;
            app->has_m06 = true;
        } else {
            obd_queue_mode06_read_all(app);
        }
        obd_push_m06_model(app);
        return true;
    }
    return false;
}

static void obd_m06_enter(void* context) {
    ObdApp* app = context;
    if(app->demo && app->m06_count == 0) {
        app->m06_recs[0] = (ObdMode06Rec){0xA2, 0x0C, 0x24, 7, 0, 255};
        app->m06_recs[1] = (ObdMode06Rec){0x21, 0xA9, 0x01, 900, 0, 500};
        app->m06_count = 2;
        app->has_m06 = true;
    } else if(!app->demo && !app->has_m06) {
        obd_queue_mode06_read_all(app);
    }
    obd_push_m06_model(app);
}

static uint32_t obd_m06_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* --- Readiness view --- */

typedef struct {
    ObdMonitor monitors[OBD_MONITOR_COUNT];
    bool has;
    bool mil_on;
    int mil_dtcs;
    bool is_ci;
    int scroll;
    bool demo;
} ObdReadyModel;

static void obd_push_readiness_model(ObdApp* app) {
    with_view_model(
        app->readiness_view,
        ObdReadyModel * model,
        {
            for(int i = 0; i < OBD_MONITOR_COUNT; i++)
                model->monitors[i] = app->monitors[i];
            model->has = app->has_monitors;
            model->mil_on = app->mil_on;
            model->mil_dtcs = app->mil_dtcs;
            model->is_ci = app->is_ci;
            model->scroll = app->readiness_scroll;
            model->demo = app->demo;
        },
        true);
}

static void obd_readiness_draw(Canvas* canvas, void* context) {
    ObdReadyModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[48];
    snprintf(
        buf,
        sizeof(buf),
        "READINESS %s  MIL %s %d",
        m->demo ? "DEMO" : "LIVE",
        m->mil_on ? "ON" : "OFF",
        m->mil_dtcs);
    canvas_draw_str(canvas, 2, 9, buf);
    if(!m->has) {
        canvas_draw_str(canvas, 2, 22, "No readiness data yet.");
        canvas_draw_str(canvas, 2, 32, "Polling PID 01 — wait");
        canvas_draw_str(canvas, 2, 42, "a few seconds, or open");
        canvas_draw_str(canvas, 2, 52, "in Demo Mode.");
        return;
    }
    int vis = OBD_MONITOR_COUNT - m->scroll;
    if(vis > 4) vis = 4;
    for(int r = 0; r < vis; r++) {
        const ObdMonitor* mon = &m->monitors[m->scroll + r];
        const char* state = !mon->supported ? "N/A" : (mon->ready ? "READY" : "NOT READY");
        canvas_draw_str(canvas, 2, 20 + r * 11, mon->name);
        int vw = (int)strlen(state) * 6;
        canvas_draw_str(canvas, 126 - vw, 20 + r * 11, state);
    }
    snprintf(buf, sizeof(buf), "%d/%d", m->scroll + 1, OBD_MONITOR_COUNT);
    canvas_draw_str(canvas, 2, 64, buf);
}

static bool obd_readiness_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp) {
        if(app->readiness_scroll > 0) app->readiness_scroll--;
        obd_push_readiness_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->readiness_scroll < OBD_MONITOR_COUNT - 1) app->readiness_scroll++;
        obd_push_readiness_model(app);
        return true;
    }
    return false;
}

static void obd_readiness_enter(void* context) {
    ObdApp* app = context;
    if(app->demo && !app->has_monitors) {
        obd_demo_readiness(app->monitors);
        app->mil_on = true;
        app->mil_dtcs = 2;
        app->has_monitors = true;
    }
    obd_push_readiness_model(app);
}

static uint32_t obd_readiness_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* --- Odometer view --- */

typedef struct {
    bool has_odo;
    int32_t odo_mi_x10;
    bool has_swap;
    char date[12];
    int32_t chassis_install;
    int32_t engine_start;
    int32_t engine_mi;
    bool demo;
    int sel; /* 0 Edit Swap, 1 Sale Sheet, 2 Cluster Check */
} ObdOdoModel;

static void obd_push_odo_model(ObdApp* app) {
    with_view_model(
        app->odo_view,
        ObdOdoModel * model,
        {
            model->has_odo = app->has_odo;
            model->odo_mi_x10 = app->has_odo ? obd_km_x10_to_miles_x10(app->odo_tenths_km) : 0;
            model->has_swap = app->swap.set;
            snprintf(model->date, sizeof(model->date), "%s", app->swap.date);
            model->chassis_install = app->swap.chassis_install_mi;
            model->engine_start = app->swap.engine_start_mi;
            model->engine_mi = app->has_odo && app->swap.set ?
                                   obd_swap_engine_miles(
                                       (int32_t)(model->odo_mi_x10 / 10),
                                       app->swap.chassis_install_mi,
                                       app->swap.engine_start_mi) :
                                   -1;
            model->demo = app->demo;
            model->sel = app->odo_sel;
        },
        true);
}

static void obd_odo_draw(Canvas* canvas, void* context) {
    ObdOdoModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[48];
    snprintf(buf, sizeof(buf), "ODOMETER %s", m->demo ? "DEMO" : "LIVE");
    canvas_draw_str(canvas, 2, 9, buf);
    if(m->has_odo) {
        snprintf(
            buf,
            sizeof(buf),
            "CHASSIS %d.%d mi",
            (int)(m->odo_mi_x10 / 10),
            (int)(m->odo_mi_x10 % 10));
    } else {
        snprintf(buf, sizeof(buf), "CHASSIS NO DATA");
    }
    canvas_draw_str(canvas, 2, 19, buf);
    if(m->engine_mi >= 0) {
        snprintf(buf, sizeof(buf), "ENGINE  %d mi since swap", (int)m->engine_mi);
    } else if(m->has_swap) {
        snprintf(buf, sizeof(buf), "ENGINE  (no chassis read)");
    } else {
        snprintf(buf, sizeof(buf), "ENGINE  no swap recorded");
    }
    canvas_draw_str(canvas, 2, 28, buf);
    /* Action rows. */
    const char* actions[3] = {"Edit Swap", "Sale Sheet", "Cluster Check"};
    for(int i = 0; i < 3; i++) {
        int y = 38 + i * 9;
        if(i == m->sel) canvas_draw_str(canvas, 2, y, ">");
        canvas_draw_str(canvas, 10, y, actions[i]);
    }
    canvas_draw_str(canvas, 2, 64, "Chassis = true mileage");
}

static void obd_show_text(ObdApp* app, const char* text) {
    snprintf(app->info_text, sizeof(app->info_text), "%s", text);
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->info_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewInfo);
}

/* Cluster-correction note, or NULL when there is no correction to
 * record. The note is generated ONLY from the verified true
 * mileage — never an arbitrary number, never the engine mileage. */
static bool obd_cluster_note_build(
    bool has_true,
    int32_t true_mi,
    int32_t cluster_reads_mi,
    const char* date,
    char* out,
    size_t size) {
    if(!obd_cluster_correct_allowed(has_true, true_mi)) return false;
    if(cluster_reads_mi > 0 && cluster_reads_mi == true_mi) return false; /* already right */
    if(cluster_reads_mi > 0) {
        int n = snprintf(
            out,
            size,
            "CLUSTER CORRECTION RECORD\n"
            "Cluster replaced %s.\n"
            "Cluster reads %d mi (wrong).\n"
            "True chassis mileage verified\n"
            "from the car itself (Mode 01\n"
            "PID A6, PCM): %d mi.\n"
            "Correction must be done with\n"
            "the dealer/manufacturer tool\n"
            "using this number. This app\n"
            "does NOT write the cluster.\n"
            "Reason: cluster replacement.\n",
            date != NULL ? date : "unknown",
            (int)cluster_reads_mi,
            (int)true_mi);
        return n > 0 && n < (int)size;
    }
    int n = snprintf(
        out,
        size,
        "CLUSTER CORRECTION RECORD\n"
        "Cluster reading not entered.\n"
        "True chassis mileage verified\n"
        "from the car itself (Mode 01\n"
        "PID A6, PCM): %d mi.\n"
        "Correction must be done with\n"
        "the dealer/manufacturer tool\n"
        "using this number. This app\n"
        "does NOT write the cluster.\n"
        "Reason: cluster replacement.\n",
        (int)true_mi);
    return n > 0 && n < (int)size;
}

static void obd_show_sale_sheet(ObdApp* app) {
    int32_t chassis_mi =
        app->has_odo ? (int32_t)(obd_km_x10_to_miles_x10(app->odo_tenths_km) / 10) : -1;
    int32_t engine_mi =
        (app->has_odo && app->swap.set) ?
            obd_swap_engine_miles(
                chassis_mi, app->swap.chassis_install_mi, app->swap.engine_start_mi) :
            -1;
    char note[512];
    bool has_note = obd_cluster_note_build(
        app->has_odo, chassis_mi, app->swap.cluster_reads_mi, app->swap.date, note, sizeof(note));
    char sheet[1024];
    if(!obd_sale_sheet_build(
           app->vin,
           chassis_mi,
           engine_mi,
           app->swap.set ? app->swap.date : NULL,
           app->swap.engine_start_mi,
           has_note ? note : NULL,
           sheet,
           sizeof(sheet))) {
        snprintf(sheet, sizeof(sheet), "Sale Sheet too large to build.");
    }
    /* Save to SD so he can show a buyer. */
    if(app->storage != NULL) {
        storage_simply_mkdir(app->storage, OBD_LOG_DIR);
        File* f = storage_file_alloc(app->storage);
        if(storage_file_open(f, OBD_SALE_PATH, FSAM_WRITE, FSOM_OPEN_ALWAYS)) {
            storage_file_write(f, sheet, strlen(sheet));
            storage_file_close(f);
        }
        storage_file_free(f);
    }
    obd_show_text(app, sheet);
}

static void obd_show_cluster_check(ObdApp* app) {
    char buf[768];
    if(app->demo) {
        snprintf(
            buf,
            sizeof(buf),
            "CLUSTER CHECK (DEMO)\n"
            "Cluster reads 0 mi.\n"
            "True chassis mileage\n"
            "verified from the car:\n"
            "142,500 mi.\n"
            "Correction must be done\n"
            "with the dealer tool\n"
            "using that number.\n"
            "This app does NOT write\n"
            "the cluster.\n");
        obd_show_text(app, buf);
        return;
    }
    int32_t chassis_mi =
        app->has_odo ? (int32_t)(obd_km_x10_to_miles_x10(app->odo_tenths_km) / 10) : -1;
    if(!app->has_odo) {
        /* Try to read the true mileage first. */
        obd_queue_job(app, ObdJobOdo, 0);
        snprintf(
            buf,
            sizeof(buf),
            "Reading true chassis\nmileage (Mode 01 PID\nA6)... open Cluster\nCheck again in a few\nseconds.\n");
        obd_show_text(app, buf);
        return;
    }
    char note[512];
    if(obd_cluster_note_build(
           true, chassis_mi, app->swap.cluster_reads_mi, app->swap.date, note, sizeof(note))) {
        /* Log the correction record: date, true mileage, source
         * module (PCM via PID A6), reason. */
        if(app->storage != NULL) {
            storage_simply_mkdir(app->storage, OBD_LOG_DIR);
            DateTime dt;
            furi_hal_rtc_get_datetime(&dt);
            char line[256];
            snprintf(
                line,
                sizeof(line),
                "%02u-%02u %02u:%02u true=%d mi source=PCM PID A6 reason=cluster replacement\n",
                dt.month,
                dt.day,
                dt.hour,
                dt.minute,
                (int)chassis_mi);
            File* f = storage_file_alloc(app->storage);
            if(storage_file_open(f, OBD_CLUSTER_LOG_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
                storage_file_write(f, line, strlen(line));
                storage_file_close(f);
            }
            storage_file_free(f);
        }
        obd_show_text(app, note);
        return;
    }
    if(app->swap.cluster_reads_mi > 0 && app->swap.cluster_reads_mi == chassis_mi) {
        snprintf(
            buf,
            sizeof(buf),
            "Cluster already reads the\ntrue chassis mileage:\n%d mi. Nothing to\ncorrect.\n",
            (int)chassis_mi);
        obd_show_text(app, buf);
        return;
    }
    snprintf(
        buf,
        sizeof(buf),
        "Cannot verify true mileage\n— use dealer tool with\nproof.\n\nThe car did not answer\nMode 01 PID A6, so there\nis no verified true number\nto correct the cluster to.\n");
    obd_show_text(app, buf);
}

static bool obd_odo_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyUp) {
        if(app->odo_sel > 0) app->odo_sel--;
        obd_push_odo_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->odo_sel < 2) app->odo_sel++;
        obd_push_odo_model(app);
        return true;
    }
    if(event->key == InputKeyOk) {
        if(app->odo_sel == 0) {
            view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewOdoEdit);
        } else if(app->odo_sel == 1) {
            obd_show_sale_sheet(app);
        } else {
            obd_show_cluster_check(app);
        }
        return true;
    }
    return false;
}

static void obd_odo_enter(void* context) {
    ObdApp* app = context;
    if(app->demo) {
        app->odo_tenths_km = 2293315; /* 142,500 mi */
        app->has_odo = true;
        app->odo_supported = true;
    } else if(!app->has_odo) {
        obd_queue_job(app, ObdJobOdo, 0);
    }
    obd_push_odo_model(app);
}

static uint32_t obd_odo_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

/* --- Odometer swap editor (digit editor, no TextInput needed) --- */

typedef struct {
    char date[12];
    int32_t chassis;
    int32_t engine;
    int32_t cluster;
    int field; /* 0 DATE, 1 CHASSIS, 2 ENGINE, 3 CLUSTER, 4 SAVE */
    int digit;
    bool editing;
    bool saved;
} ObdOdoEditModel;

static int obd_digit_change(int32_t value, int pos, int n_digits, int delta) {
    int32_t pow10 = 1;
    for(int i = 0; i < n_digits - 1 - pos; i++)
        pow10 *= 10;
    int32_t d = (value / pow10) % 10;
    d = (d + delta + 10) % 10;
    return (int)(value - ((value / pow10) % 10) * pow10 + d * pow10);
}

static void obd_push_odo_edit_model(ObdApp* app) {
    with_view_model(
        app->odo_edit_view,
        ObdOdoEditModel * model,
        {
            snprintf(model->date, sizeof(model->date), "%s", app->odo_edit_date);
            model->chassis = app->odo_edit_chassis;
            model->engine = app->odo_edit_engine;
            model->cluster = app->odo_edit_cluster;
            model->field = app->odo_edit_field;
            model->digit = app->odo_edit_digit;
            model->editing = app->odo_editing;
            model->saved = app->odo_edit_saved;
        },
        true);
}

static void obd_odo_edit_draw(Canvas* canvas, void* context) {
    ObdOdoEditModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[48];
    canvas_draw_str(canvas, 2, 9, "SWAP RECORD");
    /* Date row: digit cursor under the edited digit. */
    snprintf(buf, sizeof(buf), "%sDATE %s", m->field == 0 ? ">" : " ", m->date);
    canvas_draw_str(canvas, 2, 20, buf);
    if(m->field == 0 && m->editing) {
        int pos = m->digit < 4 ? m->digit : (m->digit < 6 ? m->digit + 1 : m->digit + 2);
        /* ">DATE " is 6 chars, so the date starts at x = 2 + 6*6. */
        canvas_draw_str(canvas, 2 + 6 * 6 + pos * 6, 28, "^");
    }
    snprintf(buf, sizeof(buf), "%sCHASSIS %06d mi", m->field == 1 ? ">" : " ", (int)m->chassis);
    canvas_draw_str(canvas, 2, 31, buf);
    snprintf(buf, sizeof(buf), "%sENGINE  %06d mi", m->field == 2 ? ">" : " ", (int)m->engine);
    canvas_draw_str(canvas, 2, 42, buf);
    snprintf(buf, sizeof(buf), "%sCLUSTER %06d mi", m->field == 3 ? ">" : " ", (int)m->cluster);
    canvas_draw_str(canvas, 2, 53, buf);
    if(m->saved) {
        canvas_draw_str(canvas, 2, 64, "Saved to SD");
    } else {
        snprintf(buf, sizeof(buf), "%sSAVE", m->field == 4 ? ">" : " ");
        canvas_draw_str(canvas, 2, 64, buf);
    }
}

static bool obd_odo_edit_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        if(app->odo_edit_field == 4) {
            /* SAVE: write the swap record to SD. */
            snprintf(app->swap.date, sizeof(app->swap.date), "%s", app->odo_edit_date);
            app->swap.chassis_install_mi = app->odo_edit_chassis;
            app->swap.engine_start_mi = app->odo_edit_engine;
            app->swap.cluster_reads_mi = app->odo_edit_cluster;
            app->swap.set = true;
            obd_swap_save(app);
            app->odo_edit_saved = true;
            obd_push_odo_edit_model(app);
            return true;
        }
        app->odo_editing = !app->odo_editing;
        if(!app->odo_editing) app->odo_edit_digit = 0;
        obd_push_odo_edit_model(app);
        return true;
    }
    if(app->odo_editing) {
        if(event->key == InputKeyUp || event->key == InputKeyDown) {
            int delta = (event->key == InputKeyUp) ? 1 : -1;
            if(app->odo_edit_field == 0) {
                /* Date digit: map digit 0..7 onto YYYY-MM-DD. */
                int idx = app->odo_edit_digit < 4 ?
                              app->odo_edit_digit :
                              (app->odo_edit_digit < 6 ? app->odo_edit_digit + 1 :
                                                         app->odo_edit_digit + 2);
                int d = app->odo_edit_date[idx] - '0';
                d = (d + delta + 10) % 10;
                app->odo_edit_date[idx] = (char)('0' + d);
            } else if(app->odo_edit_field == 1) {
                app->odo_edit_chassis =
                    obd_digit_change(app->odo_edit_chassis, app->odo_edit_digit, 6, delta);
            } else if(app->odo_edit_field == 2) {
                app->odo_edit_engine =
                    obd_digit_change(app->odo_edit_engine, app->odo_edit_digit, 6, delta);
            } else {
                app->odo_edit_cluster =
                    obd_digit_change(app->odo_edit_cluster, app->odo_edit_digit, 6, delta);
            }
            obd_push_odo_edit_model(app);
            return true;
        }
        if(event->key == InputKeyLeft) {
            if(app->odo_edit_digit > 0) app->odo_edit_digit--;
            obd_push_odo_edit_model(app);
            return true;
        }
        if(event->key == InputKeyRight) {
            int max_d = (app->odo_edit_field == 0) ? 7 : 5;
            if(app->odo_edit_digit < max_d) app->odo_edit_digit++;
            obd_push_odo_edit_model(app);
            return true;
        }
        return false;
    }
    if(event->key == InputKeyUp) {
        if(app->odo_edit_field > 0) app->odo_edit_field--;
        obd_push_odo_edit_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->odo_edit_field < 4) app->odo_edit_field++;
        obd_push_odo_edit_model(app);
        return true;
    }
    return false;
}

static void obd_odo_edit_enter(void* context) {
    ObdApp* app = context;
    snprintf(app->odo_edit_date, sizeof(app->odo_edit_date), "%s", app->swap.date);
    app->odo_edit_chassis = app->swap.chassis_install_mi;
    app->odo_edit_engine = app->swap.engine_start_mi;
    app->odo_edit_cluster = app->swap.cluster_reads_mi;
    app->odo_edit_field = 0;
    app->odo_edit_digit = 0;
    app->odo_editing = false;
    app->odo_edit_saved = false;
    obd_push_odo_edit_model(app);
}

static uint32_t obd_odo_edit_previous(void* context) {
    (void)context;
    return ObdViewOdo;
}

/* --- Clear Codes view --- */

typedef struct {
    ObdClearState state;
    bool demo;
    char result[64];
} ObdClearModel;

static void obd_push_clear_model(ObdApp* app) {
    with_view_model(
        app->clear_view,
        ObdClearModel * model,
        {
            model->state = app->clear_state;
            model->demo = app->demo;
            snprintf(model->result, sizeof(model->result), "%s", app->clear_result);
        },
        true);
}

static void obd_clear_draw(Canvas* canvas, void* context) {
    ObdClearModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 9, "CLEAR CODES");
    if(m->state == ObdClearDone) {
        canvas_draw_str(canvas, 2, 22, m->result);
        canvas_draw_str(canvas, 2, 32, "Monitors reset to");
        canvas_draw_str(canvas, 2, 42, "NOT READY. Drive cycle");
        canvas_draw_str(canvas, 2, 52, "needed to re-run them.");
        canvas_draw_str(canvas, 2, 64, "Back=done");
        return;
    }
    if(m->state == ObdClearFailed) {
        canvas_draw_str(canvas, 2, 22, m->result);
        canvas_draw_str(canvas, 2, 32, "Codes still present.");
        canvas_draw_str(canvas, 2, 42, "Try again or check the");
        canvas_draw_str(canvas, 2, 52, "link.");
        canvas_draw_str(canvas, 2, 64, "Back=done");
        return;
    }
    if(m->state == ObdClearSent) {
        canvas_draw_str(canvas, 2, 22, "Sending Mode 04...");
        canvas_draw_str(canvas, 2, 32, "Waiting for the car.");
        return;
    }
    canvas_draw_str(canvas, 2, 20, "Erases confirmed + pending");
    canvas_draw_str(canvas, 2, 30, "DTCs, freeze frame, and");
    canvas_draw_str(canvas, 2, 40, "resets readiness monitors");
    canvas_draw_str(canvas, 2, 50, "to NOT READY.");
    if(m->state == ObdClearArmed) {
        canvas_draw_str(canvas, 2, 64, "ARMED: OK=send  Back=no");
    } else {
        canvas_draw_str(canvas, 2, 64, "OK=arm  Back=cancel");
    }
}

static bool obd_clear_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        if(app->clear_state == ObdClearIdle || app->clear_state == ObdClearArmed) {
            app->clear_state = obd_clear_next(app->clear_state, 0);
            if(app->clear_state == ObdClearSent) {
                /* Snapshot the codes present before clearing. */
                app->clear_before[0] = '\0';
                size_t cb_len = 0;
                for(int i = 0; i < app->dtc_count; i++) {
                    const char* part = app->dtc_codes[i];
                    size_t room = sizeof(app->clear_before) - cb_len - 1;
                    if(i > 0 && room > 0) {
                        app->clear_before[cb_len++] = ',';
                        room--;
                    }
                    size_t plen = strlen(part);
                    if(plen > room) plen = room;
                    memcpy(app->clear_before + cb_len, part, plen);
                    cb_len += plen;
                    app->clear_before[cb_len] = '\0';
                }
                if(app->demo) {
                    /* Simulated clear: codes to 0, monitors NOT READY. */
                    app->dtc_count = app->dtc_pend_count = app->dtc_perm_count = 0;
                    for(int i = 0; i < OBD_MONITOR_COUNT; i++)
                        if(app->monitors[i].supported) app->monitors[i].ready = false;
                    app->clear_state = obd_clear_next(app->clear_state, 2);
                    snprintf(
                        app->clear_result, sizeof(app->clear_result), "Codes cleared — 0 codes");
                    obd_log_clear(app, true);
                } else {
                    obd_queue_job(app, ObdJobClear, 0);
                }
            }
            obd_push_clear_model(app);
            return true;
        }
        return false;
    }
    return false;
}

static void obd_clear_enter(void* context) {
    ObdApp* app = context;
    app->clear_state = ObdClearIdle;
    app->clear_result[0] = '\0';
    obd_push_clear_model(app);
}

static uint32_t obd_clear_previous(void* context) {
    ObdApp* app = context;
    if(app->clear_state == ObdClearArmed) {
        app->clear_state = ObdClearIdle;
        obd_push_clear_model(app);
        return ObdViewClear; /* stay, now disarmed */
    }
    return ObdViewDtcMenu;
}

/* --- Custom PID view --- */

typedef struct {
    bool enabled;
    int mode; /* 1 or 0x22 */
    int pid; /* 1 byte (Mode 01) or 2 bytes (Mode 22 DID) */
    int formula;
    int field; /* 0 MODE, 1 PID, 2 FORMULA, 3 SAVE, 4 CLEAR */
    bool editing;
    int digit;
    bool saved;
} ObdCustomModel;

static void obd_push_custom_model(ObdApp* app) {
    with_view_model(
        app->custom_view,
        ObdCustomModel * model,
        {
            model->enabled = app->custom.enabled;
            model->mode = app->custom.mode;
            model->pid = app->custom.pid;
            model->formula = app->custom.formula;
            model->field = app->custom_field;
            model->editing = app->custom_editing;
            model->digit = app->custom_digit;
            model->saved = app->custom_saved;
        },
        true);
}

static const char* obd_custom_formula_label(int f) {
    static const char* labels[8] = {
        "A",
        "A-40",
        "A*100/255",
        "(A*256+B)/100",
        "(256A+B)/4",
        "A*3",
        "A*0.005",
        "256A+B",
    };
    if(f < 0 || f > 7) return "?";
    return labels[f];
}

static void obd_custom_draw(Canvas* canvas, void* context) {
    ObdCustomModel* m = context;
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
    char buf[64];
    snprintf(buf, sizeof(buf), "CUSTOM PID %s", m->enabled ? "ON" : "OFF");
    canvas_draw_str(canvas, 2, 9, buf);
    snprintf(buf, sizeof(buf), "%sMODE %02X", m->field == 0 ? ">" : " ", m->mode);
    canvas_draw_str(canvas, 2, 20, buf);
    if(m->mode == 1)
        snprintf(buf, sizeof(buf), "%sPID  %02X", m->field == 1 ? ">" : " ", m->pid & 0xFF);
    else
        snprintf(buf, sizeof(buf), "%sDID  %04X", m->field == 1 ? ">" : " ", m->pid & 0xFFFF);
    canvas_draw_str(canvas, 2, 31, buf);
    if(m->field == 1 && m->editing) {
        int n = (m->mode == 1) ? 2 : 4;
        int x = 2 + 5 * 6 + (n - 1 - m->digit) * 6;
        canvas_draw_str(canvas, x, 39, "^");
    }
    snprintf(
        buf,
        sizeof(buf),
        "%sFORM %s",
        m->field == 2 ? ">" : " ",
        obd_custom_formula_label(m->formula));
    canvas_draw_str(canvas, 2, 42, buf);
    snprintf(buf, sizeof(buf), "%sSAVE", m->field == 3 ? ">" : " ");
    canvas_draw_str(canvas, 2, 53, buf);
    snprintf(buf, sizeof(buf), "%sCLEAR (disable)", m->field == 4 ? ">" : " ");
    canvas_draw_str(canvas, 2, 64, buf);
    if(m->saved) canvas_draw_str(canvas, 90, 53, "Saved");
}

static bool obd_custom_input(InputEvent* event, void* context) {
    ObdApp* app = context;
    bool press = (event->type == InputTypeShort || event->type == InputTypeRepeat);
    if(!press) return false;
    if(event->key == InputKeyOk) {
        if(app->custom_field == 3) {
            /* SAVE: enable + persist. */
            app->custom.enabled = true;
            app->custom_saved = true;
            obd_diag_save(app);
            obd_push_custom_model(app);
            return true;
        }
        if(app->custom_field == 4) {
            app->custom.enabled = false;
            app->custom_saved = true;
            obd_diag_save(app);
            obd_push_custom_model(app);
            return true;
        }
        app->custom_editing = !app->custom_editing;
        if(!app->custom_editing) app->custom_digit = 0;
        obd_push_custom_model(app);
        return true;
    }
    if(app->custom_editing) {
        if(event->key == InputKeyUp || event->key == InputKeyDown) {
            int delta = (event->key == InputKeyUp) ? 1 : -1;
            if(app->custom_field == 0) {
                app->custom.mode = (app->custom.mode == 1) ? 0x22 : 1;
            } else if(app->custom_field == 1) {
                int n = (app->custom.mode == 1) ? 2 : 4;
                int shift = (n - 1 - app->custom_digit) * 4;
                int nib = ((app->custom.pid >> shift) & 0xF) + delta;
                nib = (nib + 16) % 16;
                app->custom.pid = (app->custom.pid & ~(0xF << shift)) | (nib << shift);
            } else if(app->custom_field == 2) {
                app->custom.formula = (app->custom.formula + delta + 8) % 8;
            }
            obd_push_custom_model(app);
            return true;
        }
        if(event->key == InputKeyLeft || event->key == InputKeyRight) {
            if(app->custom_field == 1) {
                int n = (app->custom.mode == 1) ? 2 : 4;
                if(event->key == InputKeyLeft && app->custom_digit > 0) app->custom_digit--;
                if(event->key == InputKeyRight && app->custom_digit < n - 1) app->custom_digit++;
                obd_push_custom_model(app);
                return true;
            }
        }
        return false;
    }
    if(event->key == InputKeyUp) {
        if(app->custom_field > 0) app->custom_field--;
        obd_push_custom_model(app);
        return true;
    }
    if(event->key == InputKeyDown) {
        if(app->custom_field < 4) app->custom_field++;
        obd_push_custom_model(app);
        return true;
    }
    return false;
}

static void obd_custom_enter(void* context) {
    ObdApp* app = context;
    app->custom_field = 0;
    app->custom_digit = 0;
    app->custom_editing = false;
    app->custom_saved = false;
    obd_push_custom_model(app);
}

static uint32_t obd_custom_previous(void* context) {
    (void)context;
    return ObdViewDiagList;
}

/* --- Detail textbox (diag list / health rows) --- */

void obd_show_diag_detail(ObdApp* app, int id) {
    const ObdDiagItem* it = &OBD_DIAG_ITEMS[id];
    char* p = app->info_text;
    size_t left = sizeof(app->info_text);
    int n = snprintf(p, left, "%s\n\n", it->name);
    p += n;
    left -= (size_t)n;
    char val[32];
    obd_diag_value_str(app, id, val, sizeof(val));
    n = snprintf(p, left, "Live: %s\n", val);
    p += n;
    left -= (size_t)n;
    if(app->diag_has[id]) {
        char mn[16], mx[16];
        if(obd_diag_format(it, app->diag_min[id], mn, sizeof(mn)) &&
           obd_diag_format(it, app->diag_max[id], mx, sizeof(mx))) {
            n = snprintf(p, left, "Min %s  Max %s %s\n", mn, mx, it->unit);
            p += n;
            left -= (size_t)n;
        }
    }
    n = snprintf(p, left, "Range: %d to %d %s\n", (int)it->bar_min, (int)it->bar_max, it->unit);
    p += n;
    left -= (size_t)n;
    if(it->kind == OBD_DIAG_HEALTH) {
        int h = obd_health_now(app, id);
        n = snprintf(p, left, "Health: %s\n", h == 1 ? "GOOD" : (h == -1 ? "BAD" : "UNKNOWN"));
        p += n;
        left -= (size_t)n;
    }
    if(id == OBD_D_INJECTOR) {
        n = snprintf(
            p,
            left,
            "No standard Mode 01 PID\nfor injector pulse width.\nUse a custom PID (Mode\n22) if your car supports\none.\n");
        p += n;
        left -= (size_t)n;
    }
    if(id == OBD_D_OIL_PRESS) {
        n = snprintf(
            p,
            left,
            "No standard Mode 01 PID\nfor oil pressure (oil\ntemp is 0x5C). Use the\nCustom PID slot (Mode 22)\nfor a make-specific one.\n");
        p += n;
        left -= (size_t)n;
    }
    /* Related DTCs from all three lists. */
    bool any = false;
    for(int k = 0; k < app->dtc_count; k++)
        if(obd_dtc_sensor(app->dtc_codes[k]) == id) {
            if(!any) {
                n = snprintf(p, left, "Related DTCs:\n");
                p += n;
                left -= (size_t)n;
                any = true;
            }
            n = snprintf(p, left, "%s\n", app->dtc_codes[k]);
            p += n;
            left -= (size_t)n;
        }
    for(int k = 0; k < app->dtc_pend_count; k++)
        if(obd_dtc_sensor(app->dtc_pend[k]) == id) {
            if(!any) {
                n = snprintf(p, left, "Related DTCs:\n");
                p += n;
                left -= (size_t)n;
                any = true;
            }
            n = snprintf(p, left, "%s (pending)\n", app->dtc_pend[k]);
            p += n;
            left -= (size_t)n;
        }
    for(int k = 0; k < app->dtc_perm_count; k++)
        if(obd_dtc_sensor(app->dtc_perm[k]) == id) {
            if(!any) {
                n = snprintf(p, left, "Related DTCs:\n");
                p += n;
                left -= (size_t)n;
                any = true;
            }
            n = snprintf(p, left, "%s (permanent)\n", app->dtc_perm[k]);
            p += n;
            left -= (size_t)n;
        }
    if(!any) {
        snprintf(p, left, "No related DTCs.\n");
    }
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->info_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewInfo);
}

/* --- Vehicle Info (Mode 09) --- */

static void obd_show_vehicle(ObdApp* app) {
    char* p = app->info_text;
    size_t left = sizeof(app->info_text);
    int n = snprintf(p, left, "VEHICLE INFO\n\n");
    p += n;
    left -= (size_t)n;
    if(app->has_vin) {
        n = snprintf(p, left, "VIN: %s\n\n", app->vin);
    } else {
        n = snprintf(p, left, "VIN: NO DATA\n\n");
    }
    p += n;
    left -= (size_t)n;
    if(app->has_calid) {
        n = snprintf(p, left, "Cal ID: %s\n\n", app->calid);
    } else {
        n = snprintf(p, left, "Cal ID: NO DATA\n\n");
    }
    p += n;
    left -= (size_t)n;
    if(app->has_cvn) {
        n = snprintf(p, left, "CVN: %s\n\n", app->cvn);
    } else {
        n = snprintf(p, left, "CVN: NO DATA\n\n");
    }
    p += n;
    left -= (size_t)n;
    if(app->has_ecu) {
        n = snprintf(p, left, "ECU: %s\n", app->ecu_name);
    } else {
        n = snprintf(p, left, "ECU: NO DATA\n");
    }
    p += n;
    left -= (size_t)n;
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->info_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewInfo);
}

/* --- Master push (called from obd_push_model on every timer tick) --- */

static void obd_push_diag_models(ObdApp* app) {
    obd_push_diag_list_model(app);
    obd_push_diagset_model(app);
    obd_push_health_model(app);
    obd_push_misfire_model(app);
    obd_push_m06_model(app);
    obd_push_readiness_model(app);
    obd_push_odo_model(app);
    obd_push_odo_edit_model(app);
    obd_push_clear_model(app);
    obd_push_custom_model(app);
}

/* Settings + menu + about                                             */
/* ------------------------------------------------------------------ */

static void obd_refresh_settings_labels(ObdApp* app) {
    char label[48];
    snprintf(label, sizeof(label), "Units: %s", app->units_mph ? "MPH" : "KM/H");
    submenu_change_item_label(app->settings_submenu, ObdSetUnits, label);
    snprintf(label, sizeof(label), "Temp: %s", app->temp_f ? "Fahrenheit" : "Celsius");
    submenu_change_item_label(app->settings_submenu, ObdSetTemp, label);
    snprintf(label, sizeof(label), "Redline: %d RPM", app->redline);
    submenu_change_item_label(app->settings_submenu, ObdSetRedline, label);
    snprintf(label, sizeof(label), "Beep: %s", app->muted ? "OFF" : "ON");
    submenu_change_item_label(app->settings_submenu, ObdSetBeep, label);
    snprintf(label, sizeof(label), "Baud: %lu", obd_bauds[app->baud_idx]);
    submenu_change_item_label(app->settings_submenu, ObdSetBaud, label);
}

static void obd_settings_callback(void* context, uint32_t index) {
    ObdApp* app = context;
    switch(index) {
    case ObdSetUnits:
        app->units_mph = !app->units_mph;
        break;
    case ObdSetTemp:
        app->temp_f = !app->temp_f;
        break;
    case ObdSetRedline: {
        int cur = 0;
        for(int i = 0; i < 4; i++)
            if(obd_redlines[i] == app->redline) cur = i;
        app->redline = obd_redlines[(cur + 1) % 4];
        break;
    }
    case ObdSetBeep:
        app->muted = !app->muted;
        break;
    case ObdSetBaud:
        app->baud_idx = (app->baud_idx + 1) % 3;
        break;
    case ObdSetBack:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewMenu);
        return;
    default:
        break;
    }
    obd_refresh_settings_labels(app);
}

static uint32_t obd_settings_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

static const char* obd_about_text = "OBD Gauges v1.0\n"
                                    "Made by UR2EZ\n"
                                    "\n"
                                    "LIVE DIAGNOSTICS\n"
                                    "81 toggleable items: every\n"
                                    "standard Mode 01 PID we\n"
                                    "could verify (RPM, speed,\n"
                                    "coolant, load, throttle,\n"
                                    "trims, O2, MAP, MAF, EGR,\n"
                                    "fuel pressure/level, baro,\n"
                                    "catalyst temp, oil temp,\n"
                                    "fuel rate, etc.), readiness\n"
                                    "monitors, fuel system,\n"
                                    "Sensor Health, misfire,\n"
                                    "Mode 06, Mode 09 VIN.\n"
                                    "Diag ON/OFF in the menu:\n"
                                    "ON = polled + shown, OFF\n"
                                    "= not polled, not shown.\n"
                                    "Saved to SD immediately.\n"
                                    "\n"
                                    "GOOD/BAD RULES\n"
                                    "GOOD = value in range +\n"
                                    "no DTC for that sensor +\n"
                                    "Mode 06 pass. BAD = out\n"
                                    "of range / stuck / no\n"
                                    "signal / DTC present /\n"
                                    "Mode 06 fail. UNKNOWN =\n"
                                    "car does not support it.\n"
                                    "Never GOOD or BAD on NO\n"
                                    "DATA. WARN: coolant\n"
                                    ">230F, trim > +/-10%.\n"
                                    "\n"
                                    "INJECTOR + OIL PRESSURE\n"
                                    "No standard Mode 01 PID\n"
                                    "for injector pulse width\n"
                                    "or for oil pressure (oil\n"
                                    "temp is 0x5C). Both show\n"
                                    "NO DATA unless the car\n"
                                    "supports them via Mode 22\n"
                                    "/ custom PID. The Custom\n"
                                    "PID slot takes Mode + PID\n"
                                    "+ formula (A/B).\n"
                                    "\n"
                                    "MISFIRE + DTC\n"
                                    "Mode 06 misfire counts per\n"
                                    "cylinder (Cyl 1-8), total,\n"
                                    "worst cylinder flashes.\n"
                                    "DTC: Mode 03 confirmed,\n"
                                    "Mode 07 pending, Mode 0A\n"
                                    "permanent - three lists,\n"
                                    "tap a code for meaning +\n"
                                    "system + causes (120\n"
                                    "embedded codes).\n"
                                    "\n"
                                    "CLEAR CODES (Mode 04)\n"
                                    "DTC menu > Clear Codes.\n"
                                    "Two confirms: OK arms,\n"
                                    "OK sends. Erases DTCs +\n"
                                    "freeze frame, resets\n"
                                    "readiness to NOT READY -\n"
                                    "a drive cycle is needed\n"
                                    "to re-run monitors.\n"
                                    "Logged to SD (codes\n"
                                    "before clearing). Success\n"
                                    "is only shown if a\n"
                                    "re-read confirms 0 codes.\n"
                                    "\n"
                                    "ODOMETER + SALE SHEET\n"
                                    "Chassis odometer is read\n"
                                    "from the car (PID A6).\n"
                                    "Engine mileage since swap\n"
                                    "is tracked in the app.\n"
                                    "Chassis mileage is the\n"
                                    "vehicle's true mileage -\n"
                                    "it is NOT the engine\n"
                                    "mileage. Sale Sheet saves\n"
                                    "both to SD as a text file\n"
                                    "to show a buyer.\n"
                                    "Cluster correction: only\n"
                                    "to the TRUE chassis\n"
                                    "mileage verified from the\n"
                                    "car itself (PID A6), with\n"
                                    "a log entry. Never an\n"
                                    "arbitrary lower number,\n"
                                    "never the engine mileage.\n"
                                    "If true mileage cannot be\n"
                                    "verified, use the dealer\n"
                                    "tool with proof. Rolling\n"
                                    "an odometer back to\n"
                                    "deceive a buyer is federal\n"
                                    "odometer fraud - this app\n"
                                    "does not do it.\n"
                                    "\n"
                                    "SCREENS\n"
                                    "Gauges: p1 RPM dial +\n"
                                    "big numbers, p2 bars,\n"
                                    "p3 sparklines (last ~8s).\n"
                                    "Health: check = GOOD,\n"
                                    "X = BAD (flashes), ? =\n"
                                    "UNKNOWN. Misfire: boxes\n"
                                    "C1-C8, bad = filled.\n"
                                    "L/R flips gauge pages.\n"
                                    "Long OK resets min/max.\n"
                                    "\n"
                                    "WIRING\n"
                                    "Flipper GPIO 13 (TX) ->\n"
                                    "ELM327 RX, GPIO 14 (RX) ->\n"
                                    "ELM327 TX, GPIO 18 GND.\n"
                                    "Flipper UART is 3.3V - use\n"
                                    "a 3.3V TTL ELM327 module.\n"
                                    "Never feed 5V/12V into\n"
                                    "the GPIO pins.\n"
                                    "\n"
                                    "VEHICLES\n"
                                    "Needs CAN on OBD2 (US\n"
                                    "2006+). Anthony's 2003\n"
                                    "Dodge Ram is PCI/J1850\n"
                                    "VPW on pin 2 - NO CAN -\n"
                                    "so it shows NO DATA.\n"
                                    "That is the truck, not\n"
                                    "a bug.\n"
                                    "\n"
                                    "CAN COMMANDER\n"
                                    "Not integrated: it has its\n"
                                    "own app/firmware and no\n"
                                    "documented ELM327 UART\n"
                                    "protocol was found. ELM327\n"
                                    "UART is the transport.\n"
                                    "\n"
                                    "DTC DATABASE\n"
                                    "120 common codes embedded.\n"
                                    "Full 4,452-code DB is on\n"
                                    "the PC (dtc-database.json).\n"
                                    "A code outside the table\n"
                                    "still shows its number.\n"
                                    "\n"
                                    "CONTROLS\n"
                                    "Gauges: L/R page, OK hold,\n"
                                    "Long OK reset min/max.\n"
                                    "Warn: coolant >230F or\n"
                                    "RPM over redline - vibrate\n"
                                    " + beep (Beep in Settings).\n"
                                    "Demo Mode: simulated live\n"
                                    "values, no car needed.\n"
                                    "Log: /ext/apps_data/\n"
                                    "obd_gauges/log.csv\n"
                                    "Diag toggles: diag.txt\n"
                                    "Swap record: swap.txt\n"
                                    "Sale sheet: sale_sheet.txt\n"
                                    "Clear log: clear.log\n";

static void obd_show_about(ObdApp* app) {
    snprintf(app->info_text, sizeof(app->info_text), "%s", obd_about_text);
    text_box_reset(app->text_box);
    text_box_set_text(app->text_box, app->info_text);
    text_box_set_focus(app->text_box, TextBoxFocusStart);
    view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewInfo);
}

static uint32_t obd_info_previous(void* context) {
    (void)context;
    return ObdViewMenu;
}

static void obd_menu_callback(void* context, uint32_t index) {
    ObdApp* app = context;
    switch(index) {
    case ObdMenuLive:
        app->demo = false;
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewGauges);
        break;
    case ObdMenuDiag:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewDiagList);
        break;
    case ObdMenuHealth:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewHealth);
        break;
    case ObdMenuMisfire:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewMisfire);
        break;
    case ObdMenuDtc:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewDtcMenu);
        break;
    case ObdMenuReadiness:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewReadiness);
        break;
    case ObdMenuVehicle:
        if(app->demo) {
            snprintf(app->vin, sizeof(app->vin), "1HGCM82633A123456");
            snprintf(app->calid, sizeof(app->calid), "ABCD1234");
            snprintf(app->cvn, sizeof(app->cvn), "12AB34CD");
            snprintf(app->ecu_name, sizeof(app->ecu_name), "PCM (DEMO)");
            app->has_vin = app->has_calid = app->has_cvn = app->has_ecu = true;
        } else if(!app->has_vin || !app->has_calid || !app->has_cvn || !app->has_ecu) {
            obd_link_start(app);
            obd_queue_vehicle_read(app);
            furi_timer_start(app->timer, furi_ms_to_ticks(OBD_TIMER_MS));
        }
        obd_show_vehicle(app);
        break;
    case ObdMenuMode06:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewMode06);
        break;
    case ObdMenuOdo:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewOdo);
        break;
    case ObdMenuDiagSettings:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewDiagSettings);
        break;
    case ObdMenuCustom:
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewCustom);
        break;
    case ObdMenuDemo:
        app->demo = true;
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewGauges);
        break;
    case ObdMenuSettings:
        obd_refresh_settings_labels(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewSettings);
        break;
    case ObdMenuAbout:
        obd_show_about(app);
        break;
    case ObdMenuExit:
        view_dispatcher_stop(app->view_dispatcher);
        break;
    default:
        break;
    }
}

static bool obd_navigation_callback(void* context) {
    (void)context;
    /* Back from the menu exits the app. */
    return false;
}

/* ------------------------------------------------------------------ */
/* Alloc / free / entry                                                */
/* ------------------------------------------------------------------ */

static ObdApp* obd_app_alloc(HubState* hub) {
    ObdApp* app = malloc(sizeof(ObdApp));
    memset(app, 0, sizeof(ObdApp));
    app->hub = hub;
    app->units_mph = true;
    app->temp_f = true;
    app->redline = OBD_REDLINE_DEFAULT;
    app->muted = (hub != NULL) && hub->beep_muted;
    app->baud_idx = 0;
    app->link = ObdLinkOff;
    app->min_rpm = 99999;
    app->min_coolant_c = 999;
    app->max_coolant_c = -999;
    app->storage = furi_record_open(RECORD_STORAGE);
    obd_diag_load(app);
    obd_swap_load(app);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->gui = furi_record_open(RECORD_GUI);
    app->timer = furi_timer_alloc(obd_timer_callback, FuriTimerTypePeriodic, app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, obd_navigation_callback);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    submenu_set_header(app->submenu, "OBD Gauges v1.0");
    submenu_add_item(app->submenu, "Live Gauges", ObdMenuLive, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Diagnostics", ObdMenuDiag, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Sensor Health", ObdMenuHealth, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Misfire", ObdMenuMisfire, obd_menu_callback, app);
    submenu_add_item(app->submenu, "DTC Codes", ObdMenuDtc, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Readiness", ObdMenuReadiness, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Vehicle Info", ObdMenuVehicle, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Mode 06 Tests", ObdMenuMode06, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Odometer", ObdMenuOdo, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Diag ON/OFF", ObdMenuDiagSettings, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Custom PID", ObdMenuCustom, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Demo Mode", ObdMenuDemo, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Settings", ObdMenuSettings, obd_menu_callback, app);
    submenu_add_item(app->submenu, "About & Limits", ObdMenuAbout, obd_menu_callback, app);
    submenu_add_item(app->submenu, "Back to Hub", ObdMenuExit, obd_menu_callback, app);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewMenu, submenu_get_view(app->submenu));

    app->settings_submenu = submenu_alloc();
    submenu_set_header(app->settings_submenu, "Settings");
    submenu_add_item(app->settings_submenu, "Units: MPH", ObdSetUnits, obd_settings_callback, app);
    submenu_add_item(
        app->settings_submenu, "Temp: Fahrenheit", ObdSetTemp, obd_settings_callback, app);
    submenu_add_item(
        app->settings_submenu, "Redline: 6000 RPM", ObdSetRedline, obd_settings_callback, app);
    submenu_add_item(app->settings_submenu, "Beep: ON", ObdSetBeep, obd_settings_callback, app);
    submenu_add_item(app->settings_submenu, "Baud: 38400", ObdSetBaud, obd_settings_callback, app);
    submenu_add_item(app->settings_submenu, "Back", ObdSetBack, obd_settings_callback, app);
    view_dispatcher_add_view(
        app->view_dispatcher, ObdViewSettings, submenu_get_view(app->settings_submenu));
    view_set_previous_callback(submenu_get_view(app->settings_submenu), obd_settings_previous);

    app->dtc_submenu = submenu_alloc();
    submenu_set_header(app->dtc_submenu, "DTC Codes");
    submenu_add_item(app->dtc_submenu, "Reading codes...", 0, NULL, NULL);
    view_dispatcher_add_view(
        app->view_dispatcher, ObdViewDtcList, submenu_get_view(app->dtc_submenu));
    view_set_previous_callback(submenu_get_view(app->dtc_submenu), obd_dtc_list_previous);
    view_set_enter_callback(submenu_get_view(app->dtc_submenu), obd_dtc_enter);
    view_set_exit_callback(submenu_get_view(app->dtc_submenu), obd_dtc_exit);

    app->dtc_menu_submenu = submenu_alloc();
    submenu_set_header(app->dtc_menu_submenu, "DTC Codes");
    submenu_add_item(
        app->dtc_menu_submenu, "Confirmed (0)", ObdDtcMenuConf, obd_dtc_menu_callback, app);
    submenu_add_item(
        app->dtc_menu_submenu, "Pending (0)", ObdDtcMenuPend, obd_dtc_menu_callback, app);
    submenu_add_item(
        app->dtc_menu_submenu, "Permanent (0)", ObdDtcMenuPerm, obd_dtc_menu_callback, app);
    submenu_add_item(
        app->dtc_menu_submenu, "Read All Codes", ObdDtcMenuReadAll, obd_dtc_menu_callback, app);
    submenu_add_item(
        app->dtc_menu_submenu, "Clear Codes", ObdDtcMenuClear, obd_dtc_menu_callback, app);
    submenu_add_item(app->dtc_menu_submenu, "Back", ObdDtcMenuBack, obd_dtc_menu_callback, app);
    view_dispatcher_add_view(
        app->view_dispatcher, ObdViewDtcMenu, submenu_get_view(app->dtc_menu_submenu));
    view_set_previous_callback(submenu_get_view(app->dtc_menu_submenu), obd_dtc_menu_previous);
    view_set_enter_callback(submenu_get_view(app->dtc_menu_submenu), obd_dtc_menu_enter);

    /* Diagnostics views. */
    app->diag_view = view_alloc();
    view_set_context(app->diag_view, app);
    view_allocate_model(app->diag_view, ViewModelTypeLocking, sizeof(ObdDiagListModel));
    view_set_draw_callback(app->diag_view, obd_diag_list_draw);
    view_set_input_callback(app->diag_view, obd_diag_list_input);
    view_set_enter_callback(app->diag_view, obd_diag_list_enter);
    view_set_previous_callback(app->diag_view, obd_diag_list_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewDiagList, app->diag_view);

    app->diagset_view = view_alloc();
    view_set_context(app->diagset_view, app);
    view_allocate_model(app->diagset_view, ViewModelTypeLocking, sizeof(ObdDiagSetModel));
    view_set_draw_callback(app->diagset_view, obd_diagset_draw);
    view_set_input_callback(app->diagset_view, obd_diagset_input);
    view_set_enter_callback(app->diagset_view, obd_diagset_enter);
    view_set_previous_callback(app->diagset_view, obd_diagset_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewDiagSettings, app->diagset_view);

    app->health_view = view_alloc();
    view_set_context(app->health_view, app);
    view_allocate_model(app->health_view, ViewModelTypeLocking, sizeof(ObdHealthModel));
    view_set_draw_callback(app->health_view, obd_health_draw);
    view_set_input_callback(app->health_view, obd_health_input);
    view_set_enter_callback(app->health_view, obd_health_enter);
    view_set_previous_callback(app->health_view, obd_health_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewHealth, app->health_view);

    app->misfire_view = view_alloc();
    view_set_context(app->misfire_view, app);
    view_allocate_model(app->misfire_view, ViewModelTypeLocking, sizeof(ObdMisfireModel));
    view_set_draw_callback(app->misfire_view, obd_misfire_draw);
    view_set_input_callback(app->misfire_view, obd_misfire_input);
    view_set_enter_callback(app->misfire_view, obd_misfire_enter);
    view_set_previous_callback(app->misfire_view, obd_misfire_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewMisfire, app->misfire_view);

    app->m06_view = view_alloc();
    view_set_context(app->m06_view, app);
    view_allocate_model(app->m06_view, ViewModelTypeLocking, sizeof(ObdM06Model));
    view_set_draw_callback(app->m06_view, obd_m06_draw);
    view_set_input_callback(app->m06_view, obd_m06_input);
    view_set_enter_callback(app->m06_view, obd_m06_enter);
    view_set_previous_callback(app->m06_view, obd_m06_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewMode06, app->m06_view);

    app->readiness_view = view_alloc();
    view_set_context(app->readiness_view, app);
    view_allocate_model(app->readiness_view, ViewModelTypeLocking, sizeof(ObdReadyModel));
    view_set_draw_callback(app->readiness_view, obd_readiness_draw);
    view_set_input_callback(app->readiness_view, obd_readiness_input);
    view_set_enter_callback(app->readiness_view, obd_readiness_enter);
    view_set_previous_callback(app->readiness_view, obd_readiness_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewReadiness, app->readiness_view);

    app->odo_view = view_alloc();
    view_set_context(app->odo_view, app);
    view_allocate_model(app->odo_view, ViewModelTypeLocking, sizeof(ObdOdoModel));
    view_set_draw_callback(app->odo_view, obd_odo_draw);
    view_set_input_callback(app->odo_view, obd_odo_input);
    view_set_enter_callback(app->odo_view, obd_odo_enter);
    view_set_previous_callback(app->odo_view, obd_odo_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewOdo, app->odo_view);

    app->odo_edit_view = view_alloc();
    view_set_context(app->odo_edit_view, app);
    view_allocate_model(app->odo_edit_view, ViewModelTypeLocking, sizeof(ObdOdoEditModel));
    view_set_draw_callback(app->odo_edit_view, obd_odo_edit_draw);
    view_set_input_callback(app->odo_edit_view, obd_odo_edit_input);
    view_set_enter_callback(app->odo_edit_view, obd_odo_edit_enter);
    view_set_previous_callback(app->odo_edit_view, obd_odo_edit_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewOdoEdit, app->odo_edit_view);

    app->clear_view = view_alloc();
    view_set_context(app->clear_view, app);
    view_allocate_model(app->clear_view, ViewModelTypeLocking, sizeof(ObdClearModel));
    view_set_draw_callback(app->clear_view, obd_clear_draw);
    view_set_input_callback(app->clear_view, obd_clear_input);
    view_set_enter_callback(app->clear_view, obd_clear_enter);
    view_set_previous_callback(app->clear_view, obd_clear_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewClear, app->clear_view);

    app->custom_view = view_alloc();
    view_set_context(app->custom_view, app);
    view_allocate_model(app->custom_view, ViewModelTypeLocking, sizeof(ObdCustomModel));
    view_set_draw_callback(app->custom_view, obd_custom_draw);
    view_set_input_callback(app->custom_view, obd_custom_input);
    view_set_enter_callback(app->custom_view, obd_custom_enter);
    view_set_previous_callback(app->custom_view, obd_custom_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewCustom, app->custom_view);

    app->gauges_view = view_alloc();
    view_set_context(app->gauges_view, app);
    view_allocate_model(app->gauges_view, ViewModelTypeLocking, sizeof(ObdGaugeModel));
    view_set_draw_callback(app->gauges_view, obd_gauges_draw);
    view_set_input_callback(app->gauges_view, obd_gauges_input);
    view_set_enter_callback(app->gauges_view, obd_gauges_enter);
    view_set_exit_callback(app->gauges_view, obd_gauges_exit);
    view_set_previous_callback(app->gauges_view, obd_gauges_previous);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewGauges, app->gauges_view);

    app->text_box = text_box_alloc();
    text_box_set_font(app->text_box, TextBoxFontText);
    view_dispatcher_add_view(app->view_dispatcher, ObdViewInfo, text_box_get_view(app->text_box));
    view_set_previous_callback(text_box_get_view(app->text_box), obd_info_previous);

    view_dispatcher_switch_to_view(app->view_dispatcher, ObdViewMenu);
    return app;
}

static void obd_app_free(ObdApp* app) {
    furi_timer_stop(app->timer);
    /* Sync the global hub beep setting back before freeing. */
    if(app->hub != NULL) app->hub->beep_muted = app->muted;
    furi_timer_free(app->timer);
    obd_link_stop(app);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewMenu);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewSettings);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewDtcList);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewDtcMenu);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewDiagList);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewDiagSettings);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewHealth);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewMisfire);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewMode06);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewReadiness);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewOdo);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewOdoEdit);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewClear);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewCustom);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewGauges);
    view_dispatcher_remove_view(app->view_dispatcher, ObdViewInfo);
    view_dispatcher_free(app->view_dispatcher);
    submenu_free(app->submenu);
    submenu_free(app->settings_submenu);
    submenu_free(app->dtc_submenu);
    submenu_free(app->dtc_menu_submenu);
    view_free(app->diag_view);
    view_free(app->diagset_view);
    view_free(app->health_view);
    view_free(app->misfire_view);
    view_free(app->m06_view);
    view_free(app->readiness_view);
    view_free(app->odo_view);
    view_free(app->odo_edit_view);
    view_free(app->clear_view);
    view_free(app->custom_view);
    text_box_free(app->text_box);
    view_free(app->gauges_view);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_STORAGE);
    free(app);
}

int32_t obd_gauges_run(HubState* hub) {
    ObdApp* app = obd_app_alloc(hub);
    view_dispatcher_run(app->view_dispatcher);
    obd_app_free(app);
    return 0;
}
