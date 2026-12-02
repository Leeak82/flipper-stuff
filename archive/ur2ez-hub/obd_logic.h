/*
 * obd_logic.h — pure logic for OBD Gauges (no Flipper includes).
 *
 * Host-testable with plain gcc (see tests/test_obd.c). All OBD-II
 * Mode 01 formulas are SAE J1979. Temperatures in degC internally,
 * speeds in km/h internally; display conversion happens here too
 * so it is tested.
 *
 * DIAGNOSTICS MODEL: every toggleable diagnostics item is one row
 * of OBD_DIAG_ITEMS[], indexed by ObdDiagId. An item is one of:
 *   READ    — live value + unit + bar + min/max (+WARN when out
 *             of its plausible range)
 *   HEALTH  — GOOD / BAD / UNKNOWN + live value where available
 *   STATUS  — a decoded label (fuel system, fuel type, ...)
 *   INFO    — never a live value; shows NO DATA + why (injector
 *             pulse width, oil pressure: no standard Mode 01 PID)
 *   LIST    — a code/test list (DTCs, Mode 06, misfire)
 *   SCREEN  — a whole screen (Readiness, Vehicle Info, Health)
 * Values are stored as int32 in the item's documented scaled unit
 * (see the table: e.g. MAF in g/s x10, O2 in mV, lambda x1000,
 * timing in half-degrees). obd_diag_format() renders them.
 *
 * HONEST LIMITS:
 *  - Live gauges only work on vehicles with CAN on the OBD2 port
 *    (US 2006+, EU petrol 2001+ / diesel 2004+, roughly). Anthony's
 *    2003 Dodge Ram 1500 uses Chrysler PCI / J1850 VPW on pin 2 —
 *    no CAN on its OBD2 port — so ELM327 CAN PIDs get no answer
 *    on that truck. The app will show NO DATA on it, honestly.
 *  - The Rabbit-Labs CAN Commander has its own app/firmware and
 *    no documented UART ELM327 protocol was found in the workspace,
 *    so this app does NOT claim CAN Commander integration. Transport
 *    is the standard path: Flipper UART (GPIO) to a 3.3V TTL
 *    ELM327-compatible adapter, AT commands + Mode 01 PIDs.
 *  - Read-only except Mode 04 Clear Codes, which is a separate
 *    two-confirm flow: Mode 01 + Mode 03/07/0A reads, Mode 06
 *    test results, Mode 09 vehicle info. No other writes, no bus
 *    injection, no clearing except the explicit Clear Codes flow.
 *  - The embedded DTC table is 120 common codes (see obd_dtc.h),
 *    not the full 4,452-code database (839 KB JSON, too big for
 *    a .fap). A code outside the table still shows its number.
 *  - NO standard Mode 01 PID exists for injector pulse width or
 *    for oil PRESSURE (oil TEMP is 0x5C). Those rows show NO DATA
 *    unless the vehicle supports them via the Custom PID slot
 *    (Mode 22 / manufacturer-specific). Never a faked value.
 *  - Mode 06 on pre-CAN (J1850/VPW) vehicles uses a different
 *    TID/CID record layout (e.g. Ford TID $53 / CID per cylinder);
 *    this app decodes the CAN (ISO 15765-4) layout only: request
 *    06 <MID>, 9-byte records MID/TID/UASID/value/min/max.
 *  - Mode 09 (VIN etc.) is multi-frame ISO-TP; the ELM327
 *    reassembles multi-frame responses itself and prints the
 *    payload as one stream, so the parser reads the reassembled
 *    payload ("49 02 01 ..." + 17 VIN bytes). If the car answers
 *    nothing, NO DATA.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mode 01 PIDs polled, in round-robin order (fast set). */
#define OBD_PID_LOAD     0x04u
#define OBD_PID_COOLANT  0x05u
#define OBD_PID_RPM      0x0Cu
#define OBD_PID_SPEED    0x0Du
#define OBD_PID_IAT      0x0Fu
#define OBD_PID_THROTTLE 0x11u
#define OBD_PID_FUEL     0x2Fu
#define OBD_PID_COUNT    7u

/* Display gauge ranges. */
#define OBD_RPM_MAX       8000
#define OBD_SPEED_MAX_KMH 240
#define OBD_COOLANT_MIN_C (-40)
#define OBD_COOLANT_MAX_C 215

/* Warning thresholds (coolant in degF, as displayed in the US). */
#define OBD_COOLANT_WARN_F  230
#define OBD_REDLINE_DEFAULT 6000

/* ELM327 init sequence, sent one command per state-machine step. */
#define OBD_INIT_CMD_COUNT 7
extern const char* const OBD_INIT_CMDS[OBD_INIT_CMD_COUNT];

/* --- PID math (SAE J1979, all integer where the spec allows) --- */

/* RPM = ((A*256)+B)/4. A,B are the two data bytes. */
int obd_rpm(uint8_t a, uint8_t b);
/* Speed km/h = A. */
int obd_speed_kmh(uint8_t a);
/* Coolant / IAT / oil / ambient degC = A-40. */
int obd_temp_c(uint8_t a);
/* Load / throttle / fuel / EGR cmd / purge % = A*100/255. */
int obd_percent(uint8_t a);
/* Fuel trim % x10 = (A-128)*1000/128. */
int obd_trim_x10(uint8_t a);
/* Fuel pressure kPa = A*3. */
int obd_fuel_pressure_kpa(uint8_t a);
/* MAP / baro kPa = A. */
int obd_pressure_kpa(uint8_t a);
/* MAF g/s x10 = (256A+B)/10. */
int obd_maf_x10(uint8_t a, uint8_t b);
/* Timing advance half-degrees = A-128 (divide by 2 to display). */
int obd_timing_halfdeg(uint8_t a);
/* O2 voltage mV = A*5. */
int obd_o2_mv(uint8_t a);
/* Fuel rail pressure, relative to manifold, kPa = (256A+B)*79/1000. */
int obd_fuel_rail_rel_kpa(uint8_t a, uint8_t b);
/* Fuel rail pressure (direct / absolute) kPa = (256A+B)*10. */
int obd_fuel_rail_kpa(uint8_t a, uint8_t b);
/* Wideband lambda x1000 = (256A+B)*1000/32768. */
int obd_lambda_x1000(uint8_t a, uint8_t b);
/* Wideband O2 voltage mV = (256A+B)*1000/8192. */
int obd_wr_o2_mv(uint8_t a, uint8_t b);
/* Catalyst temp degC x10 = (256A+B)-400. */
int obd_cat_temp_x10(uint8_t a, uint8_t b);
/* Control module voltage mV = 256A+B. */
int obd_module_mv(uint8_t a, uint8_t b);
/* Absolute load % x10 = (256A+B)*1000/255. */
int obd_abs_load_x10(uint8_t a, uint8_t b);
/* Commanded equivalence ratio (lambda) x1000 = (256A+B)*1000/32768. */
int obd_eq_ratio_x1000(uint8_t a, uint8_t b);
/* Fuel injection timing deg x10 = (256A+B)*10/128 - 2100. */
int obd_inj_timing_x10(uint8_t a, uint8_t b);
/* Engine fuel rate L/h x10 = (256A+B)/2. */
int obd_fuel_rate_x10(uint8_t a, uint8_t b);
/* Evap system vapor pressure Pa = (int16)(256A+B)/4. */
int obd_evap_pa(uint8_t a, uint8_t b);
/* Absolute evap vapor pressure kPa x10 = (256A+B)/20. */
int obd_evap_abs_x10(uint8_t a, uint8_t b);
/* Max MAF g/s x10 = A*100. */
int obd_max_maf_x10(uint8_t a);
/* EGR error % x10 = (A-128)*1000/128. */
int obd_egr_err_x10(uint8_t a);

int obd_c_to_f(int c);
int obd_kmh_to_mph(int kmh);
int obd_mph_to_kmh(int mph);

/* Bar fill 0..width for value in [min,max]; clamps both ends. */
uint8_t obd_bar(int value, int min_v, int max_v, uint8_t width);

/* --- ELM327 response parsing --- */

/* Parse a Mode 01 response line, e.g. "41 0C 1A F8" (spaces and
 * optional ">" prompt tolerated, case-insensitive hex). Returns
 * true when the line is "41 <pid>" and fills a/b with the first
 * two data bytes (b = 0 when only one data byte present).
 * Also accepts a bare "41 0C 1A F8\r" with trailing junk. */
bool obd_parse_41(const char* resp, uint8_t pid, uint8_t* a, uint8_t* b);

/* Same, but returns up to 4 data bytes (for 2- and 4-byte PIDs
 * such as 0x24 wideband O2, 0x32 evap pressure, 0x01 status).
 * Fills n with the data byte count found (0..4). */
bool obd_parse_41x(const char* resp, uint8_t pid, uint8_t* d, int* n);

/* Parse a Mode 22 response, e.g. "62 F4 0A 12 34" (DID 0xF40A).
 * Fills up to 4 data bytes, n = count. */
bool obd_parse_62(const char* resp, uint16_t did, uint8_t* d, int* n);

/* Parse an ATRV response, e.g. "12.6V" or "12.6" or "ATRV\r12.6V\r>".
 * Returns true and fills volts_x10 (126 = 12.6 V). */
bool obd_parse_voltage(const char* resp, int* volts_x10);

/* True when the response contains "NO DATA", "UNABLE TO CONNECT",
 * "STOPPED", "?" or "ERROR" (ELM327 failure words). */
bool obd_resp_is_error(const char* resp);

/* --- Supported-PID / supported-MID bitmasks --- */

/* Supported PIDs live in sup[16]: bit for PID n is
 * sup[(n-1)/8] bit (7-((n-1)%8)), MSB-first, same layout as the
 * 0100/0120/0140/0160 replies. Covers PIDs 01-80. */
void obd_sup_set(uint8_t* sup, uint8_t pid);
bool obd_pid_supported(const uint8_t* sup, uint8_t pid);
/* Fold one "41 00/20/40/60 ..." reply (4 data bytes) into sup.
 * base = 0x00 for the 0100 reply, 0x20 for 0120, etc. */
bool obd_sup_fold_41(const char* resp, uint8_t base_pid, uint8_t* sup);

/* Supported Mode 06 MIDs live in msup[32]: bit for MID n is
 * msup[(n-1)/8] bit (7-((n-1)%8)). Covers MIDs 01-C0. */
void obd_msup_set(uint8_t* msup, uint8_t mid);
bool obd_mid_supported(const uint8_t* msup, uint8_t mid);
/* Fold one "46 00/20/..." reply (4 data bytes) into msup. */
bool obd_msup_fold_46(const char* resp, uint8_t base_mid, uint8_t* msup);

/* --- Mode 01 PID 0x01: monitor status / readiness --- */

/* One readiness monitor: supported? ready? (ready means the
 * completeness bit is 0). */
typedef struct {
    const char* name; /* short name, e.g. "Catalyst" */
    bool supported;
    bool ready; /* true = test complete */
} ObdMonitor;

#define OBD_MONITOR_COUNT 11
/* Spark-ignition monitor names, in PID 01 C/D bit order:
 * Catalyst, Heated Catalyst, Evap, Secondary Air, O2 Sensor,
 * O2 Heater, EGR/VVT, Misfire, Fuel System, Comprehensive,
 * A/C Refrigerant (last is N/A on most cars — bit unused). */
extern const char* const OBD_MONITOR_NAMES[OBD_MONITOR_COUNT];

/* Parse "41 01 A B C D". Fills mil_on, dtc_count, is_compression
 * (B3), and the 11 monitors (spark layout; for compression
 * ignition the C/D names are the diesel set — see
 * OBD_MONITOR_NAMES_CI). Returns false on a bad reply. */
bool obd_parse_monitor_status(
    const char* resp,
    bool* mil_on,
    int* dtc_count,
    bool* is_compression,
    ObdMonitor* monitors);
/* Diesel (compression-ignition) monitor names, same bit order. */
extern const char* const OBD_MONITOR_NAMES_CI[OBD_MONITOR_COUNT];

/* --- Mode 01 PID 0x03: fuel system status --- */

/* Byte A (bank 1) / B (bank 2): 1=OL temp, 2=CL, 4=OL load,
 * 8=OL fault, 16=CL fault. Returns a short label. */
const char* obd_fuel_sys_label(uint8_t v);
/* GOOD = closed loop (2), BAD = fault (8 or 16), else 0 (neutral:
 * open loop while warming up / under load is normal). */
int obd_fuel_sys_good_bad(uint8_t v); /* 1 good, -1 bad, 0 neutral */

/* --- Mode 01 PID 0x1C: OBD standards / 0x51 fuel type --- */
const char* obd_std_label(uint8_t v);
const char* obd_fuel_type_label(uint8_t v);

/* --- Mode 03 DTC decoding --- */

/* Decode one DTC from two bytes (SAE J2012): first byte bits
 * 7:6 = letter (00 P, 01 C, 10 B, 11 U), 5:4 = first digit,
 * 3:0 = second digit; second byte = third/fourth digits.
 * Writes a 6-char code ("P0300") + NUL into out (size >= 6). */
void obd_dtc_from_bytes(uint8_t a, uint8_t b, char* out, size_t out_size);

/* Parse a Mode 03/07/0A response, e.g. "43 02 03 00 01 71"
 * (2 codes). sid is the positive response SID (0x43, 0x47 or
 * 0x4A). Fills out_codes[][6] up to max_codes, returns the count.
 * "43 00" = 0 codes. Bytes 00 00 are skipped (padding). Returns 0
 * on a malformed / wrong-SID response. */
int obd_parse_mode_dtcs(const char* resp, uint8_t sid, char (*out_codes)[6], int max_codes);
/* Mode 03 wrapper (kept for the old call sites). */
int obd_parse_mode03(const char* resp, char (*out_codes)[6], int max_codes);

/* --- DTC lookup (embedded 120-code table, obd_dtc.h) --- */

typedef struct {
    const char* meaning;
    const char* system;
    const char* causes;
} ObdDtcInfo;

/* Binary search over the sorted embedded table. Returns true and
 * fills info when the code is in the table; false otherwise. */
bool obd_dtc_lookup(const char* code, ObdDtcInfo* info);

/* Which sensor a DTC most likely points at, for Sensor Health
 * "related DTC" display. Returns an ObdDiagId, or
 * OBD_DIAG_COUNT (none) when the code maps to no sensor. */
int obd_dtc_sensor(const char* code);

/* --- Mode 06: on-board monitoring test results (CAN layout) --- */

/* One 9-byte record: MID, TID, UASID, value, min, max (all
 * 16-bit big-endian). */
typedef struct {
    uint8_t mid;
    uint8_t tid;
    uint8_t uasid;
    uint16_t value;
    uint16_t min_v;
    uint16_t max_v;
} ObdMode06Rec;

/* Parse a "46 ..." response into records (up to max_recs).
 * Returns the record count, 0 on a bad response. Handles several
 * 9-byte records in one reply. */
int obd_parse_mode06(const char* resp, ObdMode06Rec* recs, int max_recs);

/* True when a Mode 06 record passes (min <= value <= max). */
bool obd_mode06_pass(const ObdMode06Rec* rec);

/* Misfire MIDs: A1 = general, A2-AD = cylinders 1-12.
 * Misfire TIDs: 0x0B = EWMA (last 10 cycles), 0x0C = this cycle.
 * UASID 0x24 = raw counts. */
#define OBD_M06_MID_MISFIRE_GEN  0xA1u
#define OBD_M06_MID_MISFIRE_CYL1 0xA2u
#define OBD_M06_TID_EWMA         0x0Bu
#define OBD_M06_TID_THIS_CYCLE   0x0Cu
#define OBD_M06_UASID_COUNTS     0x24u
#define OBD_MISFIRE_MAX_CYL      8

/* Extract per-cylinder misfire counts from parsed Mode 06
 * records. Fills counts[8] (cyl 1..8) from TID 0x0C (this cycle)
 * when present, else TID 0x0B (EWMA); returns the number of
 * cylinders with data, 0 when no misfire records were found.
 * Only UASID 0x24 (raw counts) records are used. */
int obd_misfire_counts(const ObdMode06Rec* recs, int nrecs, uint16_t* counts);

/* --- Mode 09: vehicle info (multi-frame ISO-TP) --- */

/* Parse a Mode 09 VIN reply ("49 02 01 ..." possibly split over
 * ISO-TP frames 10/21/22, PCI bytes skipped). Writes the 17-char
 * VIN + NUL into out (size >= 18). Returns true on success. */
bool obd_parse_vin(const char* resp, char* out, size_t out_size);
/* Parse a Mode 09 CALID reply ("49 04 01 ..." 16 ASCII chars). */
bool obd_parse_calid(const char* resp, char* out, size_t out_size);
/* Parse a Mode 09 CVN reply ("49 06 01 ..." 4 bytes -> 8 hex). */
bool obd_parse_cvn(const char* resp, char* out, size_t out_size);
/* Parse a Mode 09 ECU name reply ("49 0A 01 ..." 20 ASCII chars). */
bool obd_parse_ecu_name(const char* resp, char* out, size_t out_size);
/* Parse a "49 00 ..." supported-info-types reply into a 4-byte
 * bitmask (info type n in byte (n-1)/8, MSB-first). */
bool obd_parse_info_support(const char* resp, uint8_t* sup);
bool obd_info_supported(const uint8_t* sup, uint8_t info_type);

/* --- Mode 04: clear codes --- */

/* The Mode 04 command string. Response "44" = cleared. */
#define OBD_CLEAR_CMD "04"
/* True when a response is a positive Mode 04 reply ("44"). */
bool obd_clear_resp_ok(const char* resp);

/* Two-confirm gate, host-tested. Idle -> Armed (1st OK) ->
 * Confirmed (2nd OK, send now) -> Sent -> Verified/Done or
 * Failed. Back cancels from Armed/Confirmed. */
typedef enum {
    ObdClearIdle,
    ObdClearArmed,
    ObdClearConfirmed,
    ObdClearSent,
    ObdClearDone,
    ObdClearFailed,
} ObdClearState;
ObdClearState
    obd_clear_next(ObdClearState s, int ev); /* ev: 0=OK, 1=Back, 2=resp-ok, 3=resp-bad/timeout */
bool obd_clear_may_send(ObdClearState s);

/* --- Diagnostics item table --- */

typedef enum {
    OBD_DIAG_READ, /* live value + unit + bar + min/max */
    OBD_DIAG_HEALTH, /* GOOD/BAD/UNKNOWN + live value */
    OBD_DIAG_STATUS, /* decoded label */
    OBD_DIAG_INFO, /* never a live value: NO DATA + reason */
    OBD_DIAG_LIST, /* a list screen (DTCs, Mode 06, misfire) */
    OBD_DIAG_SCREEN, /* a whole screen (Readiness, Vehicle, Health) */
} ObdDiagKind;

typedef enum {
    OBD_F_NONE,
    OBD_F_A, /* value = A */
    OBD_F_A_MINUS40, /* A-40 */
    OBD_F_PCT, /* A*100/255 */
    OBD_F_TRIM_X10, /* (A-128)*1000/128 */
    OBD_F_A3, /* A*3 */
    OBD_F_RPM, /* (256A+B)/4 */
    OBD_F_TIMING_HALF, /* A-128 */
    OBD_F_MAF_X10, /* (256A+B)/10 */
    OBD_F_O2_MV, /* A*5 */
    OBD_F_RAIL_REL, /* (256A+B)*79/1000 */
    OBD_F_RAIL10, /* (256A+B)*10 */
    OBD_F_LAMBDA_X1000, /* (256A+B)*1000/32768 */
    OBD_F_CAT_X10, /* (256A+B)-400 */
    OBD_F_MOD_MV, /* 256A+B */
    OBD_F_ABS_LOAD_X10, /* (256A+B)*1000/255 */
    OBD_F_INJ_TIMING_X10, /* (256A+B)*10/128-2100 */
    OBD_F_FUEL_RATE_X10, /* (256A+B)/2 */
    OBD_F_EVAP_PA, /* (int16)(256A+B)/4 */
    OBD_F_EVAP_ABS_X10, /* (256A+B)/20 */
    OBD_F_MAX_MAF_X10, /* A*100 */
    OBD_F_TWO_BYTE, /* 256A+B (seconds, km, minutes) */
    OBD_F_ONE_BYTE, /* A (count) */
} ObdDiagFormula;

typedef struct {
    uint8_t mode; /* 1 = Mode 01, 0 = AT command (ATRV) */
    uint8_t pid; /* PID, or 0 for AT / info / special */
    const char* name; /* short display name (<= 13 chars) */
    const char* unit; /* base unit string */
    int8_t decimals; /* display decimals (0, 1, 2, 3) */
    int32_t bar_min; /* bar range, stored units */
    int32_t bar_max;
    int32_t warn_lo; /* WARN outside [warn_lo, warn_hi]; */
    int32_t warn_hi; /* INT32_MIN/MAX = no bound */
    ObdDiagKind kind;
    ObdDiagFormula formula;
} ObdDiagItem;

/* One entry per toggleable diagnostics item, in menu order. */
typedef enum {
    OBD_D_RPM = 0,
    OBD_D_SPEED,
    OBD_D_COOLANT,
    OBD_D_LOAD,
    OBD_D_THROTTLE,
    OBD_D_IAT,
    OBD_D_FUEL_LVL,
    OBD_D_FUEL_PRES,
    OBD_D_RAIL_REL,
    OBD_D_RAIL_DIR,
    OBD_D_RAIL_ABS,
    OBD_D_MAP,
    OBD_D_MAF,
    OBD_D_TIMING,
    OBD_D_STFT1,
    OBD_D_LTFT1,
    OBD_D_STFT2,
    OBD_D_LTFT2,
    OBD_D_O2_B1S1,
    OBD_D_O2_B1S2,
    OBD_D_O2_B2S1,
    OBD_D_O2_B2S2,
    OBD_D_O2_B3S1,
    OBD_D_O2_B3S2,
    OBD_D_O2_B4S1,
    OBD_D_O2_B4S2,
    OBD_D_WR_B1S1,
    OBD_D_WR_B2S1,
    OBD_D_BARO,
    OBD_D_EGR_CMD,
    OBD_D_EGR_ERR,
    OBD_D_PURGE,
    OBD_D_EVAP_PRES,
    OBD_D_EVAP_ABS,
    OBD_D_CAT1,
    OBD_D_CAT2,
    OBD_D_MOD_VOLT,
    OBD_D_ABS_LOAD,
    OBD_D_EQ_RATIO,
    OBD_D_REL_THR,
    OBD_D_AMB_TEMP,
    OBD_D_THR_B,
    OBD_D_THR_C,
    OBD_D_THR_D,
    OBD_D_ACCEL,
    OBD_D_THR_ACT,
    OBD_D_OIL_TEMP,
    OBD_D_INJ_TIMING,
    OBD_D_FUEL_RATE,
    OBD_D_ETHANOL,
    OBD_D_HYB_BATT,
    OBD_D_MAX_MAF,
    OBD_D_STFT_SEC1,
    OBD_D_STFT_SEC2,
    OBD_D_LTFT_SEC1,
    OBD_D_LTFT_SEC2,
    OBD_D_TIME_START,
    OBD_D_DIST_MIL,
    OBD_D_WARMUPS,
    OBD_D_DIST_CLR,
    OBD_D_TIME_MIL,
    OBD_D_TIME_CLR,
    OBD_D_FUEL_SYS,
    OBD_D_FUEL_TYPE,
    OBD_D_OBD_STD,
    OBD_D_O2_LOC,
    OBD_D_AUX_IN,
    OBD_D_EMISS_REQ,
    OBD_D_FREEZE_DTC,
    OBD_D_BATTERY,
    OBD_D_INJECTOR,
    OBD_D_OIL_PRESS,
    OBD_D_MISFIRE,
    OBD_D_DTC_CONF,
    OBD_D_DTC_PEND,
    OBD_D_DTC_PERM,
    OBD_D_MODE06,
    OBD_D_READINESS,
    OBD_D_VEHICLE,
    OBD_D_HEALTH,
    OBD_D_CUSTOM,
    OBD_DIAG_COUNT,
} ObdDiagId;

#define OBD_DIAG_MASK_BYTES ((OBD_DIAG_COUNT + 7) / 8)
extern const ObdDiagItem OBD_DIAG_ITEMS[OBD_DIAG_COUNT];
/* Fill mask with the default ON set (gauges + common items). */
void obd_diag_default_mask(uint8_t* mask);

/* Toggle-mask helpers (mask is OBD_DIAG_MASK_BYTES bytes). */
bool obd_diag_is_on(const uint8_t* mask, int id);
void obd_diag_set(uint8_t* mask, int id, bool on);
void obd_diag_all(uint8_t* mask, bool on);
int obd_diag_on_count(const uint8_t* mask);

/* Compute one item's stored value from raw data bytes
 * (d[0..3], n = byte count). Returns false when the item has no
 * formula (INFO / LIST / SCREEN) or n is too small. */
bool obd_diag_compute(const ObdDiagItem* it, const uint8_t* d, int n, int32_t* out);

/* True when a stored value is outside the item's plausible range
 * (WARN). INFO/LIST/SCREEN items never warn. */
bool obd_diag_warn(const ObdDiagItem* it, int32_t value);

/* Sensor health: 1 = GOOD, -1 = BAD, 0 = UNKNOWN.
 * UNKNOWN when !supported or !has_value. BAD when the value is
 * out of range, a related DTC is present, or a Mode 06 test for
 * it failed. Only meaningful for HEALTH-kind items. */
int obd_sensor_health(
    const ObdDiagItem* it,
    int32_t value,
    bool supported,
    bool has_value,
    bool dtc_present,
    bool m06_fail);

/* Format a stored value into buf (unit NOT included).
 * Handles decimals (e.g. 1234 with decimals=1 -> "123.4") and
 * the sign. Returns false when the buffer is too small. */
bool obd_diag_format(const ObdDiagItem* it, int32_t value, char* buf, size_t size);

/* --- Custom PID slot --- */

/* Formula shapes the user can pick for a custom PID. */
typedef enum {
    OBD_CF_A = 0, /* value = A */
    OBD_CF_A_MINUS40, /* A-40 */
    OBD_CF_PCT, /* A*100/255 */
    OBD_CF_TWO_BYTE_DIV100, /* (256A+B)/100 */
    OBD_CF_TWO_BYTE_DIV4, /* (256A+B)/4 */
    OBD_CF_A_X3, /* A*3 */
    OBD_CF_A_X0005, /* A*0.005 (mV = A*5) */
    OBD_CF_TWO_BYTE, /* 256A+B */
    OBD_CF_COUNT,
} ObdCustomFormula;
extern const char* const OBD_CUSTOM_FORMULA_LABELS[OBD_CF_COUNT];

typedef struct {
    bool enabled;
    uint8_t mode; /* 1 or 0x22 */
    uint16_t pid; /* Mode 01: 1-byte PID. Mode 22: 2-byte DID. */
    uint8_t formula; /* ObdCustomFormula */
    char label[12];
} ObdCustomPid;

void obd_custom_defaults(ObdCustomPid* c);
/* Compute the custom value (mV for X0005, else raw scaled int).
 * Returns false for an unknown formula. */
bool obd_custom_compute(const ObdCustomPid* c, uint8_t a, uint8_t b, int32_t* out);
/* Build the request command ("01 AB" / "22 AB"). */
bool obd_custom_cmd(const ObdCustomPid* c, char* out, size_t size);

/* --- Diagnostics toggle file (SD) --- */

/* Serialize the toggle mask + custom PID slot to text:
 *   OBD-DIAG-V1
 *   ON=<hex mask, OBD_DIAG_MASK_BYTES*2 chars>
 *   CUSTOM=<mode> <pid> <formula> <label>
 * Returns false when the buffer is too small. */
bool obd_diag_serialize(
    const uint8_t* mask,
    const ObdCustomPid* custom,
    char* out,
    size_t out_size);
/* Parse it back. Unknown lines ignored, missing lines keep the
 * current values. Returns false only when text is NULL. */
bool obd_diag_parse(const char* text, uint8_t* mask, ObdCustomPid* custom);

/* --- Odometer (Mode 01 PID 0xA6) + engine-swap tracker --- */

/* Odometer in tenths of km = A*2^24+B*2^16+C*2^8+D (SAE J1979,
 * later revisions; CARB MY2019+). Missing on older cars — the
 * app shows NO DATA then, never a made-up number. */
uint32_t obd_odometer_tenths_km(uint8_t a, uint8_t b, uint8_t c, uint8_t d);
/* Convert tenths of km to tenths of miles (x0.621371). */
int32_t obd_km_x10_to_miles_x10(uint32_t km_x10);
/* Engine mileage since a swap: (chassis now - chassis at install)
 * + engine starting mileage. All miles. Returns -1 when the
 * inputs are impossible (chassis now < chassis at install, or
 * any negative input) — the app shows CHECK, never a negative. */
int32_t obd_swap_engine_miles(
    int32_t chassis_now_mi,
    int32_t chassis_install_mi,
    int32_t engine_start_mi);

/* App-side swap record (SD). This is APP tracking only: it never
 * writes anything to the car. Rolling a cluster odometer back to
 * deceive a buyer is federal odometer fraud — this app does not
 * do it, and has no code path that writes an odometer value. */
typedef struct {
    char date[12]; /* install date, "YYYY-MM-DD" */
    int32_t chassis_install_mi;
    int32_t engine_start_mi;
    /* Wrong cluster reading after a cluster swap (0 = not entered).
     * The true mileage is always read from the car (PID 0xA6),
     * never from this field. */
    int32_t cluster_reads_mi;
    bool set;
} ObdSwap;
void obd_swap_defaults(ObdSwap* s);
bool obd_swap_serialize(const ObdSwap* s, char* out, size_t size);
bool obd_swap_parse(const char* text, ObdSwap* s);

/* --- Sale Sheet / cluster-correction record (pure text builders) --- */

/* Build the Sale Sheet / disclosure text. chassis_mi is the true
 * chassis mileage read from the car (or -1 = NO DATA); engine_mi
 * is engine mileage since swap (or -1 = no swap recorded). The
 * sheet always states both numbers separately and that the
 * chassis odometer is the vehicle's true mileage. Returns false
 * when the buffer is too small. */
bool obd_sale_sheet_build(
    const char* vin,
    int32_t chassis_mi,
    int32_t engine_mi,
    const char* install_date,
    int32_t engine_start_mi,
    const char* cluster_note, /* may be NULL */
    char* out,
    size_t out_size);

/* Cluster-correction gate: a correction record may be generated
 * ONLY when the true chassis mileage was verified from the car
 * itself (Mode 01 PID 0xA6 answered) and is positive. The record
 * target is always that verified number — never an arbitrary
 * number, never the engine mileage. Returns false otherwise, and
 * the app must then show "Cannot verify true mileage — use
 * dealer tool with proof" and stop. */
bool obd_cluster_correct_allowed(bool has_true_mileage, int32_t true_mi);

/* --- Demo mode value synthesis (deterministic, testable) --- */

/* Simulated RPM at tick t (ticks are 250 ms): idle ~750, rises
 * and falls in a driving pattern, 0..6500. Pure function so the
 * host test can check range and shape. */
int obd_demo_rpm(uint32_t tick);
/* Simulated coolant degC: warms from 20 to ~92 and holds. */
int obd_demo_coolant_c(uint32_t tick);
/* Simulated speed km/h: 0..110 in a stop/go pattern. */
int obd_demo_speed_kmh(uint32_t tick);
/* Simulated stored value for any diagnostics item at tick t.
 * Returns false for INFO/LIST/SCREEN items (no demo value).
 * Demo is mostly GOOD: O2 B1S2 is stuck (BAD), EGR error is high
 * (BAD), oil pressure / injector stay UNKNOWN. */
bool obd_demo_value(int id, uint32_t tick, int32_t* out);
/* Demo misfire counts: Cyl 3 has a few, the rest 0. */
void obd_demo_misfire(uint16_t* counts);
/* Demo readiness: most READY, Evap + Catalyst NOT READY. */
void obd_demo_readiness(ObdMonitor* monitors);
/* Demo DTCs: confirmed P0300+P0303, pending P0303, permanent none. */
int obd_demo_dtcs_confirmed(char (*out)[6], int max_codes);
int obd_demo_dtcs_pending(char (*out)[6], int max_codes);
int obd_demo_dtcs_permanent(char (*out)[6], int max_codes);

#ifdef __cplusplus
}
#endif
