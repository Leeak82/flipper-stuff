/*
 * test_immo.c — host tests for immo_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I. -o /tmp/immo_logic_test tests/test_immo.c immo_logic.c
 *   /tmp/immo_logic_test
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

#include "immo_logic.h"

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
    CHECK(immo_pin_valid("1234"));
    CHECK(immo_pin_valid("8084"));
    CHECK(immo_pin_valid("123456"));
    CHECK(!immo_pin_valid(""));
    CHECK(!immo_pin_valid("123"));
    CHECK(!immo_pin_valid("1234567"));
    CHECK(!immo_pin_valid("12a4"));
    CHECK(!immo_pin_valid(" 1234"));
    CHECK(!immo_pin_valid("1234 "));
    CHECK(!immo_pin_valid(NULL));

    /* Masked display never contains a PIN digit. */
    char mask[16];
    immo_pin_mask(mask, sizeof(mask), 4);
    CHECK(strcmp(mask, "****") == 0);
    immo_pin_mask(mask, sizeof(mask), 6);
    CHECK(strcmp(mask, "******") == 0);
    CHECK(strstr(mask, "1") == NULL);

    /* --- Support table: the honest limits. --- */
    const ImmoSupport* skim = immo_support(ImmoMakeChryslerSkim);
    CHECK(skim != NULL && skim->live == ImmoLiveNo);
    CHECK(skim->guide == ImmoGuideCustomerLearn);
    CHECK(skim->pin_read == ImmoPinReadBench); /* bench EEPROM only */
    const ImmoSupport* win = immo_support(ImmoMakeChryslerWin);
    CHECK(win != NULL && win->live == ImmoLiveNo);
    CHECK(win->guide == ImmoGuideCustomerLearn);
    CHECK(win->pin_read == ImmoPinReadObdTool); /* commercial tool only */
    const ImmoSupport* gm = immo_support(ImmoMakeGmPasskey);
    CHECK(gm != NULL && gm->live == ImmoLiveNo);
    CHECK(gm->guide == ImmoGuideGmRelearn30);
    CHECK(gm->pin_read == ImmoPinReadNone); /* no PIN at all */
    const ImmoSupport* uds = immo_support(ImmoMakeGenericUds);
    CHECK(uds != NULL && uds->live == ImmoLiveDiag);
    CHECK(uds->guide == ImmoGuideNone);
    CHECK(uds->pin_read == ImmoPinReadNone);
    CHECK(strcmp(immo_pin_read_label(ImmoPinReadBench), "PIN read: bench EEPROM") == 0);
    CHECK(strcmp(immo_pin_read_label(ImmoPinReadObdTool), "PIN read: OBD tool") == 0);
    CHECK(strcmp(immo_pin_read_label(ImmoPinReadNone), "PIN read: none") == 0);

    /* --- Why guessing does not work: the math, in code. --- */
    CHECK(immo_pin_combos(4) == 10000);
    CHECK(immo_pin_combos(6) == 1000000);
    CHECK(IMMO_PIN_LOCKOUT_ATTEMPTS == 3);
    CHECK(IMMO_PIN_LOCKOUT_MIN == 60);
    /* 10,000 guesses at 3 per lockout-hour is 3,334 lockout-hours:
     * guessing cannot work, whatever the per-attempt speed. */
    CHECK(immo_pin_combos(4) / IMMO_PIN_LOCKOUT_ATTEMPTS > 3000);
    char noguess[1800];
    immo_no_guess_text(noguess, sizeof(noguess));
    CHECK(strstr(noguess, "10,000") != NULL);
    CHECK(strstr(noguess, "3 wrong") != NULL);
    CHECK(strstr(noguess, "1-hour") != NULL);
    CHECK(strstr(noguess, "no guessing mode") != NULL);
    CHECK(strstr(noguess, "endorsement") != NULL);
    /* The warning never contains a PIN-looking secret: it holds no
     * digits that could be mistaken for a PIN (it names 10,000,
     * 3, 1-hour, $200, $15-20 — counts and prices, not a PIN). */
    CHECK(strstr(noguess, "8084") == NULL);
    CHECK(immo_support(ImmoMakeCount) == NULL);
    CHECK(strcmp(immo_make_label(ImmoMakeChryslerWin), "Chrysler WIN/RFH (CAN)") == 0);

    /* --- Profile: serialize/parse round-trip, filename safety. --- */
    ImmoProfile p;
    immo_profile_init(&p);
    p.make = ImmoMakeChryslerWin;
    snprintf(p.model, sizeof(p.model), "Ram 1500");
    p.year = 2012;
    snprintf(p.pin, sizeof(p.pin), "8084");
    p.has_pin = true;
    snprintf(p.name, sizeof(p.name), "Ram 1500");
    CHECK(immo_profile_complete(&p));
    char ser[256];
    CHECK(immo_profile_serialize(&p, ser, sizeof(ser)));
    CHECK(strstr(ser, "pin=8084") != NULL); /* profile file holds the PIN */
    ImmoProfile q;
    CHECK(immo_profile_parse(ser, &q));
    CHECK(q.make == ImmoMakeChryslerWin);
    CHECK(strcmp(q.model, "Ram 1500") == 0);
    CHECK(q.year == 2012);
    CHECK(strcmp(q.pin, "8084") == 0 && q.has_pin);
    char title[64];
    immo_profile_title(title, sizeof(title), &p);
    CHECK(strcmp(title, "Ram 1500 2012") == 0);
    CHECK(strstr(title, "8084") == NULL); /* title never has the PIN */
    char fn[32];
    immo_build_filename("Ram 1500!", fn, sizeof(fn));
    CHECK(strcmp(fn, "Ram_1500_") == 0);
    immo_build_filename("", fn, sizeof(fn));
    CHECK(strcmp(fn, "vehicle") == 0);
    ImmoProfile bad;
    CHECK(!immo_profile_parse("make=9\n", &bad)); /* bad make ignored, no model */
    CHECK(!immo_profile_parse("pin=12\n", &bad)); /* short PIN ignored */

    /* --- Result record: PIN-free by construction. --- */
    char rec[512];
    immo_result_record(
        rec, sizeof(rec), "12-02 04:30", &p, "LIVE-UDS", ImmoResultFailed, "7F 27 35 invalidKey");
    CHECK(strstr(rec, "8084") == NULL); /* the PIN must never be in the log */
    CHECK(strstr(rec, "Ram 1500 2012") != NULL);
    CHECK(strstr(rec, "FAILED") != NULL);
    CHECK(strstr(rec, "invalidKey") != NULL);
    CHECK(strcmp(immo_result_label(ImmoResultNotSupported), "NOT-SUPPORTED") == 0);
    CHECK(strcmp(immo_result_label(ImmoResultDemoSuccess), "DEMO-SUCCESS") == 0);

    /* --- UDS frames: byte-exact standard transport. --- */
    uint8_t frame[16];
    CHECK(immo_uds_session_ext(frame, sizeof(frame)) == 2);
    CHECK(frame[0] == 0x10 && frame[1] == 0x03);
    CHECK(immo_uds_tester_present(frame, sizeof(frame)) == 2);
    CHECK(frame[0] == 0x3E && frame[1] == 0x00);
    CHECK(immo_uds_request_seed(frame, sizeof(frame)) == 2);
    CHECK(frame[0] == 0x27 && frame[1] == 0x01);
    uint8_t key[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(immo_uds_send_key(frame, sizeof(frame), key, 4) == 6);
    CHECK(frame[0] == 0x27 && frame[1] == 0x02 && frame[2] == 0xDE && frame[5] == 0xEF);
    CHECK(immo_uds_send_key(frame, sizeof(frame), key, 0) == 0); /* empty key rejected */
    CHECK(immo_uds_send_key(frame, 3, key, 4) == 0); /* too-small buffer */
    uint8_t params[2] = {0x01, 0x02};
    CHECK(immo_uds_routine_start(frame, sizeof(frame), 0x0203, params, 2) == 6);
    CHECK(frame[0] == 0x31 && frame[1] == 0x01 && frame[2] == 0x02 && frame[3] == 0x03);
    CHECK(immo_uds_routine_start(frame, sizeof(frame), 0x0203, NULL, 0) == 4);

    /* --- UDS response parsing. --- */
    uint8_t seed_resp[6] = {0x67, 0x01, 0xAA, 0xBB, 0xCC, 0xDD};
    ImmoResp r = immo_uds_parse(seed_resp, sizeof(seed_resp));
    CHECK(r.kind == ImmoRespPositive && r.sid == 0x27);
    CHECK(r.seed_len == 4 && r.seed[0] == 0xAA && r.seed[3] == 0xDD);
    uint8_t ok_resp[2] = {0x67, 0x02};
    r = immo_uds_parse(ok_resp, sizeof(ok_resp));
    CHECK(r.kind == ImmoRespPositive && r.sid == 0x27);
    uint8_t neg[3] = {0x7F, 0x27, 0x35};
    r = immo_uds_parse(neg, sizeof(neg));
    CHECK(r.kind == ImmoRespNegative && r.sid == 0x27 && r.nrc == 0x35);
    CHECK(strcmp(immo_nrc_label(0x35), "invalidKey") == 0);
    CHECK(strcmp(immo_nrc_label(0x36), "exceededNumberOfAttempts") == 0);
    CHECK(strcmp(immo_nrc_label(0x33), "securityAccessDenied") == 0);
    CHECK(strcmp(immo_nrc_label(0x99), "unknownNRC") == 0);
    uint8_t pend[3] = {0x7F, 0x31, 0x78};
    r = immo_uds_parse(pend, sizeof(pend));
    CHECK(r.kind == ImmoRespPending && r.nrc == 0x78);
    uint8_t garbage[3] = {0x11, 0x22, 0x33};
    CHECK(immo_uds_parse(garbage, sizeof(garbage)).kind == ImmoRespGarbage);
    CHECK(immo_uds_parse(NULL, 0).kind == ImmoRespGarbage);
    CHECK(immo_uds_resp_id(0x7E0) == 0x7E8); /* ISO 15765-4 convention */

    /* --- ELM327 init + header/filter. --- */
    size_t n_cmds = 0;
    CHECK(strcmp(immo_elm_init_cmd(0, &n_cmds), "ATZ") == 0);
    CHECK(n_cmds == 6);
    CHECK(strcmp(immo_elm_init_cmd(5, NULL), "ATSP6") == 0);
    CHECK(immo_elm_init_cmd(6, NULL) == NULL);
    char at[16];
    immo_elm_set_header(at, sizeof(at), 0x7E0);
    CHECK(strcmp(at, "ATSH 7E0") == 0);
    immo_elm_set_rx_filter(at, sizeof(at), 0x7E8);
    CHECK(strcmp(at, "ATCRA 7E8") == 0);

    /* --- ELM327 reply parsing: headers + PCI stripped. --- */
    uint8_t payload[16];
    CHECK(immo_elm_parse_hex("7E8 06 67 01 AA BB CC DD", payload, sizeof(payload)) == 6);
    CHECK(payload[0] == 0x67 && payload[1] == 0x01 && payload[2] == 0xAA);
    CHECK(immo_elm_parse_hex("06 67 01 AA BB CC DD", payload, sizeof(payload)) == 6);
    CHECK(immo_elm_parse_hex("7E8 03 7F 27 35", payload, sizeof(payload)) == 3);
    CHECK(payload[0] == 0x7F && payload[1] == 0x27 && payload[2] == 0x35);
    CHECK(immo_elm_parse_hex("7E8 02 67 02", payload, sizeof(payload)) == 2);
    CHECK(immo_elm_parse_hex("NO DATA", payload, sizeof(payload)) == 0);
    CHECK(immo_elm_parse_hex("?", payload, sizeof(payload)) == 0);
    CHECK(immo_elm_parse_hex("", payload, sizeof(payload)) == 0);
    CHECK(immo_elm_parse_hex("7E8 10 14 67 01 AA", payload, sizeof(payload)) == 0);
    /* multi-frame first frame: not reassembled, reported as none */
    CHECK(immo_elm_parse_hex(NULL, payload, sizeof(payload)) == 0);

    /* --- Hex helpers. --- */
    uint32_t v = 0;
    CHECK(immo_hex_parse("7E0", &v) && v == 0x7E0);
    CHECK(immo_hex_parse("0x7e8", &v) && v == 0x7E8);
    CHECK(!immo_hex_parse("ZZZ", &v));
    CHECK(!immo_hex_parse("", &v));
    CHECK(!immo_hex_parse("123456789", &v)); /* >8 digits */
    char hex[16];
    uint8_t data[3] = {0x67, 0x01, 0xAB};
    immo_hex_format(hex, sizeof(hex), data, 3);
    CHECK(strcmp(hex, "6701AB") == 0);
    /* Hex byte pairs (key entry). */
    uint8_t kb[8];
    CHECK(immo_parse_hex_bytes("DE AD BE EF", kb, sizeof(kb)) == 4);
    CHECK(kb[0] == 0xDE && kb[3] == 0xEF);
    CHECK(immo_parse_hex_bytes("deadbeef", kb, sizeof(kb)) == 4);
    CHECK(immo_parse_hex_bytes("DE AD", kb, 1) == -1); /* overflow */
    CHECK(immo_parse_hex_bytes("DE A", kb, sizeof(kb)) == -1); /* odd digits */
    CHECK(immo_parse_hex_bytes("DE ZZ", kb, sizeof(kb)) == -1); /* bad hex */
    CHECK(immo_parse_hex_bytes("", kb, sizeof(kb)) == -1);
    CHECK(immo_parse_hex_bytes(NULL, kb, sizeof(kb)) == -1);

    /* --- Guided procedures: order + documented timings. --- */
    CHECK(immo_learn_next(ImmoLearnKey1On) == ImmoLearnKey2On);
    CHECK(immo_learn_next(ImmoLearnKey2On) == ImmoLearnBlankOn);
    CHECK(immo_learn_next(ImmoLearnBlankOn) == ImmoLearnDone);
    CHECK(immo_learn_next(ImmoLearnDone) == ImmoLearnDone);
    CHECK(IMMO_LEARN_KEY1_MIN_S == 3 && IMMO_LEARN_KEY1_MAX_S == 15);
    CHECK(IMMO_LEARN_KEY2_WITHIN_S == 15 && IMMO_LEARN_WAIT_S == 10);
    CHECK(IMMO_LEARN_BLANK_WITHIN_S == 60);
    CHECK(immo_learn_step_timeout_s(ImmoLearnKey1On) == 15);
    CHECK(immo_learn_step_timeout_s(ImmoLearnDone) == 0);
    CHECK(strstr(immo_learn_step_text(ImmoLearnKey1On), "3-15s") != NULL);
    CHECK(IMMO_GM_CYCLES == 3 && IMMO_GM_CYCLE_ON_S == 600 && IMMO_GM_OFF_S == 5);
    CHECK(immo_gm_next(ImmoGmCycleOn, 0) == ImmoGmCycleOff);
    CHECK(immo_gm_next(ImmoGmCycleOff, 0) == ImmoGmCycleOn);
    CHECK(immo_gm_next(ImmoGmCycleOff, 2) == ImmoGmStart);
    CHECK(immo_gm_next(ImmoGmStart, 2) == ImmoGmDone);
    CHECK(strstr(immo_gm_step_text(ImmoGmCycleOn, 0), "1/3") != NULL);

    /* --- One key send per session, no retry, no send w/o session. --- */
    ImmoSession s;
    immo_session_init(&s);
    CHECK(!immo_key_send_allowed(&s)); /* no session yet */
    s.session_open = true;
    CHECK(immo_key_send_allowed(&s));
    s.key_sent = true;
    CHECK(!immo_key_send_allowed(&s)); /* already sent: no retry */
    immo_session_init(&s);
    CHECK(!immo_key_send_allowed(&s));

    if(failures == 0) {
        printf("immo_logic: all %d checks passed\n", checks);
        return 0;
    }
    printf("immo_logic: %d of %d checks FAILED\n", failures, checks);
    return 1;
}
