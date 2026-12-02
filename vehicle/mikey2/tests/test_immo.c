/*
 * test_mikey2.c — host tests for mikey2_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I. -o /tmp/mikey2_logic_test tests/test_mikey2.c mikey2_logic.c
 *   /tmp/mikey2_logic_test
 *
 * Covers the safety-critical promises, not just the happy path:
 *  - PIN: 4-6 digits only, no default, masked display never leaks a digit
 *  - result log: the record builder takes no PIN and its output is
 *    asserted PIN-free (a profile file may hold the PIN; the log never does)
 *  - UDS: standard frames byte-exact, responses parsed incl. NRCs + seed
 *  - support table: Chrysler live = NO, Generic UDS = diagnostic only
 *  - guided procedures: step order + documented timings
 *  - one key send per session, no retry
 */
#include <stdio.h>
#include <string.h>

#include "mikey2_logic.h"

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
    /* --- PIN validation: 4-6 digits, nothing else. No default. --- */
    CHECK(mikey2_pin_valid("1234"));
    CHECK(mikey2_pin_valid("8084"));
    CHECK(mikey2_pin_valid("123456"));
    CHECK(!mikey2_pin_valid(""));
    CHECK(!mikey2_pin_valid("123"));
    CHECK(!mikey2_pin_valid("1234567"));
    CHECK(!mikey2_pin_valid("12a4"));
    CHECK(!mikey2_pin_valid(" 1234"));
    CHECK(!mikey2_pin_valid("1234 "));
    CHECK(!mikey2_pin_valid(NULL));

    /* Masked display never contains a PIN digit. */
    char mask[16];
    mikey2_pin_mask(mask, sizeof(mask), 4);
    CHECK(strcmp(mask, "****") == 0);
    mikey2_pin_mask(mask, sizeof(mask), 6);
    CHECK(strcmp(mask, "******") == 0);
    CHECK(strstr(mask, "1") == NULL);

    /* --- Support table: the honest limits. --- */
    const Mikey2Support* skim = mikey2_support(Mikey2MakeChryslerSkim);
    CHECK(skim != NULL && skim->live == Mikey2LiveNo);
    CHECK(skim->guide == Mikey2GuideCustomerLearn);
    CHECK(skim->pin_read == Mikey2PinReadBench); /* bench EEPROM only */
    const Mikey2Support* win = mikey2_support(Mikey2MakeChryslerWin);
    CHECK(win != NULL && win->live == Mikey2LiveNo);
    CHECK(win->guide == Mikey2GuideCustomerLearn);
    CHECK(win->pin_read == Mikey2PinReadObdTool); /* commercial tool only */
    const Mikey2Support* gm = mikey2_support(Mikey2MakeGmPasskey);
    CHECK(gm != NULL && gm->live == Mikey2LiveNo);
    CHECK(gm->guide == Mikey2GuideGmRelearn30);
    CHECK(gm->pin_read == Mikey2PinReadNone); /* no PIN at all */
    const Mikey2Support* uds = mikey2_support(Mikey2MakeGenericUds);
    CHECK(uds != NULL && uds->live == Mikey2LiveDiag);
    CHECK(uds->guide == Mikey2GuideNone);
    CHECK(uds->pin_read == Mikey2PinReadNone);
    CHECK(strcmp(mikey2_pin_read_label(Mikey2PinReadBench), "PIN read: bench EEPROM") == 0);
    CHECK(strcmp(mikey2_pin_read_label(Mikey2PinReadObdTool), "PIN read: OBD tool") == 0);
    CHECK(strcmp(mikey2_pin_read_label(Mikey2PinReadNone), "PIN read: none") == 0);

    /* --- Why guessing does not work: the math, in code. --- */
    CHECK(mikey2_pin_combos(4) == 10000);
    CHECK(mikey2_pin_combos(6) == 1000000);
    CHECK(MIKEY2_PIN_LOCKOUT_ATTEMPTS == 3);
    CHECK(MIKEY2_PIN_LOCKOUT_MIN == 60);
    /* 10,000 guesses at 3 per lockout-hour is 3,334 lockout-hours:
     * guessing cannot work, whatever the per-attempt speed. */
    CHECK(mikey2_pin_combos(4) / MIKEY2_PIN_LOCKOUT_ATTEMPTS > 3000);
    char noguess[1800];
    mikey2_no_guess_text(noguess, sizeof(noguess));
    CHECK(strstr(noguess, "10,000") != NULL);
    CHECK(strstr(noguess, "3 wrong") != NULL);
    CHECK(strstr(noguess, "1-hour") != NULL);
    CHECK(strstr(noguess, "no guessing mode") != NULL);
    CHECK(strstr(noguess, "endorsement") != NULL);
    /* The warning never contains a PIN-looking secret: it holds no
     * digits that could be mistaken for a PIN (it names 10,000,
     * 3, 1-hour, $200, $15-20 — counts and prices, not a PIN). */
    CHECK(strstr(noguess, "8084") == NULL);
    CHECK(mikey2_support(Mikey2MakeCount) == NULL);
    CHECK(strcmp(mikey2_make_label(Mikey2MakeChryslerWin), "Chrysler WIN/RFH (CAN)") == 0);

    /* --- Profile: serialize/parse round-trip, filename safety. --- */
    Mikey2Profile p;
    mikey2_profile_init(&p);
    p.make = Mikey2MakeChryslerWin;
    snprintf(p.model, sizeof(p.model), "Ram 1500");
    p.year = 2012;
    snprintf(p.pin, sizeof(p.pin), "8084");
    p.has_pin = true;
    snprintf(p.name, sizeof(p.name), "Ram 1500");
    CHECK(mikey2_profile_complete(&p));
    char ser[256];
    CHECK(mikey2_profile_serialize(&p, ser, sizeof(ser)));
    CHECK(strstr(ser, "pin=8084") != NULL); /* profile file holds the PIN */
    Mikey2Profile q;
    CHECK(mikey2_profile_parse(ser, &q));
    CHECK(q.make == Mikey2MakeChryslerWin);
    CHECK(strcmp(q.model, "Ram 1500") == 0);
    CHECK(q.year == 2012);
    CHECK(strcmp(q.pin, "8084") == 0 && q.has_pin);
    char title[64];
    mikey2_profile_title(title, sizeof(title), &p);
    CHECK(strcmp(title, "Ram 1500 2012") == 0);
    CHECK(strstr(title, "8084") == NULL); /* title never has the PIN */
    char fn[32];
    mikey2_build_filename("Ram 1500!", fn, sizeof(fn));
    CHECK(strcmp(fn, "Ram_1500_") == 0);
    mikey2_build_filename("", fn, sizeof(fn));
    CHECK(strcmp(fn, "vehicle") == 0);
    Mikey2Profile bad;
    CHECK(!mikey2_profile_parse("make=9\n", &bad)); /* bad make ignored, no model */
    CHECK(!mikey2_profile_parse("pin=12\n", &bad)); /* short PIN ignored */

    /* --- Result record: PIN-free by construction. --- */
    char rec[512];
    mikey2_result_record(
        rec, sizeof(rec), "12-02 04:30", &p, "LIVE-UDS", Mikey2ResultFailed, "7F 27 35 invalidKey");
    CHECK(strstr(rec, "8084") == NULL); /* the PIN must never be in the log */
    CHECK(strstr(rec, "Ram 1500 2012") != NULL);
    CHECK(strstr(rec, "FAILED") != NULL);
    CHECK(strstr(rec, "invalidKey") != NULL);
    CHECK(strcmp(mikey2_result_label(Mikey2ResultNotSupported), "NOT-SUPPORTED") == 0);
    CHECK(strcmp(mikey2_result_label(Mikey2ResultDemoSuccess), "DEMO-SUCCESS") == 0);

    /* --- UDS frames: byte-exact standard transport. --- */
    uint8_t frame[16];
    CHECK(mikey2_uds_session_ext(frame, sizeof(frame)) == 2);
    CHECK(frame[0] == 0x10 && frame[1] == 0x03);
    CHECK(mikey2_uds_tester_present(frame, sizeof(frame)) == 2);
    CHECK(frame[0] == 0x3E && frame[1] == 0x00);
    CHECK(mikey2_uds_request_seed(frame, sizeof(frame)) == 2);
    CHECK(frame[0] == 0x27 && frame[1] == 0x01);
    uint8_t key[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(mikey2_uds_send_key(frame, sizeof(frame), key, 4) == 6);
    CHECK(frame[0] == 0x27 && frame[1] == 0x02 && frame[2] == 0xDE && frame[5] == 0xEF);
    CHECK(mikey2_uds_send_key(frame, sizeof(frame), key, 0) == 0); /* empty key rejected */
    CHECK(mikey2_uds_send_key(frame, 3, key, 4) == 0); /* too-small buffer */
    uint8_t params[2] = {0x01, 0x02};
    CHECK(mikey2_uds_routine_start(frame, sizeof(frame), 0x0203, params, 2) == 6);
    CHECK(frame[0] == 0x31 && frame[1] == 0x01 && frame[2] == 0x02 && frame[3] == 0x03);
    CHECK(mikey2_uds_routine_start(frame, sizeof(frame), 0x0203, NULL, 0) == 4);

    /* --- UDS response parsing. --- */
    uint8_t seed_resp[6] = {0x67, 0x01, 0xAA, 0xBB, 0xCC, 0xDD};
    Mikey2Resp r = mikey2_uds_parse(seed_resp, sizeof(seed_resp));
    CHECK(r.kind == Mikey2RespPositive && r.sid == 0x27);
    CHECK(r.seed_len == 4 && r.seed[0] == 0xAA && r.seed[3] == 0xDD);
    uint8_t ok_resp[2] = {0x67, 0x02};
    r = mikey2_uds_parse(ok_resp, sizeof(ok_resp));
    CHECK(r.kind == Mikey2RespPositive && r.sid == 0x27);
    uint8_t neg[3] = {0x7F, 0x27, 0x35};
    r = mikey2_uds_parse(neg, sizeof(neg));
    CHECK(r.kind == Mikey2RespNegative && r.sid == 0x27 && r.nrc == 0x35);
    CHECK(strcmp(mikey2_nrc_label(0x35), "invalidKey") == 0);
    CHECK(strcmp(mikey2_nrc_label(0x36), "exceededNumberOfAttempts") == 0);
    CHECK(strcmp(mikey2_nrc_label(0x33), "securityAccessDenied") == 0);
    CHECK(strcmp(mikey2_nrc_label(0x99), "unknownNRC") == 0);
    uint8_t pend[3] = {0x7F, 0x31, 0x78};
    r = mikey2_uds_parse(pend, sizeof(pend));
    CHECK(r.kind == Mikey2RespPending && r.nrc == 0x78);
    uint8_t garbage[3] = {0x11, 0x22, 0x33};
    CHECK(mikey2_uds_parse(garbage, sizeof(garbage)).kind == Mikey2RespGarbage);
    CHECK(mikey2_uds_parse(NULL, 0).kind == Mikey2RespGarbage);
    CHECK(mikey2_uds_resp_id(0x7E0) == 0x7E8); /* ISO 15765-4 convention */

    /* --- ELM327 init + header/filter. --- */
    size_t n_cmds = 0;
    CHECK(strcmp(mikey2_elm_init_cmd(0, &n_cmds), "ATZ") == 0);
    CHECK(n_cmds == 6);
    CHECK(strcmp(mikey2_elm_init_cmd(5, NULL), "ATSP6") == 0);
    CHECK(mikey2_elm_init_cmd(6, NULL) == NULL);
    char at[16];
    mikey2_elm_set_header(at, sizeof(at), 0x7E0);
    CHECK(strcmp(at, "ATSH 7E0") == 0);
    mikey2_elm_set_rx_filter(at, sizeof(at), 0x7E8);
    CHECK(strcmp(at, "ATCRA 7E8") == 0);

    /* --- ELM327 reply parsing: headers + PCI stripped. --- */
    uint8_t payload[16];
    CHECK(mikey2_elm_parse_hex("7E8 06 67 01 AA BB CC DD", payload, sizeof(payload)) == 6);
    CHECK(payload[0] == 0x67 && payload[1] == 0x01 && payload[2] == 0xAA);
    CHECK(mikey2_elm_parse_hex("06 67 01 AA BB CC DD", payload, sizeof(payload)) == 6);
    CHECK(mikey2_elm_parse_hex("7E8 03 7F 27 35", payload, sizeof(payload)) == 3);
    CHECK(payload[0] == 0x7F && payload[1] == 0x27 && payload[2] == 0x35);
    CHECK(mikey2_elm_parse_hex("7E8 02 67 02", payload, sizeof(payload)) == 2);
    CHECK(mikey2_elm_parse_hex("NO DATA", payload, sizeof(payload)) == 0);
    CHECK(mikey2_elm_parse_hex("?", payload, sizeof(payload)) == 0);
    CHECK(mikey2_elm_parse_hex("", payload, sizeof(payload)) == 0);
    CHECK(mikey2_elm_parse_hex("7E8 10 14 67 01 AA", payload, sizeof(payload)) == 0);
    /* multi-frame first frame: not reassembled, reported as none */
    CHECK(mikey2_elm_parse_hex(NULL, payload, sizeof(payload)) == 0);

    /* --- Hex helpers. --- */
    uint32_t v = 0;
    CHECK(mikey2_hex_parse("7E0", &v) && v == 0x7E0);
    CHECK(mikey2_hex_parse("0x7e8", &v) && v == 0x7E8);
    CHECK(!mikey2_hex_parse("ZZZ", &v));
    CHECK(!mikey2_hex_parse("", &v));
    CHECK(!mikey2_hex_parse("123456789", &v)); /* >8 digits */
    char hex[16];
    uint8_t data[3] = {0x67, 0x01, 0xAB};
    mikey2_hex_format(hex, sizeof(hex), data, 3);
    CHECK(strcmp(hex, "6701AB") == 0);
    /* Hex byte pairs (key entry). */
    uint8_t kb[8];
    CHECK(mikey2_parse_hex_bytes("DE AD BE EF", kb, sizeof(kb)) == 4);
    CHECK(kb[0] == 0xDE && kb[3] == 0xEF);
    CHECK(mikey2_parse_hex_bytes("deadbeef", kb, sizeof(kb)) == 4);
    CHECK(mikey2_parse_hex_bytes("DE AD", kb, 1) == -1); /* overflow */
    CHECK(mikey2_parse_hex_bytes("DE A", kb, sizeof(kb)) == -1); /* odd digits */
    CHECK(mikey2_parse_hex_bytes("DE ZZ", kb, sizeof(kb)) == -1); /* bad hex */
    CHECK(mikey2_parse_hex_bytes("", kb, sizeof(kb)) == -1);
    CHECK(mikey2_parse_hex_bytes(NULL, kb, sizeof(kb)) == -1);

    /* --- Guided procedures: order + documented timings. --- */
    CHECK(mikey2_learn_next(Mikey2LearnKey1On) == Mikey2LearnKey2On);
    CHECK(mikey2_learn_next(Mikey2LearnKey2On) == Mikey2LearnBlankOn);
    CHECK(mikey2_learn_next(Mikey2LearnBlankOn) == Mikey2LearnDone);
    CHECK(mikey2_learn_next(Mikey2LearnDone) == Mikey2LearnDone);
    CHECK(MIKEY2_LEARN_KEY1_MIN_S == 3 && MIKEY2_LEARN_KEY1_MAX_S == 15);
    CHECK(MIKEY2_LEARN_KEY2_WITHIN_S == 15 && MIKEY2_LEARN_WAIT_S == 10);
    CHECK(MIKEY2_LEARN_BLANK_WITHIN_S == 60);
    CHECK(mikey2_learn_step_timeout_s(Mikey2LearnKey1On) == 15);
    CHECK(mikey2_learn_step_timeout_s(Mikey2LearnDone) == 0);
    CHECK(strstr(mikey2_learn_step_text(Mikey2LearnKey1On), "3-15s") != NULL);
    CHECK(MIKEY2_GM_CYCLES == 3 && MIKEY2_GM_CYCLE_ON_S == 600 && MIKEY2_GM_OFF_S == 5);
    CHECK(mikey2_gm_next(Mikey2GmCycleOn, 0) == Mikey2GmCycleOff);
    CHECK(mikey2_gm_next(Mikey2GmCycleOff, 0) == Mikey2GmCycleOn);
    CHECK(mikey2_gm_next(Mikey2GmCycleOff, 2) == Mikey2GmStart);
    CHECK(mikey2_gm_next(Mikey2GmStart, 2) == Mikey2GmDone);
    CHECK(strstr(mikey2_gm_step_text(Mikey2GmCycleOn, 0), "1/3") != NULL);

    /* --- One key send per session, no retry, no send w/o session. --- */
    Mikey2Session s;
    mikey2_session_init(&s);
    CHECK(!mikey2_key_send_allowed(&s)); /* no session yet */
    s.session_open = true;
    CHECK(mikey2_key_send_allowed(&s));
    s.key_sent = true;
    CHECK(!mikey2_key_send_allowed(&s)); /* already sent: no retry */
    mikey2_session_init(&s);
    CHECK(!mikey2_key_send_allowed(&s));

    if(failures == 0) {
        printf("mikey2_logic: all %d checks passed\n", checks);
        return 0;
    }
    printf("mikey2_logic: %d of %d checks FAILED\n", failures, checks);
    return 1;
}
