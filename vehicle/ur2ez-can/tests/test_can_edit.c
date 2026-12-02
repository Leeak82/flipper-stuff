/* test_can_edit.c — host tests for CAN live editing, window frames,
 * switch matching, and the demo-config separation rules.
 *
 * The UI-side separation (demo edits touch demo_cfg only, SD save
 * skipped in demo) is enforced in can_switches.c; the pure rules
 * tested here are: validation, duplicate names, display names,
 * reset, serialize/parse round-trip with NAME=/FUNC= and WIN
 * lines, window frame send gate, and switch matching.
 */
#include <stdio.h>
#include <string.h>

#include "can_logic.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond, msg)                                   \
    do {                                                   \
        checks++;                                          \
        if(!(cond)) {                                      \
            failures++;                                    \
            printf("FAIL: %s (line %d)\n", msg, __LINE__); \
        }                                                  \
    } while(0)

int main(void) {
    CanConfig cfg;
    can_config_defaults(&cfg);

    /* --- Defaults: 8 switches, slot 7 is Custom, NOT SET --- */
    CHECK(CAN_SWITCH_COUNT == 8, "8 switches");
    CHECK(strcmp(can_switch_name(7), "Custom") == 0, "slot 7 Custom");
    CHECK(cfg.sw[7].function == CanFuncCustom, "slot 7 function Custom");
    CHECK(cfg.sw[0].function == CanFuncLock, "slot 0 function Lock");
    CHECK(cfg.sw[2].function == CanFuncWindows, "slot 2 function Windows");
    CHECK(cfg.sw[7].configured == false, "slot 7 NOT SET");
    CHECK(cfg.win_up[CanWindowDriver].configured == false, "window up NOT SET");
    CHECK(cfg.win_down[CanWindowRearR].configured == false, "window down NOT SET");
    CHECK(strcmp(can_window_label(CanWindowDriver), "Driver") == 0, "window label Driver");
    CHECK(strcmp(can_window_label(CanWindowRearR), "Rear R") == 0, "window label Rear R");

    /* --- Display names: fixed until a live name is set --- */
    char disp[24];
    can_switch_display_name(&cfg.sw[0], 0, disp, sizeof(disp));
    CHECK(strcmp(disp, "Door Lock") == 0, "display fixed name");
    snprintf(cfg.sw[0].name, sizeof(cfg.sw[0].name), "My Lock");
    can_switch_display_name(&cfg.sw[0], 0, disp, sizeof(disp));
    CHECK(strcmp(disp, "My Lock") == 0, "display live name");

    /* --- Validation --- */
    CanConfig v;
    can_config_defaults(&v);
    v.sw[0].dlc = 0;
    CHECK(can_edit_validate(&v, 0) == CanEditOk, "DLC 0 = NOT SET, ok");
    v.sw[0].dlc = 2;
    v.sw[0].id = 0;
    CHECK(can_edit_validate(&v, 0) == CanEditBadId, "ID 0 rejected");
    v.sw[0].id = 0x800; /* too big for 11-bit */
    v.sw[0].ext = false;
    CHECK(can_edit_validate(&v, 0) == CanEditBadId, "11-bit overflow rejected");
    v.sw[0].ext = true;
    CHECK(can_edit_validate(&v, 0) == CanEditOk, "29-bit 0x800 ok");
    v.sw[0].id = 0x123;
    v.sw[0].ext = false;
    v.sw[0].dlc = 9;
    CHECK(can_edit_validate(&v, 0) == CanEditBadDlc, "DLC 9 rejected");
    v.sw[0].dlc = 2;
    v.sw[0].function = (CanFunction)99;
    CHECK(can_edit_validate(&v, 0) == CanEditBadFunction, "bad function rejected");
    v.sw[0].function = CanFuncLock;
    CHECK(can_edit_validate(&v, 0) == CanEditOk, "valid switch ok");
    /* Duplicate names. */
    snprintf(v.sw[0].name, sizeof(v.sw[0].name), "Windows Up");
    CHECK(can_edit_validate(&v, 0) == CanEditDupName, "dup fixed name rejected");
    snprintf(v.sw[1].name, sizeof(v.sw[1].name), "My Lock");
    snprintf(v.sw[0].name, sizeof(v.sw[0].name), "My Lock");
    CHECK(can_edit_validate(&v, 0) == CanEditDupName, "dup live name rejected");
    snprintf(v.sw[0].name, sizeof(v.sw[0].name), "Front Lock");
    CHECK(can_edit_validate(&v, 0) == CanEditOk, "unique name ok");
    CHECK(
        strcmp(can_edit_error_label(CanEditBadId), "Bad CAN ID (0 or out of range)") == 0,
        "error label BadId");

    /* --- Reset --- */
    can_switch_reset(&v, 0);
    CHECK(v.sw[0].configured == false, "reset unconfigures");
    CHECK(v.sw[0].id == 0 && v.sw[0].dlc == 0, "reset clears frame");
    CHECK(v.sw[0].name[0] == '\0', "reset clears name");
    CHECK(v.sw[0].function == CanFuncLock, "reset restores function");

    /* --- Serialize/parse round-trip with NAME=/FUNC= + WIN --- */
    CanConfig w;
    can_config_defaults(&w);
    w.sw[0].id = 0x123;
    w.sw[0].dlc = 2;
    w.sw[0].data[0] = 0x01;
    w.sw[0].data[1] = 0x00;
    w.sw[0].configured = true;
    snprintf(w.sw[0].name, sizeof(w.sw[0].name), "Front Lock");
    w.sw[0].function = CanFuncLock;
    w.sw[7].id = 0x18DAF101u;
    w.sw[7].ext = true;
    w.sw[7].dlc = 1;
    w.sw[7].data[0] = 0xAA;
    w.sw[7].configured = true;
    w.win_up[CanWindowDriver].id = 0x2F0;
    w.win_up[CanWindowDriver].dlc = 2;
    w.win_up[CanWindowDriver].data[0] = 0x01;
    w.win_up[CanWindowDriver].data[1] = 0x02;
    w.win_up[CanWindowDriver].configured = true;
    w.win_down[CanWindowRearL].id = 0x2F1;
    w.win_down[CanWindowRearL].dlc = 1;
    w.win_down[CanWindowRearL].data[0] = 0x03;
    w.win_down[CanWindowRearL].configured = true;
    char text[2048];
    CHECK(can_config_serialize(&w, text, sizeof(text)), "serialize ok");
    CHECK(strstr(text, "NAME=Front Lock") != NULL, "serialize NAME");
    CHECK(strstr(text, "FUNC=0") != NULL, "serialize FUNC");
    CHECK(strstr(text, "WIN0U") != NULL, "serialize WIN0U");
    CHECK(strstr(text, "WIN2D") != NULL, "serialize WIN2D");
    CanConfig w2;
    CHECK(can_config_parse(text, &w2), "parse ok");
    CHECK(w2.sw[0].id == 0x123 && w2.sw[0].configured, "parse switch 0");
    CHECK(strcmp(w2.sw[0].name, "Front Lock") == 0, "parse NAME");
    CHECK(w2.sw[0].function == CanFuncLock, "parse FUNC");
    CHECK(w2.sw[7].id == 0x18DAF101u && w2.sw[7].ext, "parse switch 7 29-bit");
    CHECK(w2.win_up[CanWindowDriver].id == 0x2F0, "parse WIN0U");
    CHECK(w2.win_up[CanWindowDriver].data[1] == 0x02, "parse WIN0U data");
    CHECK(w2.win_down[CanWindowRearL].id == 0x2F1, "parse WIN2D");
    /* Old files (no NAME/FUNC/WIN) still parse. */
    CanConfig old;
    CHECK(
        can_config_parse(
            "CAN-SWITCHES-V1\nTX=0\nBITRATE=500\nSOUND=1\nDEMO=0\n"
            "SW0 ID=00000123 EXT=0 DLC=2 DATA=01 00\n",
            &old),
        "old file parses");
    CHECK(old.sw[0].id == 0x123 && old.sw[0].configured, "old file switch 0");
    CHECK(old.sw[0].name[0] == '\0', "old file name empty");
    CHECK(old.sw[0].function == CanFuncLock, "old file function default");

    /* --- Window frame send gate (same rules as switches) --- */
    CanConfig g;
    can_config_defaults(&g);
    g.tx_enabled = true;
    CanSendReason r;
    CHECK(
        !can_frame_send_allowed(&g, &g.win_up[CanWindowDriver], true, &r) &&
            r == CanSendNotConfigured,
        "window not configured blocked");
    g.win_up[CanWindowDriver].id = 0x2F0;
    g.win_up[CanWindowDriver].dlc = 2;
    g.win_up[CanWindowDriver].configured = true;
    CHECK(can_frame_send_allowed(&g, &g.win_up[CanWindowDriver], true, &r), "window send ok");
    CHECK(
        !can_frame_send_allowed(&g, &g.win_up[CanWindowDriver], false, &r) && r == CanSendNotArmed,
        "window needs confirm");
    g.tx_enabled = false;
    CHECK(
        !can_frame_send_allowed(&g, &g.win_up[CanWindowDriver], true, &r) &&
            r == CanSendTxDisabled,
        "window TX off blocked");
    g.tx_enabled = true;
    g.demo = true;
    CHECK(
        !can_frame_send_allowed(&g, &g.win_up[CanWindowDriver], true, &r) && r == CanSendDemo,
        "window demo blocked");

    /* --- Switch matching (Switch Test) --- */
    CanConfig m;
    can_config_defaults(&m);
    m.sw[0].id = 0x123;
    m.sw[0].dlc = 2;
    m.sw[0].data[0] = 0x01;
    m.sw[0].data[1] = 0x00;
    m.sw[0].configured = true;
    m.sw[1].id = 0x123;
    m.sw[1].dlc = 2;
    m.sw[1].data[0] = 0x02;
    m.sw[1].data[1] = 0x00;
    m.sw[1].configured = true;
    uint8_t d1[2] = {0x01, 0x00};
    uint8_t d2[2] = {0x02, 0x00};
    uint8_t d3[2] = {0x03, 0x00};
    CHECK(can_switch_match(&m, 0x123, false, d1, 2) == 0, "match switch 0");
    CHECK(can_switch_match(&m, 0x123, false, d2, 2) == 1, "match switch 1");
    CHECK(can_switch_match(&m, 0x123, false, d3, 2) == -1, "no match unknown data");
    CHECK(can_switch_match(&m, 0x124, false, d1, 2) == -1, "no match unknown id");
    CHECK(can_switch_match(&m, 0x123, true, d1, 2) == -1, "no match wrong ext");
    CHECK(can_switch_match(&m, 0x123, false, d1, 1) == -1, "no match wrong dlc");

    if(failures == 0) {
        printf("All CAN edit logic tests passed (%d checks).\n", checks);
        return 0;
    }
    printf("CAN edit tests: %d FAILURES out of %d checks.\n", failures, checks);
    return 1;
}
