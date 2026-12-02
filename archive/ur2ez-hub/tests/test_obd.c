/*
 * test_obd.c — host tests for obd_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I. -o /tmp/obd_logic_test tests/test_obd.c obd_logic.c
 *   /tmp/obd_logic_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "obd_logic.h"

static int failures = 0;

#define CHECK(cond, msg)                                   \
    do {                                                   \
        if(!(cond)) {                                      \
            printf("FAIL: %s (line %d)\n", msg, __LINE__); \
            failures++;                                    \
        }                                                  \
    } while(0)

int main(void) {
    /* PID formulas, incl. edges. */
    CHECK(obd_rpm(0x00, 0x00) == 0, "rpm 0");
    CHECK(obd_rpm(0x1A, 0xF8) == 1726, "rpm 41 0C 1A F8 -> 1726");
    CHECK(obd_rpm(0xFF, 0xFF) == 16383, "rpm max 16383");
    CHECK(obd_rpm(0x2E, 0xE0) == 3000, "rpm 3000");
    CHECK(obd_speed_kmh(0) == 0, "speed 0");
    CHECK(obd_speed_kmh(100) == 100, "speed 100");
    CHECK(obd_speed_kmh(255) == 255, "speed max");
    CHECK(obd_temp_c(0) == -40, "coolant -40 edge");
    CHECK(obd_temp_c(40) == 0, "coolant 0C");
    CHECK(obd_temp_c(130) == 90, "coolant 90C");
    CHECK(obd_temp_c(255) == 215, "coolant max 215");
    CHECK(obd_percent(0) == 0, "pct 0");
    CHECK(obd_percent(255) == 100, "pct 100");
    CHECK(obd_percent(128) == 50, "pct ~50");

    /* Unit conversions. */
    CHECK(obd_c_to_f(0) == 32, "0C=32F");
    CHECK(obd_c_to_f(100) == 212, "100C=212F");
    CHECK(obd_c_to_f(-40) == -40, "-40C=-40F");
    CHECK(obd_c_to_f(90) == 194, "90C=194F");
    CHECK(obd_kmh_to_mph(100) == 62, "100kmh=62mph");
    CHECK(obd_kmh_to_mph(0) == 0, "0kmh=0mph");
    CHECK(obd_mph_to_kmh(60) == 96, "60mph=96kmh");

    /* Bar scaling. */
    CHECK(obd_bar(0, 0, 8000, 100) == 0, "bar 0");
    CHECK(obd_bar(4000, 0, 8000, 100) == 50, "bar half");
    CHECK(obd_bar(8000, 0, 8000, 100) == 100, "bar full");
    CHECK(obd_bar(9000, 0, 8000, 100) == 100, "bar clamp high");
    CHECK(obd_bar(-5, 0, 8000, 100) == 0, "bar clamp low");
    CHECK(obd_bar(-40, -40, 215, 100) == 0, "bar coolant min");
    CHECK(obd_bar(215, -40, 215, 100) == 100, "bar coolant max");

    /* Mode 01 response parsing. */
    uint8_t a = 0, b = 0;
    CHECK(
        obd_parse_41("41 0C 1A F8", 0x0C, &a, &b) && a == 0x1A && b == 0xF8, "parse 41 0C 1A F8");
    CHECK(
        obd_parse_41("410C1AF8\r>", 0x0C, &a, &b) && a == 0x1A && b == 0xF8, "parse compact 410C");
    CHECK(
        obd_parse_41("41 0d 64", 0x0D, &a, &b) && a == 0x64 && b == 0,
        "parse single-byte speed, lowercase pid");
    CHECK(!obd_parse_41("41 0C 1A F8", 0x0D, &a, &b), "wrong pid rejected");
    CHECK(!obd_parse_41("NO DATA", 0x0C, &a, &b), "NO DATA rejected");
    CHECK(!obd_parse_41("", 0x0C, &a, &b), "empty rejected");
    CHECK(obd_rpm(0x1A, 0xF8) == 1726, "parsed rpm value");

    /* 4-byte parse (wideband O2, evap, monitor status). */
    uint8_t d4[4];
    int n4 = 0;
    CHECK(
        obd_parse_41x("41 24 80 00 40 00", 0x24, d4, &n4) && n4 == 4 && d4[0] == 0x80 &&
            d4[1] == 0x00 && d4[2] == 0x40 && d4[3] == 0x00,
        "parse 41x 4-byte");
    CHECK(!obd_parse_41x("41 24 80 00", 0x25, d4, &n4), "parse 41x wrong pid");

    /* Voltage parsing. */
    int v = 0;
    CHECK(obd_parse_voltage("12.6V", &v) && v == 126, "voltage 12.6V");
    CHECK(obd_parse_voltage("13V", &v) && v == 130, "voltage 13V");
    CHECK(obd_parse_voltage("ATRV\r12.6V\r>", &v) && v == 126, "voltage with ATRV junk");
    CHECK(!obd_parse_voltage("NO DATA", &v), "voltage NO DATA rejected");

    /* Error words. */
    CHECK(obd_resp_is_error("NO DATA"), "err NO DATA");
    CHECK(obd_resp_is_error("UNABLE TO CONNECT"), "err unable");
    CHECK(obd_resp_is_error("ERROR"), "err ERROR");
    CHECK(!obd_resp_is_error("41 0C 1A F8"), "good resp not error");
    CHECK(!obd_resp_is_error("ELM327 v2.1"), "ELM banner not error");

    /* DTC decode from bytes. */
    char code[6];
    obd_dtc_from_bytes(0x03, 0x00, code, sizeof(code));
    CHECK(strcmp(code, "P0300") == 0, "dtc P0300 from 03 00");
    obd_dtc_from_bytes(0x01, 0x71, code, sizeof(code));
    CHECK(strcmp(code, "P0171") == 0, "dtc P0171 from 01 71");
    obd_dtc_from_bytes(0x43, 0x00, code, sizeof(code));
    CHECK(strcmp(code, "C0300") == 0, "dtc C0300 letter C");
    obd_dtc_from_bytes(0x83, 0x00, code, sizeof(code));
    CHECK(strcmp(code, "B0300") == 0, "dtc B0300 letter B");
    obd_dtc_from_bytes(0xC3, 0x00, code, sizeof(code));
    CHECK(strcmp(code, "U0300") == 0, "dtc U0300 letter U");

    /* Mode 03 parsing. */
    char codes[8][6];
    int n = obd_parse_mode03("43 02 03 00 01 71", codes, 8);
    CHECK(n == 2, "mode03 count 2");
    CHECK(strcmp(codes[0], "P0300") == 0, "mode03 first P0300");
    CHECK(strcmp(codes[1], "P0171") == 0, "mode03 second P0171");
    CHECK(obd_parse_mode03("43 00", codes, 8) == 0, "mode03 zero codes");
    CHECK(obd_parse_mode03("43 01 00 00", codes, 8) == 0, "mode03 padding skipped");
    CHECK(obd_parse_mode03("41 0C 1A F8", codes, 8) == 0, "mode03 non-43 rejected");

    /* DTC lookup: present + absent. */
    ObdDtcInfo info;
    CHECK(
        obd_dtc_lookup("P0300", &info) && strstr(info.meaning, "Misfire") != NULL,
        "lookup P0300 misfire");
    CHECK(
        obd_dtc_lookup("P0171", &info) && strcmp(info.system, "Powertrain") == 0,
        "lookup P0171 powertrain");
    CHECK(
        obd_dtc_lookup("P0420", &info) && strstr(info.meaning, "Catalyst") != NULL,
        "lookup P0420 catalyst");
    CHECK(obd_dtc_lookup("U0100", &info), "lookup U0100 present");
    CHECK(obd_dtc_lookup("B0001", &info), "lookup B0001 present");
    CHECK(!obd_dtc_lookup("P9999", &info), "lookup absent P9999");
    CHECK(!obd_dtc_lookup("P2096", &info), "lookup P2096 absent (not in source DB)");

    /* Demo synthesis: bounded, warming, moving. */
    for(uint32_t t = 0; t < 600; t++) {
        int rpm = obd_demo_rpm(t);
        int spd = obd_demo_speed_kmh(t);
        int clt = obd_demo_coolant_c(t);
        CHECK(rpm >= 0 && rpm <= 6500, "demo rpm bounded");
        CHECK(spd >= 0 && spd <= 120, "demo speed bounded");
        CHECK(clt >= 20 && clt <= 100, "demo coolant bounded");
    }
    CHECK(obd_demo_coolant_c(0) == 20, "demo coolant cold start");
    CHECK(obd_demo_coolant_c(480) >= 90, "demo coolant warmed");
    CHECK(obd_demo_speed_kmh(0) == 0, "demo speed stopped at start");
    CHECK(obd_demo_rpm(0) == 750, "demo rpm idle at start");

    /* Init sequence sanity. */
    CHECK(OBD_INIT_CMD_COUNT == 7, "init 7 cmds");
    CHECK(strcmp(OBD_INIT_CMDS[0], "ATZ") == 0, "init first ATZ");
    CHECK(strcmp(OBD_INIT_CMDS[5], "ATSP0") == 0, "init ATSP0");
    CHECK(strcmp(OBD_INIT_CMDS[6], "0100") == 0, "init last 0100");

    /* --- New formulas (SAE J1979) --- */
    CHECK(obd_trim_x10(128) == 0, "trim 0 at 128");
    CHECK(obd_trim_x10(255) == 992, "trim +99.2 max");
    CHECK(obd_trim_x10(0) == -1000, "trim -100 min");
    CHECK(obd_fuel_pressure_kpa(0) == 0, "fuel pres 0");
    CHECK(obd_fuel_pressure_kpa(127) == 381, "fuel pres 381");
    CHECK(obd_maf_x10(0x01, 0x00) == 25, "maf 2.5 g/s");
    CHECK(obd_maf_x10(0xFF, 0xFF) == 6553, "maf max 655.3");
    CHECK(obd_timing_halfdeg(128) == 0, "timing 0 deg");
    CHECK(obd_timing_halfdeg(0) == -128, "timing -64 deg");
    CHECK(obd_o2_mv(0) == 0, "o2 0mV");
    CHECK(obd_o2_mv(255) == 1275, "o2 1.275V");
    CHECK(obd_o2_mv(90) == 450, "o2 0.45V");
    CHECK(obd_fuel_rail_rel_kpa(0xFF, 0xFF) == 5177, "rail rel max 5177");
    CHECK(obd_fuel_rail_kpa(0x01, 0xF4) == 5000, "rail dir 5000 kPa");
    CHECK(obd_lambda_x1000(0x80, 0x00) == 1000, "lambda 1.000");
    CHECK(obd_lambda_x1000(0x40, 0x00) == 500, "lambda 0.500");
    CHECK(obd_cat_temp_x10(0x01, 0x90) == 0, "cat temp 0C at raw 400");
    CHECK(obd_cat_temp_x10(0x09, 0x60) == 2000, "cat temp 200C");
    CHECK(obd_module_mv(0x30, 0xD4) == 12500, "module 12.5V");
    CHECK(obd_abs_load_x10(0xFF, 0xFF) == 257000, "abs load 25700% x10");
    CHECK(obd_eq_ratio_x1000(0x80, 0x00) == 1000, "eq ratio 1.000");
    CHECK(obd_inj_timing_x10(0x69, 0x00) == 0, "inj timing raw 26880 = 0");
    CHECK(obd_fuel_rate_x10(0x00, 0x28) == 20, "fuel rate 2.0 L/h");
    CHECK(obd_evap_pa(0x80, 0x00) == -8192, "evap pa signed min");
    CHECK(obd_evap_pa(0x7F, 0xFF) == 8191, "evap pa signed max");
    CHECK(obd_evap_abs_x10(0x4E, 0x20) == 1000, "evap abs 100.0 kPa");
    CHECK(obd_max_maf_x10(100) == 10000, "max maf 1000 g/s x10");
    CHECK(obd_egr_err_x10(128) == 0, "egr err 0");
    CHECK(obd_wr_o2_mv(0x20, 0x00) == 1000, "wr o2 1.0V");

    /* --- Support bitmasks --- */
    uint8_t sup[16] = {0};
    CHECK(obd_sup_fold_41("41 00 BE 3F A8 13", 0x00, sup), "sup fold 0100");
    CHECK(obd_pid_supported(sup, 0x01), "sup PID 01");
    CHECK(obd_pid_supported(sup, 0x0C), "sup PID 0C");
    CHECK(!obd_pid_supported(sup, 0x22), "sup PID 22 not in 0100");
    CHECK(obd_sup_fold_41("41 20 80 00 00 01", 0x20, sup), "sup fold 0120");
    CHECK(obd_pid_supported(sup, 0x21), "sup PID 21");
    CHECK(obd_pid_supported(sup, 0x40), "sup PID 40");
    CHECK(!obd_pid_supported(sup, 0x41), "sup PID 41 not yet");
    uint8_t msup[24] = {0};
    CHECK(obd_msup_fold_46("46 00 80 00 00 00", 0x00, msup), "msup fold 0600");
    CHECK(obd_mid_supported(msup, 0x01), "msup MID 01");
    CHECK(!obd_mid_supported(msup, 0xA1), "msup MID A1 not yet");
    CHECK(obd_msup_fold_46("46 A0 C0 00 00 00", 0xA0, msup), "msup fold 06A0");
    CHECK(obd_mid_supported(msup, 0xA1), "msup MID A1 now");
    CHECK(obd_mid_supported(msup, 0xA2), "msup MID A2 now");

    /* --- Monitor status (PID 01) --- */
    bool mil = false;
    int dtcs = -1;
    bool ci = false;
    ObdMonitor mons[OBD_MONITOR_COUNT];
    CHECK(
        obd_parse_monitor_status("41 01 81 07 65 05", &mil, &dtcs, &ci, mons), "monitor parse ok");
    CHECK(mil == true, "monitor MIL on");
    CHECK(dtcs == 1, "monitor 1 DTC");
    CHECK(ci == false, "monitor spark ignition");
    CHECK(mons[0].supported && mons[0].ready, "monitor misfire ready");
    CHECK(mons[1].supported && mons[1].ready, "monitor fuel ready");
    CHECK(mons[3].supported && !mons[3].ready, "monitor catalyst NOT ready");
    CHECK(mons[5].supported && !mons[5].ready, "monitor evap NOT ready");
    CHECK(!mons[6].supported, "monitor secondary air N/A");
    CHECK(!mons[7].supported, "monitor O2 sensor N/A in this reply");
    CHECK(mons[8].supported && mons[8].ready, "monitor O2 heater ready");
    CHECK(mons[9].supported && mons[9].ready, "monitor EGR ready");
    CHECK(
        !obd_parse_monitor_status("41 01 81 07", &mil, &dtcs, &ci, mons),
        "monitor short rejected");
    /* Diesel: B3 set, C0/C1 diesel names. */
    CHECK(
        obd_parse_monitor_status("41 01 01 0F 03 00", &mil, &dtcs, &ci, mons),
        "monitor diesel parse");
    CHECK(ci == true, "monitor diesel CI flag");
    CHECK(strcmp(mons[3].name, "NMHC Catalyst") == 0, "monitor diesel NMHC name");
    CHECK(mons[3].supported && mons[3].ready, "monitor diesel NMHC ready");

    /* --- Fuel system / labels --- */
    CHECK(strcmp(obd_fuel_sys_label(2), "Closed loop") == 0, "fuel sys CL label");
    CHECK(strcmp(obd_fuel_sys_label(8), "Open loop (fault)") == 0, "fuel sys fault label");
    CHECK(obd_fuel_sys_good_bad(2) == 1, "fuel sys CL good");
    CHECK(obd_fuel_sys_good_bad(8) == -1, "fuel sys fault bad");
    CHECK(obd_fuel_sys_good_bad(1) == 0, "fuel sys cold neutral");
    CHECK(strstr(obd_std_label(1), "CARB") != NULL, "std CARB");
    CHECK(strstr(obd_std_label(6), "EOBD") != NULL, "std EOBD");
    CHECK(strcmp(obd_fuel_type_label(1), "Gasoline") == 0, "fuel type gasoline");
    CHECK(strcmp(obd_fuel_type_label(4), "Diesel") == 0, "fuel type diesel");

    /* --- Mode 07 / 0A DTC parsing --- */
    n = obd_parse_mode_dtcs("47 01 03 03", 0x47, codes, 8);
    CHECK(n == 1 && strcmp(codes[0], "P0303") == 0, "mode07 P0303");
    n = obd_parse_mode_dtcs("4A 00", 0x4A, codes, 8);
    CHECK(n == 0, "mode0A zero codes");
    CHECK(obd_parse_mode_dtcs("43 01 03 03", 0x47, codes, 8) == 0, "mode07 wrong SID rejected");

    /* --- DTC -> sensor map --- */
    CHECK(obd_dtc_sensor("P0303") == OBD_D_MISFIRE, "dtc map P0303 misfire");
    CHECK(obd_dtc_sensor("P0171") == OBD_D_STFT1, "dtc map P0171 trim");
    CHECK(obd_dtc_sensor("P0101") == OBD_D_MAF, "dtc map P0101 MAF");
    CHECK(obd_dtc_sensor("P0105") == OBD_D_MAP, "dtc map P0105 MAP");
    CHECK(obd_dtc_sensor("P0115") == OBD_D_COOLANT, "dtc map P0115 coolant");
    CHECK(obd_dtc_sensor("P0130") == OBD_D_O2_B1S1, "dtc map P0130 O2");
    CHECK(obd_dtc_sensor("P0420") == OBD_D_CAT1, "dtc map P0420 cat");
    CHECK(obd_dtc_sensor("P0442") == OBD_D_PURGE, "dtc map P0442 evap");
    CHECK(obd_dtc_sensor("P0500") == OBD_D_SPEED, "dtc map P0500 speed");
    CHECK(obd_dtc_sensor("P0562") == OBD_D_BATTERY, "dtc map P0562 battery");
    CHECK(obd_dtc_sensor("P9999") == OBD_DIAG_COUNT, "dtc map P9999 none");
    CHECK(obd_dtc_sensor("C1234") == OBD_DIAG_COUNT, "dtc map C-code none");

    /* --- Mode 06 parsing + misfire --- */
    ObdMode06Rec recs[8];
    n = obd_parse_mode06("46 A2 0C 24 00 07 00 00 00 FF A3 0C 24 00 00 00 00 00 FF", recs, 8);
    CHECK(n == 2, "mode06 2 records");
    CHECK(
        recs[0].mid == 0xA2 && recs[0].tid == 0x0C && recs[0].uasid == 0x24, "mode06 rec0 fields");
    CHECK(recs[0].value == 7 && recs[0].min_v == 0 && recs[0].max_v == 255, "mode06 rec0 values");
    CHECK(obd_mode06_pass(&recs[0]), "mode06 rec0 pass");
    uint16_t counts[OBD_MISFIRE_MAX_CYL];
    int found = obd_misfire_counts(recs, n, counts);
    CHECK(found == 2, "misfire 2 cylinders with data");
    CHECK(counts[0] == 7 && counts[1] == 0, "misfire cyl1=7 cyl2=0");
    n = obd_parse_mode06("46 A4 0B 24 00 03 00 00 00 FF", recs, 8);
    CHECK(n == 1, "mode06 ewma 1 record");
    found = obd_misfire_counts(recs, n, counts);
    CHECK(found == 1 && counts[2] == 3, "misfire EWMA fallback cyl3=3");
    CHECK(obd_parse_mode06("41 0C 1A F8", recs, 8) == 0, "mode06 non-46 rejected");
    CHECK(obd_parse_mode06("46 A2 0C", recs, 8) == 0, "mode06 short rejected");
    ObdMode06Rec fail_rec = {0xA2, 0x0C, 0x24, 300, 0, 255};
    CHECK(!obd_mode06_pass(&fail_rec), "mode06 over max fails");

    /* --- Mode 09 vehicle info --- */
    char vin[18];
    CHECK(
        obd_parse_vin(
            "49 02 01 31 48 47 43 4D 38 32 36 33 33 41 31 32 33 34 35 36", vin, sizeof(vin)) &&
            strcmp(vin, "1HGCM82633A123456") == 0,
        "vin parse");
    CHECK(!obd_parse_vin("49 02 01 31 48", vin, sizeof(vin)), "vin short rejected");
    char calid[17];
    CHECK(
        obd_parse_calid(
            "49 04 01 34 35 36 37 38 39 30 31 32 33 34 35 36 37 38 39", calid, sizeof(calid)) &&
            strcmp(calid, "4567890123456789") == 0,
        "calid parse");
    char cvn[9];
    CHECK(
        obd_parse_cvn("49 06 01 12 34 56 78", cvn, sizeof(cvn)) && strcmp(cvn, "12345678") == 0,
        "cvn parse");
    char ecu[21];
    CHECK(
        obd_parse_ecu_name(
            "49 0A 01 45 43 55 2D 4F 4E 45 20 20 20 20 20 20 20 20 20 20 20 20 20",
            ecu,
            sizeof(ecu)) &&
            strncmp(ecu, "ECU-ONE", 7) == 0,
        "ecu name parse");
    uint8_t isup[4] = {0};
    CHECK(obd_parse_info_support("49 00 FF 00 00 00", isup), "info support parse");
    CHECK(obd_info_supported(isup, 2), "info VIN supported");
    CHECK(!obd_info_supported(isup, 9), "info 09 not supported");
    uint8_t d62[4];
    int n62 = 0;
    CHECK(
        obd_parse_62("62 F4 0A 12 34", 0xF40A, d62, &n62) && n62 == 2 && d62[0] == 0x12,
        "mode22 parse");
    CHECK(!obd_parse_62("62 F4 0A 12 34", 0xF40B, d62, &n62), "mode22 wrong DID rejected");

    /* --- Mode 04 clear gate --- */
    CHECK(obd_clear_resp_ok("44"), "clear resp 44 ok");
    CHECK(!obd_clear_resp_ok("7F 04 22"), "clear resp negative not ok");
    CHECK(!obd_clear_resp_ok("NO DATA"), "clear resp NO DATA not ok");
    ObdClearState cs = ObdClearIdle;
    CHECK(obd_clear_next(cs, 0) == ObdClearArmed, "clear idle->armed");
    cs = obd_clear_next(cs, 0);
    CHECK(obd_clear_next(cs, 0) == ObdClearConfirmed, "clear armed->confirmed");
    cs = obd_clear_next(cs, 0);
    CHECK(obd_clear_next(cs, 0) == ObdClearSent, "clear confirmed->sent");
    CHECK(obd_clear_may_send(ObdClearSent), "clear may send in Sent");
    CHECK(!obd_clear_may_send(ObdClearConfirmed), "clear may not send in Confirmed");
    cs = obd_clear_next(ObdClearSent, 1);
    CHECK(cs == ObdClearSent, "clear Back in Sent does nothing");
    CHECK(obd_clear_next(ObdClearSent, 2) == ObdClearDone, "clear sent+ok->done");
    CHECK(obd_clear_next(ObdClearSent, 3) == ObdClearFailed, "clear sent+bad->failed");
    CHECK(obd_clear_next(ObdClearDone, 0) == ObdClearIdle, "clear done->idle");
    CHECK(obd_clear_next(ObdClearArmed, 1) == ObdClearIdle, "clear armed+back->idle");
    CHECK(obd_clear_next(ObdClearConfirmed, 1) == ObdClearIdle, "clear confirmed+back->idle");

    /* --- Diagnostics table --- */
    CHECK(OBD_DIAG_COUNT == 81, "diag table 81 items");
    for(int i = 0; i < OBD_DIAG_COUNT; i++) {
        CHECK(
            OBD_DIAG_ITEMS[i].name != NULL && OBD_DIAG_ITEMS[i].name[0] != '\0',
            "diag item has a name");
        CHECK(strlen(OBD_DIAG_ITEMS[i].name) <= 13, "diag name fits screen");
    }
    CHECK(OBD_DIAG_ITEMS[OBD_D_RPM].pid == 0x0C, "diag RPM pid");
    CHECK(OBD_DIAG_ITEMS[OBD_D_OIL_PRESS].kind == OBD_DIAG_INFO, "diag oil press is INFO");
    CHECK(OBD_DIAG_ITEMS[OBD_D_INJECTOR].kind == OBD_DIAG_INFO, "diag injector is INFO");
    CHECK(OBD_DIAG_ITEMS[OBD_D_MISFIRE].kind == OBD_DIAG_LIST, "diag misfire is LIST");
    CHECK(OBD_DIAG_ITEMS[OBD_D_READINESS].kind == OBD_DIAG_SCREEN, "diag readiness is SCREEN");

    /* --- obd_diag_compute spot checks --- */
    int32_t out = 0;
    uint8_t raw2[2] = {0x1A, 0xF8};
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_RPM], raw2, 2, &out) && out == 1726, "compute RPM");
    uint8_t raw1[1] = {130};
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_COOLANT], raw1, 1, &out) && out == 90,
        "compute coolant");
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_STFT1], raw1, 1, &out) && out == 15,
        "compute STFT x10");
    uint8_t rawmaf[2] = {0x01, 0x00};
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_MAF], rawmaf, 2, &out) && out == 25,
        "compute MAF x10");
    uint8_t rawr[2] = {0x01, 0xF4};
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_RAIL_DIR], rawr, 2, &out) && out == 5000,
        "compute rail dir");
    uint8_t rawl[2] = {0x80, 0x00};
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_WR_B1S1], rawl, 2, &out) && out == 1000,
        "compute lambda");
    uint8_t rawc[2] = {0x09, 0x60};
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_CAT1], rawc, 2, &out) && out == 2000,
        "compute cat temp");
    uint8_t rawe[2] = {0x80, 0x00};
    CHECK(
        obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_EVAP_PRES], rawe, 2, &out) && out == -8192,
        "compute evap signed");
    CHECK(
        !obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_INJECTOR], raw1, 1, &out),
        "compute INFO item fails");
    CHECK(!obd_diag_compute(&OBD_DIAG_ITEMS[OBD_D_RPM], raw1, 1, &out), "compute RPM needs 2B");

    /* --- WARN + health --- */
    CHECK(obd_diag_warn(&OBD_DIAG_ITEMS[OBD_D_COOLANT], 111), "warn coolant 111C");
    CHECK(!obd_diag_warn(&OBD_DIAG_ITEMS[OBD_D_COOLANT], 90), "no warn coolant 90C");
    CHECK(obd_diag_warn(&OBD_DIAG_ITEMS[OBD_D_STFT1], 150), "warn STFT 15%");
    CHECK(!obd_diag_warn(&OBD_DIAG_ITEMS[OBD_D_STFT1], 50), "no warn STFT 5%");
    CHECK(obd_diag_warn(&OBD_DIAG_ITEMS[OBD_D_O2_B1S1], 1200), "warn O2 1.2V");
    CHECK(!obd_diag_warn(&OBD_DIAG_ITEMS[OBD_D_O2_B1S1], 500), "no warn O2 0.5V");
    CHECK(!obd_diag_warn(&OBD_DIAG_ITEMS[OBD_D_RPM], 9000), "RPM has no warn range");
    const ObdDiagItem* cool = &OBD_DIAG_ITEMS[OBD_D_COOLANT];
    CHECK(obd_sensor_health(cool, 90, true, true, false, false) == 1, "health GOOD coolant");
    CHECK(obd_sensor_health(cool, 120, true, true, false, false) == -1, "health BAD hot coolant");
    CHECK(
        obd_sensor_health(cool, 90, false, true, false, false) == 0, "health UNKNOWN unsupported");
    CHECK(obd_sensor_health(cool, 90, true, false, false, false) == 0, "health UNKNOWN no value");
    CHECK(obd_sensor_health(cool, 90, true, true, true, false) == -1, "health BAD with DTC");
    CHECK(obd_sensor_health(cool, 90, true, true, false, true) == -1, "health BAD with M06 fail");

    /* --- Format --- */
    char fb[16];
    CHECK(
        obd_diag_format(&OBD_DIAG_ITEMS[OBD_D_MAF], 1234, fb, sizeof(fb)) &&
            strcmp(fb, "123.4") == 0,
        "format 123.4");
    CHECK(
        obd_diag_format(&OBD_DIAG_ITEMS[OBD_D_STFT1], -125, fb, sizeof(fb)) &&
            strcmp(fb, "-12.5") == 0,
        "format -12.5");
    CHECK(
        obd_diag_format(&OBD_DIAG_ITEMS[OBD_D_O2_B1S1], 450, fb, sizeof(fb)) &&
            strcmp(fb, "0.450") == 0,
        "format 0.450");
    CHECK(
        obd_diag_format(&OBD_DIAG_ITEMS[OBD_D_RPM], 1726, fb, sizeof(fb)) &&
            strcmp(fb, "1726") == 0,
        "format int");

    /* --- Toggle mask --- */
    uint8_t mask[OBD_DIAG_MASK_BYTES];
    obd_diag_all(mask, false);
    CHECK(obd_diag_on_count(mask) == 0, "mask all off count 0");
    obd_diag_set(mask, OBD_D_RPM, true);
    CHECK(obd_diag_is_on(mask, OBD_D_RPM), "mask RPM on");
    CHECK(!obd_diag_is_on(mask, OBD_D_SPEED), "mask speed off");
    obd_diag_all(mask, true);
    CHECK(obd_diag_on_count(mask) == OBD_DIAG_COUNT, "mask all on count");
    obd_diag_default_mask(mask);
    CHECK(obd_diag_is_on(mask, OBD_D_RPM), "default RPM on");
    CHECK(obd_diag_is_on(mask, OBD_D_READINESS), "default readiness on");
    CHECK(obd_diag_is_on(mask, OBD_D_MISFIRE), "default misfire on");
    CHECK(obd_diag_is_on(mask, OBD_D_HEALTH), "default health on");
    CHECK(!obd_diag_is_on(mask, OBD_D_O2_B3S1), "default O2 B3S1 off");
    CHECK(!obd_diag_is_on(mask, OBD_D_INJECTOR), "default injector off");
    CHECK(obd_diag_on_count(mask) == 15, "default on count 15");

    /* --- Custom PID --- */
    ObdCustomPid cp;
    obd_custom_defaults(&cp);
    CHECK(!cp.enabled && cp.mode == 1, "custom defaults");
    cp.enabled = true;
    cp.mode = 1;
    cp.pid = 0x0B;
    cp.formula = OBD_CF_A;
    char cmd[16];
    CHECK(obd_custom_cmd(&cp, cmd, sizeof(cmd)) && strcmp(cmd, "01 0B") == 0, "custom cmd 01");
    CHECK(obd_custom_compute(&cp, 120, 0, &out) && out == 120, "custom A");
    cp.formula = OBD_CF_A_MINUS40;
    CHECK(obd_custom_compute(&cp, 130, 0, &out) && out == 90, "custom A-40");
    cp.formula = OBD_CF_TWO_BYTE_DIV100;
    CHECK(obd_custom_compute(&cp, 0x01, 0x00, &out) && out == 2, "custom /100");
    cp.mode = 0x22;
    cp.pid = 0xF40A;
    CHECK(obd_custom_cmd(&cp, cmd, sizeof(cmd)) && strcmp(cmd, "22 F40A") == 0, "custom cmd 22");
    cp.mode = 0x33;
    CHECK(!obd_custom_cmd(&cp, cmd, sizeof(cmd)), "custom bad mode rejected");
    cp.formula = 99;
    CHECK(!obd_custom_compute(&cp, 0, 0, &out), "custom bad formula rejected");

    /* --- Serialize / parse round-trip --- */
    obd_diag_default_mask(mask);
    ObdCustomPid cp2;
    obd_custom_defaults(&cp2);
    cp2.enabled = true;
    cp2.mode = 0x22;
    cp2.pid = 0xF40A;
    cp2.formula = OBD_CF_TWO_BYTE_DIV100;
    snprintf(cp2.label, sizeof(cp2.label), "OilPress");
    char ser[256];
    CHECK(obd_diag_serialize(mask, &cp2, ser, sizeof(ser)), "diag serialize ok");
    uint8_t mask2[OBD_DIAG_MASK_BYTES];
    ObdCustomPid cp3;
    obd_diag_all(mask2, true);
    obd_custom_defaults(&cp3);
    CHECK(obd_diag_parse(ser, mask2, &cp3), "diag parse ok");
    CHECK(memcmp(mask, mask2, OBD_DIAG_MASK_BYTES) == 0, "diag mask round-trip");
    CHECK(cp3.enabled && cp3.mode == 0x22 && cp3.pid == 0xF40A, "diag custom round-trip mode/pid");
    CHECK(cp3.formula == OBD_CF_TWO_BYTE_DIV100, "diag custom round-trip formula");
    CHECK(strcmp(cp3.label, "OilPress") == 0, "diag custom round-trip label");
    /* Corrupt / partial input keeps current values. */
    uint8_t mask3[OBD_DIAG_MASK_BYTES];
    obd_diag_all(mask3, false);
    CHECK(obd_diag_parse("garbage\nON=ZZ\n", mask3, &cp3), "diag parse garbage tolerated");
    CHECK(obd_diag_on_count(mask3) == 0, "diag garbage mask unchanged");
    CHECK(!obd_diag_parse(NULL, mask3, &cp3), "diag parse NULL rejected");

    /* --- Odometer (PID 0xA6) + swap tracker --- */
    CHECK(obd_odometer_tenths_km(0x00, 0x01, 0xE2, 0x40) == 123456, "odo raw 12345.6 km");
    CHECK(obd_odometer_tenths_km(0x00, 0x00, 0x00, 0x00) == 0, "odo zero");
    CHECK(obd_km_x10_to_miles_x10(123456) == 76711, "odo 12345.6 km = 7671.1 mi");
    CHECK(obd_km_x10_to_miles_x10(0) == 0, "odo miles zero");
    CHECK(obd_swap_engine_miles(142500, 141260, 0) == 1240, "swap new motor 1240 mi");
    CHECK(obd_swap_engine_miles(100000, 100000, 5000) == 5000, "swap donor motor 5000 mi");
    CHECK(obd_swap_engine_miles(99999, 100000, 0) == -1, "swap chassis < install invalid");
    CHECK(obd_swap_engine_miles(-1, 100000, 0) == -1, "swap negative chassis invalid");
    CHECK(obd_swap_engine_miles(100000, 100000, -5) == -1, "swap negative engine invalid");
    ObdSwap sw;
    obd_swap_defaults(&sw);
    CHECK(!sw.set, "swap defaults unset");
    snprintf(sw.date, sizeof(sw.date), "2026-11-01");
    sw.chassis_install_mi = 141260;
    sw.engine_start_mi = 0;
    sw.set = true;
    char swser[128];
    CHECK(obd_swap_serialize(&sw, swser, sizeof(swser)), "swap serialize ok");
    ObdSwap sw2;
    obd_swap_defaults(&sw2);
    CHECK(obd_swap_parse(swser, &sw2), "swap parse ok");
    CHECK(sw2.set && strcmp(sw2.date, "2026-11-01") == 0, "swap date round-trip");
    CHECK(sw2.chassis_install_mi == 141260 && sw2.engine_start_mi == 0, "swap miles round-trip");
    CHECK(!obd_swap_parse(NULL, &sw2), "swap parse NULL rejected");
    CHECK(!obd_swap_serialize(NULL, swser, sizeof(swser)), "swap serialize NULL rejected");

    /* --- Sale Sheet + cluster-correction gate --- */
    char sheet[1024];
    CHECK(
        obd_sale_sheet_build(
            "1HGCM82633A123456", 142500, 1240, "2026-11-01", 0, NULL, sheet, sizeof(sheet)),
        "sale sheet build ok");
    CHECK(strstr(sheet, "142500 mi") != NULL, "sale sheet chassis miles");
    CHECK(strstr(sheet, "1240 mi") != NULL, "sale sheet engine miles");
    CHECK(strstr(sheet, "Engine replaced on 2026-11-01") != NULL, "sale sheet swap line");
    CHECK(strstr(sheet, "NOT the engine mileage") != NULL, "sale sheet chassis note");
    CHECK(
        obd_sale_sheet_build("1HGCM82633A123456", 90000, -1, "", 0, NULL, sheet, sizeof(sheet)) &&
            strstr(sheet, "No engine swap recorded") != NULL,
        "sale sheet no-swap line");
    CHECK(
        obd_sale_sheet_build("1HGCM82633A123456", -1, -1, "", 0, NULL, sheet, sizeof(sheet)) &&
            strstr(sheet, "NO DATA") != NULL,
        "sale sheet chassis NO DATA");
    CHECK(
        obd_sale_sheet_build(
            "1HGCM82633A123456",
            142500,
            1240,
            "2026-11-01",
            0,
            "CLUSTER: replaced, true 142500 mi verified.",
            sheet,
            sizeof(sheet)) &&
            strstr(sheet, "CLUSTER: replaced") != NULL,
        "sale sheet cluster note");
    char tiny[16];
    CHECK(
        !obd_sale_sheet_build("VIN", 1, 1, "2026-01-01", 0, NULL, tiny, sizeof(tiny)),
        "sale sheet tiny buffer rejected");
    CHECK(obd_cluster_correct_allowed(true, 142500), "cluster gate verified true allowed");
    CHECK(!obd_cluster_correct_allowed(false, 142500), "cluster gate unverified denied");
    CHECK(!obd_cluster_correct_allowed(true, 0), "cluster gate zero denied");
    CHECK(!obd_cluster_correct_allowed(true, -5), "cluster gate negative denied");

    /* --- Swap record: cluster reading round-trip --- */
    ObdSwap sw5;
    obd_swap_defaults(&sw5);
    sw5.set = true;
    snprintf(sw5.date, sizeof(sw5.date), "2026-11-01");
    sw5.chassis_install_mi = 141260;
    sw5.engine_start_mi = 0;
    sw5.cluster_reads_mi = 0;
    char swtext[128];
    CHECK(obd_swap_serialize(&sw5, swtext, sizeof(swtext)), "swap serialize ok");
    CHECK(strstr(swtext, "CLUSTER=0") != NULL, "swap serialize cluster");
    ObdSwap sw6;
    obd_swap_defaults(&sw6);
    CHECK(obd_swap_parse(swtext, &sw6), "swap parse ok");
    CHECK(sw6.cluster_reads_mi == 0, "swap parse cluster 0");
    CHECK(sw6.chassis_install_mi == 141260, "swap parse chassis");
    ObdSwap sw7;
    obd_swap_defaults(&sw7);
    CHECK(
        obd_swap_parse(
            "ODO-SWAP-V1\nDATE=2026-01-15\nCHASSIS=90000\nENGINE=45000\nCLUSTER=12345\n", &sw7),
        "swap parse with cluster");
    CHECK(sw7.cluster_reads_mi == 12345, "swap parse cluster 12345");
    CHECK(sw7.engine_start_mi == 45000, "swap parse donor engine start");

    /* --- Demo values --- */
    for(uint32_t t = 0; t < 600; t++) {
        for(int i = 0; i < OBD_DIAG_COUNT; i++) {
            int32_t dv = 0;
            if(!obd_demo_value(i, t, &dv)) continue;
            const ObdDiagItem* it = &OBD_DIAG_ITEMS[i];
            if(it->kind != OBD_DIAG_READ && it->kind != OBD_DIAG_HEALTH) continue;
            CHECK(dv >= it->bar_min && dv <= it->bar_max, "demo value inside bar range");
        }
    }
    CHECK(obd_demo_value(OBD_D_O2_B1S2, 100, &out) && out == 700, "demo O2 B1S2 stuck 700");
    CHECK(obd_demo_value(OBD_D_EGR_ERR, 100, &out) && out == 620, "demo EGR err 62% BAD");
    CHECK(!obd_demo_value(OBD_D_O2_B3S1, 100, &out), "demo O2 B3S1 unsupported");
    CHECK(!obd_demo_value(OBD_D_HYB_BATT, 100, &out), "demo hybrid batt unsupported");
    CHECK(!obd_demo_value(OBD_D_INJECTOR, 100, &out), "demo injector no value");
    uint16_t dm[OBD_MISFIRE_MAX_CYL];
    obd_demo_misfire(dm);
    CHECK(dm[2] == 7 && dm[0] == 0 && dm[7] == 0, "demo misfire cyl3=7");
    ObdMonitor dmons[OBD_MONITOR_COUNT];
    obd_demo_readiness(dmons);
    CHECK(dmons[0].supported && dmons[0].ready, "demo readiness misfire ready");
    CHECK(dmons[3].supported && !dmons[3].ready, "demo readiness catalyst NOT ready");
    CHECK(!dmons[6].supported, "demo readiness secondary air N/A");
    char dc[8][6];
    CHECK(obd_demo_dtcs_confirmed(dc, 8) == 2, "demo confirmed 2");
    CHECK(strcmp(dc[0], "P0300") == 0 && strcmp(dc[1], "P0303") == 0, "demo confirmed codes");
    CHECK(obd_demo_dtcs_pending(dc, 8) == 1 && strcmp(dc[0], "P0303") == 0, "demo pending P0303");
    CHECK(obd_demo_dtcs_permanent(dc, 8) == 0, "demo permanent none");

    if(failures == 0) {
        printf("All OBD logic tests passed.\n");
        return 0;
    }
    printf("%d test(s) FAILED.\n", failures);
    return 1;
}
