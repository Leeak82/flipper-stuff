/* Host tests for can_logic.c — plain gcc, no SDK. */
#include <stdio.h>
#include <string.h>

#include "can_logic.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                        \
    do {                                                   \
        checks++;                                          \
        if(!(cond)) {                                      \
            failures++;                                    \
            printf("FAIL line %d: %s\n", __LINE__, #cond); \
        }                                                  \
    } while(0)

int main(void) {
    /* Switch names: comfort only, 7 of them, none safety-critical. */
    CHECK(CAN_SWITCH_COUNT == 8);
    CHECK(strcmp(can_switch_name(0), "Door Lock") == 0);
    CHECK(strcmp(can_switch_name(1), "Door Unlock") == 0);
    CHECK(strcmp(can_switch_name(6), "Horn Beep") == 0);
    CHECK(strcmp(can_switch_name(7), "Custom") == 0);
    CHECK(strcmp(can_switch_name(8), "?") == 0);
    CHECK(strcmp(can_switch_name(-1), "?") == 0);

    /* ID validation. */
    CHECK(can_id_valid(0x7FF, false));
    CHECK(!can_id_valid(0x800, false));
    CHECK(!can_id_valid(0xFFF, false));
    CHECK(can_id_valid(0x1FFFFFFF, true));
    CHECK(!can_id_valid(0x20000000, true));
    CHECK(can_id_valid(0, false));

    /* Bitrate -> ELM327 protocol command. */
    char cmd[16];
    CHECK(can_bitrate_sp_cmd(500, false, cmd, sizeof(cmd)) && strcmp(cmd, "ATSP6") == 0);
    CHECK(can_bitrate_sp_cmd(250, false, cmd, sizeof(cmd)) && strcmp(cmd, "ATSP7") == 0);
    CHECK(can_bitrate_sp_cmd(125, false, cmd, sizeof(cmd)) && strcmp(cmd, "ATSP8") == 0);
    CHECK(can_bitrate_sp_cmd(500, true, cmd, sizeof(cmd)) && strcmp(cmd, "ATSPA") == 0);
    CHECK(can_bitrate_sp_cmd(250, true, cmd, sizeof(cmd)) && strcmp(cmd, "ATSPB") == 0);
    CHECK(can_bitrate_sp_cmd(125, true, cmd, sizeof(cmd)) && strcmp(cmd, "ATSPC") == 0);
    CHECK(!can_bitrate_sp_cmd(1000, false, cmd, sizeof(cmd)));
    CHECK(!can_bitrate_sp_cmd(1000, true, cmd, sizeof(cmd)));
    CHECK(!can_bitrate_sp_cmd(999, false, cmd, sizeof(cmd)));

    /* Hex parsing. */
    uint32_t v = 0;
    CHECK(can_hex_parse("123", &v) && v == 0x123);
    CHECK(can_hex_parse("0x18DB33F1", &v) && v == 0x18DB33F1u);
    CHECK(can_hex_parse("7e8", &v) && v == 0x7E8);
    CHECK(can_hex_parse("  1A ", &v) && v == 0x1A);
    CHECK(!can_hex_parse("", &v));
    CHECK(!can_hex_parse("ZZ", &v));
    CHECK(!can_hex_parse("12G", &v));
    CHECK(!can_hex_parse(NULL, &v));

    /* Formatting. */
    char buf[32];
    can_fmt_id(buf, sizeof(buf), 0x123, false);
    CHECK(strcmp(buf, "0x123") == 0);
    can_fmt_id(buf, sizeof(buf), 0x18DB33F1u, true);
    CHECK(strcmp(buf, "0x18DB33F1") == 0);
    uint8_t d[3] = {0x01, 0x00, 0xFF};
    can_fmt_data(buf, sizeof(buf), d, 3);
    CHECK(strcmp(buf, "01 00 FF") == 0);
    can_fmt_data(buf, sizeof(buf), d, 0);
    CHECK(strcmp(buf, "") == 0);

    /* Data byte parsing. */
    uint8_t out[8];
    CHECK(can_parse_data_bytes("01 00 FF", out, 8) == 3);
    CHECK(out[0] == 0x01 && out[2] == 0xFF);
    CHECK(can_parse_data_bytes("0100", out, 8) == 2);
    CHECK(can_parse_data_bytes("", out, 8) == 0);
    CHECK(can_parse_data_bytes("ZZ", out, 8) == -1);
    CHECK(can_parse_data_bytes("010", out, 8) == -1);
    CHECK(can_parse_data_bytes("01 02 03 04 05 06 07 08 09", out, 8) == -1);

    /* Frame building. */
    CanSwitchCfg sw;
    memset(&sw, 0, sizeof(sw));
    char hdr[24], dat[32];
    CHECK(!can_frame_build(&sw, hdr, sizeof(hdr), dat, sizeof(dat))); /* unconfigured */
    sw.configured = true;
    sw.id = 0x123;
    sw.ext = false;
    sw.dlc = 2;
    sw.data[0] = 0x01;
    sw.data[1] = 0x00;
    CHECK(can_frame_build(&sw, hdr, sizeof(hdr), dat, sizeof(dat)));
    CHECK(strcmp(hdr, "ATSH123") == 0);
    CHECK(strcmp(dat, "0100") == 0);
    sw.id = 0x18DB33F1u;
    sw.ext = true;
    CHECK(can_frame_build(&sw, hdr, sizeof(hdr), dat, sizeof(dat)));
    CHECK(strcmp(hdr, "ATSH18DB33F1") == 0);
    sw.id = 0x800; /* out of range for 11-bit */
    sw.ext = false;
    CHECK(!can_frame_build(&sw, hdr, sizeof(hdr), dat, sizeof(dat)));
    sw.id = 0x123;
    sw.dlc = 0;
    CHECK(!can_frame_build(&sw, hdr, sizeof(hdr), dat, sizeof(dat)));
    sw.dlc = 9;
    CHECK(!can_frame_build(&sw, hdr, sizeof(hdr), dat, sizeof(dat)));

    /* Safety gates: every refusal path. */
    CanConfig cfg;
    can_config_defaults(&cfg);
    CHECK(!cfg.tx_enabled && cfg.sound && !cfg.demo && cfg.bitrate_kbps == 500);
    CHECK(!cfg.sw[0].configured);
    CanSendReason reason = CanSendOk;
    /* 1. unconfigured -> no send, even armed + TX on */
    cfg.tx_enabled = true;
    CHECK(!can_send_allowed(&cfg, 0, true, &reason) && reason == CanSendNotConfigured);
    /* 2. configured, TX off -> no send */
    cfg.sw[0].configured = true;
    cfg.sw[0].id = 0x123;
    cfg.sw[0].dlc = 2;
    cfg.tx_enabled = false;
    CHECK(!can_send_allowed(&cfg, 0, true, &reason) && reason == CanSendTxDisabled);
    /* 3. TX on, not armed -> no send (needs confirm press) */
    cfg.tx_enabled = true;
    CHECK(!can_send_allowed(&cfg, 0, false, &reason) && reason == CanSendNotArmed);
    /* 4. demo -> no send */
    cfg.demo = true;
    CHECK(!can_send_allowed(&cfg, 0, true, &reason) && reason == CanSendDemo);
    cfg.demo = false;
    /* 5. 1M bitrate -> no send */
    cfg.bitrate_kbps = 1000;
    CHECK(!can_send_allowed(&cfg, 0, true, &reason) && reason == CanSendBitrateUnsupported);
    cfg.bitrate_kbps = 500;
    /* 6. all good -> send allowed */
    CHECK(can_send_allowed(&cfg, 0, true, &reason) && reason == CanSendOk);
    /* 7. bad index -> no send */
    CHECK(!can_send_allowed(&cfg, 99, true, &reason));
    CHECK(!can_send_allowed(NULL, 0, true, &reason));
    CHECK(strcmp(can_send_reason_label(CanSendNotConfigured), "NOT SET") == 0);
    CHECK(strcmp(can_send_reason_label(CanSendTxDisabled), "TX OFF") == 0);
    CHECK(strcmp(can_send_reason_label(CanSendDemo), "DEMO") == 0);
    CHECK(strcmp(can_send_reason_label(CanSendNotArmed), "OK AGAIN TO SEND") == 0);
    CHECK(strcmp(can_send_reason_label(CanSendBitrateUnsupported), "1M NOT SUPPORTED") == 0);

    /* Config serialize / parse round-trip. */
    can_config_defaults(&cfg);
    cfg.tx_enabled = true;
    cfg.bitrate_kbps = 250;
    cfg.sw[2].configured = true;
    cfg.sw[2].id = 0x2F0;
    cfg.sw[2].ext = false;
    cfg.sw[2].dlc = 3;
    cfg.sw[2].data[0] = 0x01;
    cfg.sw[2].data[1] = 0x02;
    cfg.sw[2].data[2] = 0x03;
    cfg.sw[5].configured = true;
    cfg.sw[5].id = 0x18DB33F1u;
    cfg.sw[5].ext = true;
    cfg.sw[5].dlc = 1;
    cfg.sw[5].data[0] = 0xAA;
    char text[1024];
    CHECK(can_config_serialize(&cfg, text, sizeof(text)));
    CanConfig cfg2;
    CHECK(can_config_parse(text, &cfg2));
    CHECK(cfg2.tx_enabled && cfg2.bitrate_kbps == 250 && cfg2.sound && !cfg2.demo);
    CHECK(
        cfg2.sw[2].configured && cfg2.sw[2].id == 0x2F0 && cfg2.sw[2].dlc == 3 &&
        cfg2.sw[2].data[1] == 0x02);
    CHECK(
        cfg2.sw[5].configured && cfg2.sw[5].id == 0x18DB33F1u && cfg2.sw[5].ext &&
        cfg2.sw[5].data[0] == 0xAA);
    CHECK(!cfg2.sw[0].configured && !cfg2.sw[1].configured);
    /* Parse tolerates junk / missing lines. */
    CanConfig cfg3;
    CHECK(can_config_parse("garbage\nTX=1\nSW0 ID=123 EXT=0 DLC=2 DATA=01 00\n", &cfg3));
    CHECK(cfg3.tx_enabled && cfg3.sw[0].configured && cfg3.sw[0].id == 0x123);
    CHECK(cfg3.bitrate_kbps == 500); /* default kept */
    CHECK(!can_config_parse(NULL, &cfg3));
    /* Tiny buffer refuses serialize. */
    char tiny[8];
    CHECK(!can_config_serialize(&cfg, tiny, sizeof(tiny)));

    /* Monitor line parsing (ELM327 ATMA output). */
    uint32_t mid = 0;
    bool mext = false;
    uint8_t mdata[8];
    uint8_t mdlc = 0;
    CHECK(can_parse_monitor_line("7E8 03 41 0C 1A F8", &mid, &mext, mdata, &mdlc));
    CHECK(mid == 0x7E8 && !mext && mdlc == 5 && mdata[0] == 0x03 && mdata[1] == 0x41);
    CHECK(can_parse_monitor_line("18DB33F1 02 01 00", &mid, &mext, mdata, &mdlc));
    CHECK(mid == 0x18DB33F1u && mext && mdlc == 3 && mdata[0] == 0x02 && mdata[2] == 0x00);
    CHECK(!can_parse_monitor_line(">", &mid, &mext, mdata, &mdlc));
    CHECK(!can_parse_monitor_line("", &mid, &mext, mdata, &mdlc));
    CHECK(!can_parse_monitor_line("NO DATA", &mid, &mext, mdata, &mdlc));
    CHECK(!can_parse_monitor_line("ZZ 01", &mid, &mext, mdata, &mdlc));
    CHECK(can_resp_is_error("NO DATA"));
    CHECK(can_resp_is_error("UNABLE TO CONNECT"));
    CHECK(can_resp_is_error("?"));
    CHECK(!can_resp_is_error("41 0C 1A F8"));

    if(failures == 0) {
        printf("All CAN Switches logic tests passed (%d checks).\n", checks);
        return 0;
    }
    printf("%d of %d checks FAILED.\n", failures, checks);
    return 1;
}
