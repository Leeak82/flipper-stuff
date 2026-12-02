/*
 * obd_logic.c — pure logic for OBD Gauges. See obd_logic.h for
 * the honest-limits note. No Flipper includes: host-testable.
 */
#include "obd_logic.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "obd_dtc.h"

const char* const OBD_INIT_CMDS[OBD_INIT_CMD_COUNT] = {
    "ATZ", /* reset, replies "ELM327 v..." */
    "ATE0", /* echo off */
    "ATL0", /* linefeeds off */
    "ATS0", /* spaces off */
    "ATH0", /* headers off */
    "ATSP0", /* auto protocol */
    "0100", /* verify: supported PIDs 01-20, proves a car answers */
};

/* --- basic PID math (SAE J1979) --- */

int obd_rpm(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) / 4;
}

int obd_speed_kmh(uint8_t a) {
    return (int)a;
}

int obd_temp_c(uint8_t a) {
    return (int)a - 40;
}

int obd_percent(uint8_t a) {
    return ((int)a * 100) / 255;
}

int obd_trim_x10(uint8_t a) {
    return ((int)a - 128) * 1000 / 128;
}

int obd_fuel_pressure_kpa(uint8_t a) {
    return (int)a * 3;
}

int obd_pressure_kpa(uint8_t a) {
    return (int)a;
}

int obd_maf_x10(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) / 10;
}

int obd_timing_halfdeg(uint8_t a) {
    return (int)a - 128;
}

int obd_o2_mv(uint8_t a) {
    return (int)a * 5;
}

int obd_fuel_rail_rel_kpa(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) * 79 / 1000;
}

int obd_fuel_rail_kpa(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) * 10;
}

int obd_lambda_x1000(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) * 1000 / 32768;
}

int obd_wr_o2_mv(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) * 1000 / 8192;
}

int obd_cat_temp_x10(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) - 400;
}

int obd_module_mv(uint8_t a, uint8_t b) {
    return (int)a * 256 + (int)b;
}

int obd_abs_load_x10(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) * 1000 / 255;
}

int obd_eq_ratio_x1000(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) * 1000 / 32768;
}

int obd_inj_timing_x10(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) * 10 / 128 - 2100;
}

int obd_fuel_rate_x10(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) / 2;
}

int obd_evap_pa(uint8_t a, uint8_t b) {
    int16_t raw = (int16_t)(((uint16_t)a << 8) | b);
    return raw / 4;
}

int obd_evap_abs_x10(uint8_t a, uint8_t b) {
    return ((int)a * 256 + (int)b) / 20;
}

int obd_max_maf_x10(uint8_t a) {
    return (int)a * 100;
}

int obd_egr_err_x10(uint8_t a) {
    return ((int)a - 128) * 1000 / 128;
}

int obd_c_to_f(int c) {
    return (c * 9) / 5 + 32;
}

int obd_kmh_to_mph(int kmh) {
    return (kmh * 621) / 1000;
}

int obd_mph_to_kmh(int mph) {
    return (mph * 1609) / 1000;
}

uint8_t obd_bar(int value, int min_v, int max_v, uint8_t width) {
    if(max_v <= min_v) return 0;
    if(value <= min_v) return 0;
    if(value >= max_v) return width;
    return (uint8_t)(((int64_t)(value - min_v) * width) / (max_v - min_v));
}

/* --- hex helpers --- */

static int obd_hex_val(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Tokenise a response into hex bytes. Skips spaces, \r, \n, '>',
 * and any non-hex characters (e.g. "41 0C" and "410C" both work).
 * Returns the byte count, or -1 when nothing parsed. */
static int obd_hex_bytes(const char* resp, uint8_t* out, int max_out) {
    int n = 0;
    int hi = -1;
    for(const char* p = resp; *p && n < max_out; p++) {
        int v = obd_hex_val(*p);
        if(v < 0) {
            hi = -1;
            continue;
        }
        if(hi < 0) {
            hi = v;
        } else {
            out[n++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    return n;
}

bool obd_parse_41(const char* resp, uint8_t pid, uint8_t* a, uint8_t* b) {
    if(resp == NULL || a == NULL || b == NULL) return false;
    uint8_t bytes[16];
    int n = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    if(n < 3) return false;
    if(bytes[0] != 0x41 || bytes[1] != pid) return false;
    *a = bytes[2];
    *b = (n >= 4) ? bytes[3] : 0;
    return true;
}

bool obd_parse_41x(const char* resp, uint8_t pid, uint8_t* d, int* n) {
    if(resp == NULL || d == NULL || n == NULL) return false;
    uint8_t bytes[16];
    int total = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    if(total < 3) return false;
    if(bytes[0] != 0x41 || bytes[1] != pid) return false;
    int cnt = total - 2;
    if(cnt > 4) cnt = 4;
    for(int i = 0; i < cnt; i++)
        d[i] = bytes[2 + i];
    *n = cnt;
    return true;
}

bool obd_parse_voltage(const char* resp, int* volts_x10) {
    if(resp == NULL || volts_x10 == NULL) return false;
    /* Find the first run of digits, optionally with one '.'.
     * "12.6V" -> 126, "13V" -> 130, "ATRV\r12.6V" -> 126. */
    const char* p = resp;
    while(*p && !isdigit((unsigned char)*p))
        p++;
    if(!*p) return false;
    int whole = 0;
    while(isdigit((unsigned char)*p)) {
        whole = whole * 10 + (*p - '0');
        p++;
    }
    int frac = 0;
    if(*p == '.') {
        p++;
        if(isdigit((unsigned char)*p)) frac = *p - '0';
    }
    if(whole < 0 || whole > 99) return false;
    *volts_x10 = whole * 10 + frac;
    return true;
}

bool obd_resp_is_error(const char* resp) {
    if(resp == NULL) return true;
    return (strstr(resp, "NO DATA") != NULL) || (strstr(resp, "UNABLE TO CONNECT") != NULL) ||
           (strstr(resp, "STOPPED") != NULL) || (strstr(resp, "ERROR") != NULL) ||
           (strcmp(resp, "?") == 0);
}

/* --- support bitmasks --- */

void obd_sup_set(uint8_t* sup, uint8_t pid) {
    if(sup == NULL || pid < 1 || pid > 128) return;
    sup[(pid - 1) / 8] |= (uint8_t)(0x80u >> ((pid - 1) % 8));
}

bool obd_pid_supported(const uint8_t* sup, uint8_t pid) {
    if(sup == NULL || pid < 1 || pid > 128) return false;
    return (sup[(pid - 1) / 8] & (uint8_t)(0x80u >> ((pid - 1) % 8))) != 0;
}

bool obd_sup_fold_41(const char* resp, uint8_t base_pid, uint8_t* sup) {
    if(resp == NULL || sup == NULL) return false;
    uint8_t d[4];
    int n = 0;
    /* The reply is "41 <base> A B C D": parse with the base as pid. */
    if(!obd_parse_41x(resp, base_pid, d, &n)) return false;
    if(n < 4) return false;
    for(int i = 0; i < 32; i++) {
        if(d[i / 8] & (uint8_t)(0x80u >> (i % 8))) {
            obd_sup_set(sup, (uint8_t)(base_pid + 1 + i));
        }
    }
    return true;
}

void obd_msup_set(uint8_t* msup, uint8_t mid) {
    if(msup == NULL || mid < 1 || mid > 192) return;
    msup[(mid - 1) / 8] |= (uint8_t)(0x80u >> ((mid - 1) % 8));
}

bool obd_mid_supported(const uint8_t* msup, uint8_t mid) {
    if(msup == NULL || mid < 1 || mid > 192) return false;
    return (msup[(mid - 1) / 8] & (uint8_t)(0x80u >> ((mid - 1) % 8))) != 0;
}

bool obd_msup_fold_46(const char* resp, uint8_t base_mid, uint8_t* msup) {
    if(resp == NULL || msup == NULL) return false;
    uint8_t bytes[16];
    int total = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    if(total < 6) return false;
    if(bytes[0] != 0x46 || bytes[1] != base_mid) return false;
    for(int i = 0; i < 32; i++) {
        if(bytes[2 + i / 8] & (uint8_t)(0x80u >> (i % 8))) {
            obd_msup_set(msup, (uint8_t)(base_mid + 1 + i));
        }
    }
    return true;
}

/* --- Mode 01 PID 0x01: monitor status / readiness --- */

const char* const OBD_MONITOR_NAMES[OBD_MONITOR_COUNT] = {
    "Misfire",
    "Fuel System",
    "Comprehensive",
    "Catalyst",
    "Heated Catalyst",
    "Evap System",
    "Secondary Air",
    "O2 Sensor",
    "O2 Heater",
    "EGR / VVT",
    "A/C Refrig",
};

const char* const OBD_MONITOR_NAMES_CI[OBD_MONITOR_COUNT] = {
    "Misfire",
    "Fuel System",
    "Comprehensive",
    "NMHC Catalyst",
    "NOx / SCR",
    "--",
    "Boost Pressure",
    "Exhaust Sensor",
    "PM Filter",
    "EGR / VVT",
    "--",
};

bool obd_parse_monitor_status(
    const char* resp,
    bool* mil_on,
    int* dtc_count,
    bool* is_compression,
    ObdMonitor* monitors) {
    if(resp == NULL || mil_on == NULL || dtc_count == NULL || is_compression == NULL ||
       monitors == NULL)
        return false;
    uint8_t d[4];
    int n = 0;
    if(!obd_parse_41x(resp, 0x01, d, &n)) return false;
    if(n < 4) return false;
    uint8_t a = d[0], b = d[1], c = d[2], dd = d[3];
    *mil_on = (a & 0x80) != 0;
    *dtc_count = a & 0x7F;
    *is_compression = (b & 0x08) != 0; /* B3: 0 spark, 1 compression */
    const char* const* names = *is_compression ? OBD_MONITOR_NAMES_CI : OBD_MONITOR_NAMES;
    /* Common monitors: support B0/B1/B2, ready = B4/B5/B6 clear. */
    static const uint8_t common_sup[3] = {0x01, 0x02, 0x04};
    static const uint8_t common_rdy[3] = {0x10, 0x20, 0x40};
    for(int i = 0; i < 3; i++) {
        monitors[i].name = names[i];
        monitors[i].supported = (b & common_sup[i]) != 0;
        monitors[i].ready = (b & common_rdy[i]) == 0;
    }
    /* Remaining monitors: support C0..C7, ready = D0..D7 clear. */
    for(int i = 0; i < 8; i++) {
        monitors[3 + i].name = names[3 + i];
        monitors[3 + i].supported = (c & (uint8_t)(1u << i)) != 0;
        monitors[3 + i].ready = (dd & (uint8_t)(1u << i)) == 0;
    }
    return true;
}

/* --- Mode 01 PID 0x03: fuel system status --- */

const char* obd_fuel_sys_label(uint8_t v) {
    switch(v) {
    case 0:
        return "Off";
    case 1:
        return "Open loop (cold)";
    case 2:
        return "Closed loop";
    case 4:
        return "Open loop (load)";
    case 8:
        return "Open loop (fault)";
    case 16:
        return "Closed loop (fault)";
    default:
        return "Unknown";
    }
}

int obd_fuel_sys_good_bad(uint8_t v) {
    if(v == 2) return 1; /* closed loop: good */
    if(v == 8 || v == 16) return -1; /* fault: bad */
    return 0; /* open loop while cold / under load: normal */
}

/* --- Mode 01 PID 0x1C / 0x51 labels --- */

const char* obd_std_label(uint8_t v) {
    switch(v) {
    case 1:
        return "OBD-II (CARB)";
    case 2:
        return "OBD (EPA)";
    case 3:
        return "OBD + OBD-II";
    case 4:
        return "OBD-I";
    case 5:
        return "Not OBD";
    case 6:
        return "EOBD";
    case 7:
        return "EOBD + OBD-II";
    case 8:
        return "EOBD + OBD";
    case 9:
        return "EOBD + OBD + OBD-II";
    case 10:
        return "JOBD";
    case 11:
        return "JOBD + OBD-II";
    case 12:
        return "JOBD + EOBD";
    case 13:
        return "JOBD + EOBD + OBD-II";
    case 17:
        return "EMD";
    case 18:
        return "EMD+";
    case 19:
        return "HD OBD-C";
    case 20:
        return "HD OBD";
    case 21:
        return "WWH-OBD";
    case 22:
        return "OBDBr-1";
    case 23:
        return "OBDBr-2";
    case 24:
        return "Korean OBD";
    case 25:
        return "India OBD-I";
    case 26:
        return "India OBD-II";
    case 27:
        return "HD EOBD";
    default:
        return "Other / reserved";
    }
}

const char* obd_fuel_type_label(uint8_t v) {
    switch(v) {
    case 0:
        return "Not available";
    case 1:
        return "Gasoline";
    case 2:
        return "Methanol";
    case 3:
        return "Ethanol";
    case 4:
        return "Diesel";
    case 5:
        return "LPG";
    case 6:
        return "CNG";
    case 7:
        return "Propane";
    case 8:
        return "Electric";
    case 9:
        return "Bifuel gasoline";
    case 10:
        return "Bifuel methanol";
    case 11:
        return "Bifuel ethanol";
    case 12:
        return "Bifuel LPG";
    case 13:
        return "Bifuel CNG";
    case 14:
        return "Bifuel propane";
    case 15:
        return "Bifuel electric";
    case 16:
        return "Bifuel elec+comb";
    case 17:
        return "Hybrid gasoline";
    case 18:
        return "Hybrid ethanol";
    case 19:
        return "Hybrid diesel";
    case 20:
        return "Hybrid electric";
    case 21:
        return "Hybrid LPG";
    case 22:
        return "Hybrid CNG";
    case 23:
        return "Hybrid propane";
    default:
        return "Reserved";
    }
}

/* --- Mode 03/07/0A DTC decoding --- */

void obd_dtc_from_bytes(uint8_t a, uint8_t b, char* out, size_t out_size) {
    static const char letters[4] = {'P', 'C', 'B', 'U'};
    if(out == NULL || out_size < 6) return;
    out[0] = letters[(a >> 6) & 0x03];
    out[1] = (char)('0' + ((a >> 4) & 0x03));
    out[2] = (char)('0' + (a & 0x0F));
    out[3] = (char)('0' + ((b >> 4) & 0x0F));
    out[4] = (char)('0' + (b & 0x0F));
    out[5] = '\0';
}

int obd_parse_mode_dtcs(const char* resp, uint8_t sid, char (*out_codes)[6], int max_codes) {
    if(resp == NULL || out_codes == NULL || max_codes <= 0) return 0;
    uint8_t bytes[64];
    int n = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    if(n < 2) return 0;
    if(bytes[0] != sid) return 0;
    int count = (int)bytes[1];
    int found = 0;
    for(int i = 0; i < count && found < max_codes; i++) {
        int idx = 2 + i * 2;
        if(idx + 1 >= n) break;
        if(bytes[idx] == 0 && bytes[idx + 1] == 0) continue;
        obd_dtc_from_bytes(bytes[idx], bytes[idx + 1], out_codes[found], 6);
        found++;
    }
    return found;
}

int obd_parse_mode03(const char* resp, char (*out_codes)[6], int max_codes) {
    return obd_parse_mode_dtcs(resp, 0x43, out_codes, max_codes);
}

bool obd_dtc_lookup(const char* code, ObdDtcInfo* info) {
    if(code == NULL || info == NULL) return false;
    size_t lo = 0, hi = OBD_DTC_COUNT;
    while(lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int cmp = strcmp(code, OBD_DTC_TABLE[mid].code);
        if(cmp == 0) {
            info->meaning = OBD_DTC_TABLE[mid].meaning;
            info->system = OBD_DTC_TABLE[mid].system;
            info->causes = OBD_DTC_TABLE[mid].causes;
            return true;
        } else if(cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return false;
}

/* DTC -> sensor row, by code range. Only rows that exist in the
 * diagnostics table are returned; everything else is NONE. */
int obd_dtc_sensor(const char* code) {
    if(code == NULL || strlen(code) != 5) return OBD_DIAG_COUNT;
    if(code[0] != 'P') return OBD_DIAG_COUNT;
    int num = atoi(code + 1);
    if(num >= 300 && num <= 339) return OBD_D_MISFIRE; /* misfire / crank / cam */
    if(num == 171 || num == 172 || num == 174 || num == 175) return OBD_D_STFT1;
    if(num >= 101 && num <= 103) return OBD_D_MAF;
    if(num >= 105 && num <= 109) return OBD_D_MAP;
    if(num >= 110 && num <= 114) return OBD_D_IAT;
    if(num >= 115 && num <= 119) return OBD_D_COOLANT;
    if(num == 128) return OBD_D_COOLANT; /* thermostat */
    if((num >= 120 && num <= 123) || (num >= 220 && num <= 229)) return OBD_D_THROTTLE;
    if(num >= 130 && num <= 167) return OBD_D_O2_B1S1;
    if(num >= 195 && num <= 198) return OBD_D_O2_B1S1;
    if(num >= 190 && num <= 194) return OBD_D_RAIL_REL;
    if(num >= 230 && num <= 233) return OBD_D_FUEL_PRES;
    if(num >= 400 && num <= 409) return OBD_D_EGR_CMD;
    if(num == 420 || num == 430) return OBD_D_CAT1;
    if(num >= 440 && num <= 457) return OBD_D_PURGE;
    if(num >= 500 && num <= 503) return OBD_D_SPEED;
    if(num >= 560 && num <= 563) return OBD_D_BATTERY;
    return OBD_DIAG_COUNT;
}

/* --- Mode 06: on-board monitoring test results (CAN layout) --- */

int obd_parse_mode06(const char* resp, ObdMode06Rec* recs, int max_recs) {
    if(resp == NULL || recs == NULL || max_recs <= 0) return 0;
    uint8_t bytes[128];
    int n = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    if(n < 10) return 0; /* 46 + at least one 9-byte record */
    if(bytes[0] != 0x46) return 0;
    int found = 0;
    for(int off = 1; off + 9 <= n && found < max_recs; off += 9) {
        recs[found].mid = bytes[off];
        recs[found].tid = bytes[off + 1];
        recs[found].uasid = bytes[off + 2];
        recs[found].value = (uint16_t)(((uint16_t)bytes[off + 3] << 8) | bytes[off + 4]);
        recs[found].min_v = (uint16_t)(((uint16_t)bytes[off + 5] << 8) | bytes[off + 6]);
        recs[found].max_v = (uint16_t)(((uint16_t)bytes[off + 7] << 8) | bytes[off + 8]);
        found++;
    }
    return found;
}

bool obd_mode06_pass(const ObdMode06Rec* rec) {
    if(rec == NULL) return false;
    return rec->value >= rec->min_v && rec->value <= rec->max_v;
}

int obd_misfire_counts(const ObdMode06Rec* recs, int nrecs, uint16_t* counts) {
    if(recs == NULL || counts == NULL) return 0;
    for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++)
        counts[i] = 0;
    /* Prefer "this cycle" (0x0C); fall back to EWMA (0x0B) per
     * cylinder when the cycle record is missing. */
    bool have_cycle[OBD_MISFIRE_MAX_CYL] = {false};
    bool have_ewma[OBD_MISFIRE_MAX_CYL] = {false};
    uint16_t ewma[OBD_MISFIRE_MAX_CYL] = {0};
    int found = 0;
    for(int i = 0; i < nrecs; i++) {
        const ObdMode06Rec* r = &recs[i];
        if(r->mid < OBD_M06_MID_MISFIRE_CYL1 ||
           r->mid >= OBD_M06_MID_MISFIRE_CYL1 + OBD_MISFIRE_MAX_CYL)
            continue;
        if(r->uasid != OBD_M06_UASID_COUNTS) continue;
        int cyl = r->mid - OBD_M06_MID_MISFIRE_CYL1;
        if(r->tid == OBD_M06_TID_THIS_CYCLE) {
            counts[cyl] = r->value;
            have_cycle[cyl] = true;
        } else if(r->tid == OBD_M06_TID_EWMA) {
            ewma[cyl] = r->value;
            have_ewma[cyl] = true;
        }
    }
    for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++) {
        if(!have_cycle[i] && have_ewma[i]) counts[i] = ewma[i];
        if(have_cycle[i] || have_ewma[i]) found++;
    }
    return found;
}

/* --- Mode 09: vehicle info --- */

/* Find "49 <type> 01" in the byte stream and copy the following
 * ASCII bytes (printable only) into out. */
static bool
    obd_parse_mode09_ascii(const char* resp, uint8_t type, int nbytes, char* out, size_t out_size) {
    if(resp == NULL || out == NULL || out_size < (size_t)nbytes + 1) return false;
    uint8_t bytes[64];
    int n = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    for(int i = 0; i + 3 <= n; i++) {
        if(bytes[i] == 0x49 && bytes[i + 1] == type && bytes[i + 2] == 0x01) {
            if(i + 3 + nbytes > n) return false;
            for(int j = 0; j < nbytes; j++) {
                uint8_t c = bytes[i + 3 + j];
                if(c < 0x20 || c > 0x7E) return false;
                out[j] = (char)c;
            }
            out[nbytes] = '\0';
            return true;
        }
    }
    return false;
}

bool obd_parse_vin(const char* resp, char* out, size_t out_size) {
    return obd_parse_mode09_ascii(resp, 0x02, 17, out, out_size);
}

bool obd_parse_calid(const char* resp, char* out, size_t out_size) {
    return obd_parse_mode09_ascii(resp, 0x04, 16, out, out_size);
}

bool obd_parse_cvn(const char* resp, char* out, size_t out_size) {
    if(resp == NULL || out == NULL || out_size < 9) return false;
    uint8_t bytes[32];
    int n = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    for(int i = 0; i + 7 <= n; i++) {
        if(bytes[i] == 0x49 && bytes[i + 1] == 0x06 && bytes[i + 2] == 0x01) {
            snprintf(
                out,
                out_size,
                "%02X%02X%02X%02X",
                bytes[i + 3],
                bytes[i + 4],
                bytes[i + 5],
                bytes[i + 6]);
            return true;
        }
    }
    return false;
}

bool obd_parse_ecu_name(const char* resp, char* out, size_t out_size) {
    return obd_parse_mode09_ascii(resp, 0x0A, 20, out, out_size);
}

bool obd_parse_info_support(const char* resp, uint8_t* sup) {
    if(resp == NULL || sup == NULL) return false;
    uint8_t bytes[16];
    int n = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    if(n < 6) return false;
    if(bytes[0] != 0x49 || bytes[1] != 0x00) return false;
    for(int i = 0; i < 4; i++)
        sup[i] = bytes[2 + i];
    return true;
}

bool obd_info_supported(const uint8_t* sup, uint8_t info_type) {
    if(sup == NULL || info_type < 1 || info_type > 32) return false;
    return (sup[(info_type - 1) / 8] & (uint8_t)(0x80u >> ((info_type - 1) % 8))) != 0;
}

/* --- Mode 04: clear codes --- */

bool obd_clear_resp_ok(const char* resp) {
    if(resp == NULL) return false;
    uint8_t bytes[8];
    int n = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    return n >= 1 && bytes[0] == 0x44;
}

ObdClearState obd_clear_next(ObdClearState s, int ev) {
    switch(s) {
    case ObdClearIdle:
        return (ev == 0) ? ObdClearArmed : ObdClearIdle;
    case ObdClearArmed:
        if(ev == 0) return ObdClearConfirmed;
        if(ev == 1) return ObdClearIdle;
        return ObdClearArmed;
    case ObdClearConfirmed:
        if(ev == 0) return ObdClearSent;
        if(ev == 1) return ObdClearIdle;
        return ObdClearConfirmed;
    case ObdClearSent:
        if(ev == 2) return ObdClearDone;
        if(ev == 3) return ObdClearFailed;
        return ObdClearSent;
    case ObdClearDone:
    case ObdClearFailed:
        return ObdClearIdle;
    default:
        return ObdClearIdle;
    }
}

bool obd_clear_may_send(ObdClearState s) {
    return s == ObdClearSent;
}

/* --- Mode 22 response parsing --- */

bool obd_parse_62(const char* resp, uint16_t did, uint8_t* d, int* n) {
    if(resp == NULL || d == NULL || n == NULL) return false;
    uint8_t bytes[16];
    int total = obd_hex_bytes(resp, bytes, (int)sizeof(bytes));
    if(total < 4) return false;
    if(bytes[0] != 0x62) return false;
    if(bytes[1] != (uint8_t)(did >> 8) || bytes[2] != (uint8_t)(did & 0xFF)) return false;
    int cnt = total - 3;
    if(cnt > 4) cnt = 4;
    for(int i = 0; i < cnt; i++)
        d[i] = bytes[3 + i];
    *n = cnt;
    return true;
}

/* --- Diagnostics item table --- */

#define W_NONE_MIN INT32_MIN
#define W_NONE_MAX INT32_MAX

const ObdDiagItem OBD_DIAG_ITEMS[OBD_DIAG_COUNT] = {
    [OBD_D_RPM] =
        {1, 0x0C, "RPM", "rpm", 0, 0, 8000, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_RPM},
    [OBD_D_SPEED] =
        {1, 0x0D, "Speed", "km/h", 0, 0, 240, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_A},
    [OBD_D_COOLANT] =
        {1, 0x05, "Coolant", "C", 0, -40, 215, -30, 110, OBD_DIAG_HEALTH, OBD_F_A_MINUS40},
    [OBD_D_LOAD] =
        {1, 0x04, "Load", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_THROTTLE] =
        {1, 0x11, "Throttle", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_IAT] =
        {1, 0x0F, "Intake Temp", "C", 0, -40, 215, -30, 120, OBD_DIAG_HEALTH, OBD_F_A_MINUS40},
    [OBD_D_FUEL_LVL] = {1, 0x2F, "Fuel Level", "%", 0, 0, 100, 10, 100, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_FUEL_PRES] =
        {1, 0x0A, "Fuel Press", "kPa", 0, 0, 765, 100, 765, OBD_DIAG_HEALTH, OBD_F_A3},
    [OBD_D_RAIL_REL] =
        {1, 0x22, "Rail Rel", "kPa", 0, 0, 5177, 100, 5177, OBD_DIAG_HEALTH, OBD_F_RAIL_REL},
    [OBD_D_RAIL_DIR] =
        {1, 0x23, "Rail Direct", "kPa", 0, 0, 20000, 500, 20000, OBD_DIAG_HEALTH, OBD_F_RAIL10},
    [OBD_D_RAIL_ABS] =
        {1, 0x59, "Rail Abs", "kPa", 0, 0, 20000, 500, 20000, OBD_DIAG_HEALTH, OBD_F_RAIL10},
    [OBD_D_MAP] = {1, 0x0B, "MAP", "kPa", 0, 0, 255, 10, 250, OBD_DIAG_HEALTH, OBD_F_A},
    [OBD_D_MAF] = {1, 0x10, "MAF", "g/s", 1, 0, 6553, 0, 6000, OBD_DIAG_HEALTH, OBD_F_MAF_X10},
    [OBD_D_TIMING] =
        {1,
         0x0E,
         "Timing",
         "deg",
         1,
         -128,
         127,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_TIMING_HALF},
    [OBD_D_STFT1] =
        {1, 0x06, "STFT B1", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_LTFT1] =
        {1, 0x07, "LTFT B1", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_STFT2] =
        {1, 0x08, "STFT B2", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_LTFT2] =
        {1, 0x09, "LTFT B2", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_O2_B1S1] = {1, 0x14, "O2 B1S1", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_O2_B1S2] = {1, 0x15, "O2 B1S2", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_O2_B2S1] = {1, 0x16, "O2 B2S1", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_O2_B2S2] = {1, 0x17, "O2 B2S2", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_O2_B3S1] = {1, 0x18, "O2 B3S1", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_O2_B3S2] = {1, 0x19, "O2 B3S2", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_O2_B4S1] = {1, 0x1A, "O2 B4S1", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_O2_B4S2] = {1, 0x1B, "O2 B4S2", "V", 3, 0, 1275, 50, 1000, OBD_DIAG_HEALTH, OBD_F_O2_MV},
    [OBD_D_WR_B1S1] =
        {1, 0x24, "WR O2 B1S1", "lam", 3, 0, 2000, 800, 1200, OBD_DIAG_HEALTH, OBD_F_LAMBDA_X1000},
    [OBD_D_WR_B2S1] =
        {1, 0x25, "WR O2 B2S1", "lam", 3, 0, 2000, 800, 1200, OBD_DIAG_HEALTH, OBD_F_LAMBDA_X1000},
    [OBD_D_BARO] = {1, 0x33, "Baro", "kPa", 0, 0, 255, 50, 120, OBD_DIAG_HEALTH, OBD_F_A},
    [OBD_D_EGR_CMD] =
        {1, 0x2C, "EGR Cmd", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_HEALTH, OBD_F_PCT},
    [OBD_D_EGR_ERR] =
        {1, 0x2D, "EGR Error", "%", 1, -1000, 992, -500, 500, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_PURGE] =
        {1, 0x2E, "EVAP Purge", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_EVAP_PRES] =
        {1,
         0x32,
         "EVAP Press",
         "Pa",
         0,
         -8192,
         8191,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_EVAP_PA},
    [OBD_D_EVAP_ABS] =
        {1,
         0x53,
         "EVAP Abs",
         "kPa",
         1,
         0,
         3276,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_EVAP_ABS_X10},
    [OBD_D_CAT1] =
        {1, 0x3C, "Cat Temp B1", "C", 1, -400, 6513, -400, 9000, OBD_DIAG_HEALTH, OBD_F_CAT_X10},
    [OBD_D_CAT2] =
        {1, 0x3D, "Cat Temp B2", "C", 1, -400, 6513, -400, 9000, OBD_DIAG_HEALTH, OBD_F_CAT_X10},
    [OBD_D_MOD_VOLT] =
        {1, 0x42, "Module Volt", "V", 3, 0, 65535, 11000, 15000, OBD_DIAG_HEALTH, OBD_F_MOD_MV},
    [OBD_D_ABS_LOAD] =
        {1,
         0x43,
         "Abs Load",
         "%",
         1,
         0,
         1000,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_ABS_LOAD_X10},
    [OBD_D_EQ_RATIO] =
        {1,
         0x44,
         "Eq Ratio",
         "lam",
         3,
         0,
         2000,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_LAMBDA_X1000},
    [OBD_D_REL_THR] =
        {1, 0x45, "Rel Throttle", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_AMB_TEMP] =
        {1, 0x46, "Ambient Temp", "C", 0, -40, 215, -40, 80, OBD_DIAG_HEALTH, OBD_F_A_MINUS40},
    [OBD_D_THR_B] =
        {1, 0x47, "Throttle B", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_THR_C] =
        {1, 0x48, "Throttle C", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_THR_D] =
        {1, 0x49, "Throttle D", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_ACCEL] =
        {1, 0x5A, "Accel Pedal", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_THR_ACT] =
        {1, 0x4C, "Thr Actuator", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_OIL_TEMP] =
        {1, 0x5C, "Oil Temp", "C", 0, -40, 215, -40, 150, OBD_DIAG_HEALTH, OBD_F_A_MINUS40},
    [OBD_D_INJ_TIMING] =
        {1,
         0x5D,
         "Inj Timing",
         "deg",
         1,
         -2100,
         3015,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_INJ_TIMING_X10},
    [OBD_D_FUEL_RATE] =
        {1,
         0x5E,
         "Fuel Rate",
         "L/h",
         1,
         0,
         32767,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_FUEL_RATE_X10},
    [OBD_D_ETHANOL] =
        {1, 0x52, "Ethanol", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_HYB_BATT] =
        {1, 0x5B, "Hybrid Batt", "%", 0, 0, 100, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_PCT},
    [OBD_D_MAX_MAF] =
        {1,
         0x50,
         "Max MAF",
         "g/s",
         1,
         0,
         2550,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_MAX_MAF_X10},
    [OBD_D_STFT_SEC1] =
        {1, 0x55, "STFT Sec B1", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_STFT_SEC2] =
        {1, 0x56, "STFT Sec B2", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_LTFT_SEC1] =
        {1, 0x57, "LTFT Sec B1", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_LTFT_SEC2] =
        {1, 0x58, "LTFT Sec B2", "%", 1, -1000, 992, -100, 100, OBD_DIAG_HEALTH, OBD_F_TRIM_X10},
    [OBD_D_TIME_START] =
        {1,
         0x1F,
         "Time Running",
         "s",
         0,
         0,
         65535,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_TWO_BYTE},
    [OBD_D_DIST_MIL] =
        {1,
         0x21,
         "Dist MIL On",
         "km",
         0,
         0,
         65535,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_TWO_BYTE},
    [OBD_D_WARMUPS] =
        {1, 0x30, "Warmups", "", 0, 0, 255, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_ONE_BYTE},
    [OBD_D_DIST_CLR] =
        {1,
         0x31,
         "Dist Cleared",
         "km",
         0,
         0,
         65535,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_TWO_BYTE},
    [OBD_D_TIME_MIL] =
        {1,
         0x4D,
         "Time MIL On",
         "min",
         0,
         0,
         65535,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_TWO_BYTE},
    [OBD_D_TIME_CLR] =
        {1,
         0x4E,
         "Time Cleared",
         "min",
         0,
         0,
         65535,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_READ,
         OBD_F_TWO_BYTE},
    [OBD_D_FUEL_SYS] =
        {1,
         0x03,
         "Fuel System",
         "",
         0,
         0,
         0,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_STATUS,
         OBD_F_ONE_BYTE},
    [OBD_D_FUEL_TYPE] =
        {1, 0x51, "Fuel Type", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_STATUS, OBD_F_ONE_BYTE},
    [OBD_D_OBD_STD] =
        {1,
         0x1C,
         "OBD Standard",
         "",
         0,
         0,
         0,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_STATUS,
         OBD_F_ONE_BYTE},
    [OBD_D_O2_LOC] =
        {1,
         0x13,
         "O2 Locations",
         "",
         0,
         0,
         0,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_STATUS,
         OBD_F_ONE_BYTE},
    [OBD_D_AUX_IN] =
        {1, 0x1E, "Aux Input", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_STATUS, OBD_F_ONE_BYTE},
    [OBD_D_EMISS_REQ] =
        {1,
         0x5F,
         "Emission Reqs",
         "",
         0,
         0,
         0,
         W_NONE_MIN,
         W_NONE_MAX,
         OBD_DIAG_STATUS,
         OBD_F_ONE_BYTE},
    [OBD_D_FREEZE_DTC] =
        {1, 0x02, "Freeze DTC", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_STATUS, OBD_F_TWO_BYTE},
    [OBD_D_BATTERY] = {0, 0x00, "Battery", "V", 1, 0, 150, 110, 150, OBD_DIAG_HEALTH, OBD_F_NONE},
    [OBD_D_INJECTOR] =
        {0, 0x00, "Injector", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_INFO, OBD_F_NONE},
    [OBD_D_OIL_PRESS] =
        {0, 0x00, "Oil Pressure", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_INFO, OBD_F_NONE},
    [OBD_D_MISFIRE] =
        {6, 0x00, "Misfire Count", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_LIST, OBD_F_NONE},
    [OBD_D_DTC_CONF] =
        {3, 0x00, "DTC Confirmed", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_LIST, OBD_F_NONE},
    [OBD_D_DTC_PEND] =
        {7, 0x00, "DTC Pending", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_LIST, OBD_F_NONE},
    [OBD_D_DTC_PERM] =
        {10, 0x00, "DTC Permanent", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_LIST, OBD_F_NONE},
    [OBD_D_MODE06] =
        {6, 0x00, "Mode 06 Tests", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_LIST, OBD_F_NONE},
    [OBD_D_READINESS] =
        {1, 0x01, "Readiness", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_SCREEN, OBD_F_NONE},
    [OBD_D_VEHICLE] =
        {9, 0x00, "Vehicle Info", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_SCREEN, OBD_F_NONE},
    [OBD_D_HEALTH] =
        {0, 0x00, "Sensor Health", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_SCREEN, OBD_F_NONE},
    [OBD_D_CUSTOM] =
        {1, 0x00, "Custom PID", "", 0, 0, 0, W_NONE_MIN, W_NONE_MAX, OBD_DIAG_READ, OBD_F_NONE},
};

/* --- toggle mask helpers --- */

bool obd_diag_is_on(const uint8_t* mask, int id) {
    if(mask == NULL || id < 0 || id >= OBD_DIAG_COUNT) return false;
    return (mask[id / 8] & (uint8_t)(0x80u >> (id % 8))) != 0;
}

void obd_diag_set(uint8_t* mask, int id, bool on) {
    if(mask == NULL || id < 0 || id >= OBD_DIAG_COUNT) return;
    if(on)
        mask[id / 8] |= (uint8_t)(0x80u >> (id % 8));
    else
        mask[id / 8] &= (uint8_t) ~(0x80u >> (id % 8));
}

void obd_diag_all(uint8_t* mask, bool on) {
    if(mask == NULL) return;
    for(int i = 0; i < OBD_DIAG_MASK_BYTES; i++)
        mask[i] = on ? 0xFF : 0x00;
}

int obd_diag_on_count(const uint8_t* mask) {
    if(mask == NULL) return 0;
    int n = 0;
    for(int i = 0; i < OBD_DIAG_COUNT; i++)
        if(obd_diag_is_on(mask, i)) n++;
    return n;
}

void obd_diag_default_mask(uint8_t* mask) {
    if(mask == NULL) return;
    obd_diag_all(mask, false);
    static const int defaults[] = {
        OBD_D_RPM,
        OBD_D_SPEED,
        OBD_D_COOLANT,
        OBD_D_LOAD,
        OBD_D_THROTTLE,
        OBD_D_IAT,
        OBD_D_FUEL_LVL,
        OBD_D_MAP,
        OBD_D_MAF,
        OBD_D_BATTERY,
        OBD_D_FUEL_SYS,
        OBD_D_READINESS,
        OBD_D_DTC_CONF,
        OBD_D_MISFIRE,
        OBD_D_HEALTH,
    };
    for(size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++)
        obd_diag_set(mask, defaults[i], true);
}

/* --- value computation --- */

bool obd_diag_compute(const ObdDiagItem* it, const uint8_t* d, int n, int32_t* out) {
    if(it == NULL || d == NULL || out == NULL) return false;
    int16_t raw2 = 0;
    switch(it->formula) {
    case OBD_F_NONE:
        return false;
    case OBD_F_A:
    case OBD_F_ONE_BYTE:
        if(n < 1) return false;
        *out = d[0];
        return true;
    case OBD_F_A_MINUS40:
        if(n < 1) return false;
        *out = obd_temp_c(d[0]);
        return true;
    case OBD_F_PCT:
        if(n < 1) return false;
        *out = obd_percent(d[0]);
        return true;
    case OBD_F_TRIM_X10:
        if(n < 1) return false;
        *out = obd_trim_x10(d[0]);
        return true;
    case OBD_F_A3:
        if(n < 1) return false;
        *out = obd_fuel_pressure_kpa(d[0]);
        return true;
    case OBD_F_RPM:
        if(n < 2) return false;
        *out = obd_rpm(d[0], d[1]);
        return true;
    case OBD_F_TIMING_HALF:
        if(n < 1) return false;
        *out = obd_timing_halfdeg(d[0]);
        return true;
    case OBD_F_MAF_X10:
        if(n < 2) return false;
        *out = obd_maf_x10(d[0], d[1]);
        return true;
    case OBD_F_O2_MV:
        if(n < 1) return false;
        *out = obd_o2_mv(d[0]);
        return true;
    case OBD_F_RAIL_REL:
        if(n < 2) return false;
        *out = obd_fuel_rail_rel_kpa(d[0], d[1]);
        return true;
    case OBD_F_RAIL10:
        if(n < 2) return false;
        *out = obd_fuel_rail_kpa(d[0], d[1]);
        return true;
    case OBD_F_LAMBDA_X1000:
        if(n < 2) return false;
        *out = obd_lambda_x1000(d[0], d[1]);
        return true;
    case OBD_F_CAT_X10:
        if(n < 2) return false;
        *out = obd_cat_temp_x10(d[0], d[1]);
        return true;
    case OBD_F_MOD_MV:
        if(n < 2) return false;
        *out = obd_module_mv(d[0], d[1]);
        return true;
    case OBD_F_ABS_LOAD_X10:
        if(n < 2) return false;
        *out = obd_abs_load_x10(d[0], d[1]);
        return true;
    case OBD_F_INJ_TIMING_X10:
        if(n < 2) return false;
        *out = obd_inj_timing_x10(d[0], d[1]);
        return true;
    case OBD_F_FUEL_RATE_X10:
        if(n < 2) return false;
        *out = obd_fuel_rate_x10(d[0], d[1]);
        return true;
    case OBD_F_EVAP_PA:
        if(n < 2) return false;
        *out = obd_evap_pa(d[0], d[1]);
        return true;
    case OBD_F_EVAP_ABS_X10:
        if(n < 2) return false;
        *out = obd_evap_abs_x10(d[0], d[1]);
        return true;
    case OBD_F_MAX_MAF_X10:
        if(n < 1) return false;
        *out = obd_max_maf_x10(d[0]);
        return true;
    case OBD_F_TWO_BYTE:
        if(n < 2) return false;
        raw2 = (int16_t)(((uint16_t)d[0] << 8) | d[1]);
        *out = raw2;
        return true;
    default:
        return false;
    }
}

bool obd_diag_warn(const ObdDiagItem* it, int32_t value) {
    if(it == NULL) return false;
    if(it->kind != OBD_DIAG_READ && it->kind != OBD_DIAG_HEALTH) return false;
    return value < it->warn_lo || value > it->warn_hi;
}

int obd_sensor_health(
    const ObdDiagItem* it,
    int32_t value,
    bool supported,
    bool has_value,
    bool dtc_present,
    bool m06_fail) {
    if(it == NULL) return 0;
    if(!supported || !has_value) return 0; /* UNKNOWN */
    if(dtc_present || m06_fail) return -1; /* BAD */
    if(obd_diag_warn(it, value)) return -1; /* BAD: out of range */
    return 1; /* GOOD */
}

bool obd_diag_format(const ObdDiagItem* it, int32_t value, char* buf, size_t size) {
    if(it == NULL || buf == NULL || size == 0) return false;
    int dec = it->decimals;
    if(dec <= 0) {
        return snprintf(buf, size, "%d", (int)value) < (int)size;
    }
    int32_t div = 1;
    for(int i = 0; i < dec; i++)
        div *= 10;
    int32_t whole = value / div;
    int32_t frac = value % div;
    if(frac < 0) frac = -frac;
    /* "%0*d" needs the width at runtime: build the frac format. */
    char fmt[16];
    snprintf(fmt, sizeof(fmt), "%%d.%%0%dd", dec);
    return snprintf(buf, size, fmt, (int)whole, (int)frac) < (int)size;
}

/* --- Custom PID slot --- */

const char* const OBD_CUSTOM_FORMULA_LABELS[OBD_CF_COUNT] = {
    "A",
    "A-40",
    "A*100/255",
    "(A*256+B)/100",
    "(256A+B)/4",
    "A*3",
    "A*0.005",
    "256A+B",
};

void obd_custom_defaults(ObdCustomPid* c) {
    if(c == NULL) return;
    c->enabled = false;
    c->mode = 1;
    c->pid = 0;
    c->formula = OBD_CF_A;
    snprintf(c->label, sizeof(c->label), "Custom");
}

bool obd_custom_compute(const ObdCustomPid* c, uint8_t a, uint8_t b, int32_t* out) {
    if(c == NULL || out == NULL) return false;
    switch(c->formula) {
    case OBD_CF_A:
        *out = a;
        return true;
    case OBD_CF_A_MINUS40:
        *out = (int)a - 40;
        return true;
    case OBD_CF_PCT:
        *out = ((int)a * 100) / 255;
        return true;
    case OBD_CF_TWO_BYTE_DIV100:
        *out = ((int)a * 256 + (int)b) / 100;
        return true;
    case OBD_CF_TWO_BYTE_DIV4:
        *out = ((int)a * 256 + (int)b) / 4;
        return true;
    case OBD_CF_A_X3:
        *out = (int)a * 3;
        return true;
    case OBD_CF_A_X0005:
        *out = (int)a * 5;
        return true;
    case OBD_CF_TWO_BYTE:
        *out = (int)a * 256 + (int)b;
        return true;
    default:
        return false;
    }
}

bool obd_custom_cmd(const ObdCustomPid* c, char* out, size_t size) {
    if(c == NULL || out == NULL) return false;
    if(c->mode == 1) {
        if(c->pid > 0xFF) return false;
        return snprintf(out, size, "01 %02X", (unsigned)c->pid) < (int)size;
    }
    if(c->mode == 0x22) {
        return snprintf(out, size, "22 %04X", (unsigned)c->pid) < (int)size;
    }
    return false;
}

/* --- Diagnostics toggle file (SD) --- */

static int obd_hex_digit_val(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool obd_diag_serialize(
    const uint8_t* mask,
    const ObdCustomPid* custom,
    char* out,
    size_t out_size) {
    if(mask == NULL || custom == NULL || out == NULL) return false;
    char hex[OBD_DIAG_MASK_BYTES * 2 + 1];
    static const char* digits = "0123456789ABCDEF";
    for(int i = 0; i < OBD_DIAG_MASK_BYTES; i++) {
        hex[i * 2] = digits[(mask[i] >> 4) & 0x0F];
        hex[i * 2 + 1] = digits[mask[i] & 0x0F];
    }
    hex[OBD_DIAG_MASK_BYTES * 2] = '\0';
    int n = snprintf(
        out,
        out_size,
        "OBD-DIAG-V1\nON=%s\nCUSTOM=%u %04X %u %s\n",
        hex,
        (unsigned)custom->mode,
        (unsigned)custom->pid,
        (unsigned)custom->formula,
        custom->enabled ? custom->label : "-");
    return n > 0 && n < (int)out_size;
}

bool obd_diag_parse(const char* text, uint8_t* mask, ObdCustomPid* custom) {
    if(text == NULL) return false;
    const char* p = text;
    while(*p) {
        /* Read one line. */
        const char* eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[96];
        if(len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        if(strncmp(line, "ON=", 3) == 0 && mask != NULL) {
            const char* h = line + 3;
            for(int i = 0; i < OBD_DIAG_MASK_BYTES; i++) {
                int hi = obd_hex_digit_val(h[i * 2]);
                int lo = obd_hex_digit_val(h[i * 2 + 1]);
                if(hi < 0 || lo < 0) break;
                mask[i] = (uint8_t)((hi << 4) | lo);
            }
        } else if(strncmp(line, "CUSTOM=", 7) == 0 && custom != NULL) {
            unsigned mode = 0, pid = 0, formula = 0;
            char label[12] = {0};
            /* Label is the rest of the line after the 3 numbers. */
            int got = sscanf(line + 7, "%u %x %u %11s", &mode, &pid, &formula, label);
            if(got >= 3) {
                if(mode == 1 || mode == 0x22) custom->mode = (uint8_t)mode;
                custom->pid = (uint16_t)pid;
                if(formula < OBD_CF_COUNT) custom->formula = (uint8_t)formula;
                if(got >= 4 && strcmp(label, "-") != 0) {
                    custom->enabled = true;
                    snprintf(custom->label, sizeof(custom->label), "%s", label);
                } else {
                    custom->enabled = false;
                }
            }
        }
        if(!eol) break;
        p = eol + 1;
    }
    return true;
}

/* --- Odometer (Mode 01 PID 0xA6) + engine-swap tracker --- */

uint32_t obd_odometer_tenths_km(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)c << 8) | d;
}

int32_t obd_km_x10_to_miles_x10(uint32_t km_x10) {
    return (int32_t)(((int64_t)km_x10 * 621371) / 1000000);
}

int32_t obd_swap_engine_miles(
    int32_t chassis_now_mi,
    int32_t chassis_install_mi,
    int32_t engine_start_mi) {
    if(chassis_now_mi < 0 || chassis_install_mi < 0 || engine_start_mi < 0) return -1;
    if(chassis_now_mi < chassis_install_mi) return -1;
    return (chassis_now_mi - chassis_install_mi) + engine_start_mi;
}

void obd_swap_defaults(ObdSwap* s) {
    if(s == NULL) return;
    snprintf(s->date, sizeof(s->date), "----------");
    s->chassis_install_mi = 0;
    s->engine_start_mi = 0;
    s->cluster_reads_mi = 0;
    s->set = false;
}

bool obd_swap_serialize(const ObdSwap* s, char* out, size_t size) {
    if(s == NULL || out == NULL) return false;
    int n = snprintf(
        out,
        size,
        "ODO-SWAP-V1\nDATE=%s\nCHASSIS=%d\nENGINE=%d\nCLUSTER=%d\n",
        s->date,
        (int)s->chassis_install_mi,
        (int)s->engine_start_mi,
        (int)s->cluster_reads_mi);
    return n > 0 && n < (int)size;
}

bool obd_swap_parse(const char* text, ObdSwap* s) {
    if(text == NULL || s == NULL) return false;
    const char* p = text;
    while(*p) {
        const char* eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[48];
        if(len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        if(strncmp(line, "DATE=", 5) == 0) {
            strncpy(s->date, line + 5, sizeof(s->date) - 1);
            s->date[sizeof(s->date) - 1] = '\0';
            s->set = true;
        } else if(strncmp(line, "CHASSIS=", 8) == 0) {
            s->chassis_install_mi = atoi(line + 8);
            s->set = true;
        } else if(strncmp(line, "ENGINE=", 7) == 0) {
            s->engine_start_mi = atoi(line + 7);
            s->set = true;
        } else if(strncmp(line, "CLUSTER=", 8) == 0) {
            s->cluster_reads_mi = atoi(line + 8);
        }
        if(!eol) break;
        p = eol + 1;
    }
    return true;
}

/* --- Sale Sheet / cluster-correction record --- */

bool obd_sale_sheet_build(
    const char* vin,
    int32_t chassis_mi,
    int32_t engine_mi,
    const char* install_date,
    int32_t engine_start_mi,
    const char* cluster_note,
    char* out,
    size_t out_size) {
    if(out == NULL || out_size == 0) return false;
    char chassis[32], engine[32];
    if(chassis_mi >= 0)
        snprintf(chassis, sizeof(chassis), "%d mi", (int)chassis_mi);
    else
        snprintf(chassis, sizeof(chassis), "NO DATA");
    if(engine_mi >= 0)
        snprintf(engine, sizeof(engine), "%d mi", (int)engine_mi);
    else
        snprintf(engine, sizeof(engine), "No swap recorded");
    const char* date = (install_date != NULL && install_date[0] != '\0') ? install_date :
                                                                           "unknown";
    char swap_line[160];
    if(engine_mi >= 0) {
        snprintf(
            swap_line,
            sizeof(swap_line),
            "Engine replaced on %s — chassis\nmileage is %s, engine mileage\nis %s.\n",
            date,
            chassis,
            engine);
    } else {
        snprintf(
            swap_line,
            sizeof(swap_line),
            "No engine swap recorded —\nchassis mileage is the only\nmileage on this vehicle.\n");
    }
    int n = snprintf(
        out,
        out_size,
        "VEHICLE SALE SHEET\n"
        "Made by UR2EZ — OBD Gauges\n\n"
        "VIN: %s\n\n"
        "CHASSIS ODOMETER: %s\n"
        "This is the vehicle's true mileage.\n"
        "It is NOT the engine mileage.\n\n"
        "ENGINE MILEAGE SINCE SWAP: %s\n"
        "Engine replaced on %s\n"
        "Engine starting mileage: %d mi\n\n"
        "%s\n"
        "%s\n"
        "Chassis mileage is the vehicle's\n"
        "true mileage. Engine mileage is\n"
        "since swap. Keep both on any\n"
        "sale paperwork.\n",
        vin != NULL && vin[0] != '\0' ? vin : "unknown",
        chassis,
        engine,
        date,
        (int)engine_start_mi,
        swap_line,
        cluster_note != NULL ? cluster_note : "");
    return n > 0 && n < (int)out_size;
}

bool obd_cluster_correct_allowed(bool has_true_mileage, int32_t true_mi) {
    return has_true_mileage && true_mi > 0;
}

/* --- Demo mode value synthesis (deterministic, testable) --- */

int obd_demo_rpm(uint32_t tick) {
    /* 40-tick (10 s) cycle: idle, pull away, cruise, coast, idle. */
    uint32_t ph = tick % 40u;
    if(ph < 8u) return 750 + (int)(ph * 20); /* idle ~750-890 */
    if(ph < 16u) return 900 + (int)((ph - 8u) * 280); /* pull to ~3140 */
    if(ph < 28u) return 2900 + (int)((ph - 16u) * 60); /* cruise ~2900-3620 */
    if(ph < 34u) return 3600 - (int)((ph - 28u) * 400); /* coast down */
    return 800 + (int)((ph - 34u) * 20); /* back to idle */
}

int obd_demo_coolant_c(uint32_t tick) {
    /* Warms 20 -> 92 over ~2 min (480 ticks), then holds 90-94. */
    if(tick < 480u) return 20 + (int)(tick * 72 / 480);
    return 92 + (int)((tick / 20u) % 5u) - 2;
}

int obd_demo_speed_kmh(uint32_t tick) {
    uint32_t ph = tick % 40u;
    if(ph < 8u) return 0;
    if(ph < 16u) return (int)((ph - 8u) * 8); /* 0..64 */
    if(ph < 28u) return 64 + (int)((ph - 16u) * 3); /* 64..100 */
    if(ph < 34u) return 100 - (int)((ph - 28u) * 12); /* 100..28 */
    return 28 - (int)((ph - 34u) * 4); /* 28..8, then 0 next cycle */
}

bool obd_demo_value(int id, uint32_t tick, int32_t* out) {
    if(out == NULL || id < 0 || id >= OBD_DIAG_COUNT) return false;
    int rpm = obd_demo_rpm(tick);
    switch(id) {
    case OBD_D_RPM:
        *out = rpm;
        return true;
    case OBD_D_SPEED:
        *out = obd_demo_speed_kmh(tick);
        return true;
    case OBD_D_COOLANT:
        *out = obd_demo_coolant_c(tick);
        return true;
    case OBD_D_LOAD:
        *out = rpm > 3000 ? 71 : 24;
        return true;
    case OBD_D_THROTTLE:
        *out = rpm > 3000 ? 62 : 18;
        return true;
    case OBD_D_IAT:
        *out = 31;
        return true;
    case OBD_D_FUEL_LVL:
        *out = 64;
        return true;
    case OBD_D_FUEL_PRES:
        *out = 380;
        return true;
    case OBD_D_RAIL_REL:
        *out = 350;
        return true;
    case OBD_D_RAIL_DIR:
        *out = 5200;
        return true;
    case OBD_D_RAIL_ABS:
        *out = 5300;
        return true;
    case OBD_D_MAP:
        *out = rpm > 3000 ? 95 : 35;
        return true;
    case OBD_D_MAF:
        *out = 30 + rpm / 40;
        return true;
    case OBD_D_TIMING:
        *out = 28;
        return true;
    case OBD_D_STFT1:
        *out = 15;
        return true;
    case OBD_D_LTFT1:
        *out = 23;
        return true;
    case OBD_D_STFT2:
        *out = -8;
        return true;
    case OBD_D_LTFT2:
        *out = 12;
        return true;
    case OBD_D_O2_B1S1:
        *out = 450 + (int)((tick % 20u) * 20); /* swings 0.45-0.83 V */
        return true;
    case OBD_D_O2_B1S2:
        *out = 700; /* stuck flat: BAD by the stuck rule */
        return true;
    case OBD_D_O2_B2S1:
        *out = 380 + (int)((tick % 16u) * 30);
        return true;
    case OBD_D_O2_B2S2:
        *out = 650;
        return true;
    case OBD_D_O2_B3S1:
    case OBD_D_O2_B3S2:
    case OBD_D_O2_B4S1:
    case OBD_D_O2_B4S2:
        return false; /* not fitted on the demo car: UNKNOWN */
    case OBD_D_WR_B1S1:
        *out = 1000;
        return true;
    case OBD_D_WR_B2S1:
        *out = 990;
        return true;
    case OBD_D_BARO:
        *out = 101;
        return true;
    case OBD_D_EGR_CMD:
        *out = 35;
        return true;
    case OBD_D_EGR_ERR:
        *out = 620; /* 62%: BAD, out of +/-50% */
        return true;
    case OBD_D_PURGE:
        *out = 20;
        return true;
    case OBD_D_EVAP_PRES:
        *out = 120;
        return true;
    case OBD_D_EVAP_ABS:
        *out = 1015;
        return true;
    case OBD_D_CAT1:
        *out = 5200;
        return true;
    case OBD_D_CAT2:
        *out = 4800;
        return true;
    case OBD_D_MOD_VOLT:
        *out = 14100;
        return true;
    case OBD_D_ABS_LOAD:
        *out = 240;
        return true;
    case OBD_D_EQ_RATIO:
        *out = 1000;
        return true;
    case OBD_D_REL_THR:
        *out = 18;
        return true;
    case OBD_D_AMB_TEMP:
        *out = 22;
        return true;
    case OBD_D_THR_B:
    case OBD_D_THR_C:
    case OBD_D_THR_D:
        *out = 18;
        return true;
    case OBD_D_ACCEL:
        *out = 15;
        return true;
    case OBD_D_THR_ACT:
        *out = 18;
        return true;
    case OBD_D_OIL_TEMP:
        *out = 88;
        return true;
    case OBD_D_INJ_TIMING:
        *out = -150;
        return true;
    case OBD_D_FUEL_RATE:
        *out = 30 + rpm / 100;
        return true;
    case OBD_D_ETHANOL:
        *out = 10;
        return true;
    case OBD_D_HYB_BATT:
        return false; /* not a hybrid: UNKNOWN */
    case OBD_D_MAX_MAF:
        *out = 2100;
        return true;
    case OBD_D_STFT_SEC1:
        *out = 5;
        return true;
    case OBD_D_STFT_SEC2:
        *out = -3;
        return true;
    case OBD_D_LTFT_SEC1:
        *out = 8;
        return true;
    case OBD_D_LTFT_SEC2:
        *out = 6;
        return true;
    case OBD_D_TIME_START:
        *out = (int)(tick / 4) > 65535 ? 65535 : (int)(tick / 4);
        return true;
    case OBD_D_DIST_MIL:
        *out = 0;
        return true;
    case OBD_D_WARMUPS:
        *out = 12;
        return true;
    case OBD_D_DIST_CLR:
        *out = 240;
        return true;
    case OBD_D_TIME_MIL:
        *out = 0;
        return true;
    case OBD_D_TIME_CLR:
        *out = 430;
        return true;
    case OBD_D_FUEL_SYS:
        *out = 2; /* closed loop */
        return true;
    case OBD_D_FUEL_TYPE:
        *out = 1; /* gasoline */
        return true;
    case OBD_D_OBD_STD:
        *out = 1;
        return true;
    case OBD_D_O2_LOC:
        *out = 0x0F; /* B1S1 B1S2 B2S1 B2S2 */
        return true;
    case OBD_D_AUX_IN:
        *out = 0;
        return true;
    case OBD_D_EMISS_REQ:
        *out = 0x01;
        return true;
    case OBD_D_FREEZE_DTC:
        *out = 0x0300; /* P0300 */
        return true;
    case OBD_D_BATTERY:
        *out = 141;
        return true;
    default:
        return false; /* INFO / LIST / SCREEN / CUSTOM: no demo value */
    }
}

void obd_demo_misfire(uint16_t* counts) {
    if(counts == NULL) return;
    for(int i = 0; i < OBD_MISFIRE_MAX_CYL; i++)
        counts[i] = 0;
    counts[2] = 7; /* Cyl 3 has a few, the rest 0 */
}

void obd_demo_readiness(ObdMonitor* monitors) {
    if(monitors == NULL) return;
    static const bool ready[OBD_MONITOR_COUNT] = {
        true,
        true,
        true,
        false,
        true,
        false,
        false,
        true,
        true,
        true,
        false,
    };
    static const bool supported[OBD_MONITOR_COUNT] = {
        true,
        true,
        true,
        true,
        true,
        true,
        false,
        true,
        true,
        true,
        false,
    };
    for(int i = 0; i < OBD_MONITOR_COUNT; i++) {
        monitors[i].name = OBD_MONITOR_NAMES[i];
        monitors[i].supported = supported[i];
        monitors[i].ready = ready[i];
    }
}

int obd_demo_dtcs_confirmed(char (*out)[6], int max_codes) {
    if(out == NULL || max_codes <= 0) return 0;
    int n = 0;
    if(n < max_codes) snprintf(out[n++], 6, "P0300");
    if(n < max_codes) snprintf(out[n++], 6, "P0303");
    return n;
}

int obd_demo_dtcs_pending(char (*out)[6], int max_codes) {
    if(out == NULL || max_codes <= 0) return 0;
    snprintf(out[0], 6, "P0303");
    return 1;
}

int obd_demo_dtcs_permanent(char (*out)[6], int max_codes) {
    (void)out;
    (void)max_codes;
    return 0;
}
