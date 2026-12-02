/*
 * mikey2_logic.c — pure logic for the Mikey2 / Add-Key module.
 * See mikey2_logic.h for the honesty notes and the sources of every
 * sequence in here. No Flipper includes; host-tested.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mikey2_logic.h"

/* ------------------------------------------------------------------ */
/* Support table                                                       */
/* ------------------------------------------------------------------ */

static const Mikey2Support kSupport[Mikey2MakeCount] = {
    [Mikey2MakeChryslerSkim] =
        {
            .make = Mikey2MakeChryslerSkim,
            .live = Mikey2LiveNo,
            .guide = Mikey2GuideCustomerLearn,
            .pin_read = Mikey2PinReadBench,
            .label = "Chrysler SKIM (PCI)",
            .note =
                "DRB-III only. Raw PCI commands not public, so no live programming. Customer Learn (2 valid keys) works.",
            .pin_note =
                "PIN read: bench EEPROM dump only (SKIM out, programmer reads the chip: HC908AZ32 / 24C02 / 95080 / L72A; Autel XP200 or Abrites Dump Tool shows the PIN). Not OBD, not in this app.",
        },
    [Mikey2MakeChryslerWin] =
        {
            .make = Mikey2MakeChryslerWin,
            .live = Mikey2LiveNo,
            .guide = Mikey2GuideCustomerLearn,
            .pin_read = Mikey2PinReadObdTool,
            .label = "Chrysler WIN/RFH (CAN)",
            .note =
                "AlfaOBD/wiTECH only. Routine IDs + seed/key not public. 2018+ SGW blocks diagnostics. Customer Learn (2 valid FOBIKs) works.",
            .pin_note =
                "PIN read: commercial OBD tool only (Chrysler PIN Puller app ~$15-20 in tokens, Autel, AlfaOBD read it from the RF Hub; 2005-2014/16). Their command is proprietary - no public sequence, not in this app.",
        },
    [Mikey2MakeGmPasskey] =
        {
            .make = Mikey2MakeGmPasskey,
            .live = Mikey2LiveNo,
            .guide = Mikey2GuideGmRelearn30,
            .pin_read = Mikey2PinReadNone,
            .label = "GM Passkey III",
            .note =
                "No tool needed. 30-min relearn, no PIN. Erases all keys. Not for Z49/BAE option.",
            .pin_note = "No PIN at all - the relearn needs no PIN.",
        },
    [Mikey2MakeGenericUds] =
        {
            .make = Mikey2MakeGenericUds,
            .live = Mikey2LiveDiag,
            .guide = Mikey2GuideNone,
            .pin_read = Mikey2PinReadNone,
            .label = "Generic UDS (CAN)",
            .note =
                "Diagnostic conversation only. Seed/key algorithm is OEM-proprietary, so no key can be computed.",
            .pin_note = "No PIN - UDS seed/key is OEM-proprietary.",
        },
};

const Mikey2Support* mikey2_support(Mikey2Make make) {
    if((int)make >= Mikey2MakeCount) return NULL;
    return &kSupport[make];
}

const char* mikey2_make_label(Mikey2Make make) {
    const Mikey2Support* s = mikey2_support(make);
    return s != NULL ? s->label : "?";
}

const char* mikey2_pin_read_label(Mikey2PinRead r) {
    switch(r) {
    case Mikey2PinReadObdTool:
        return "PIN read: OBD tool";
    case Mikey2PinReadBench:
        return "PIN read: bench EEPROM";
    default:
        return "PIN read: none";
    }
}

/* ------------------------------------------------------------------ */
/* Why guessing the PIN does not work                                  */
/* ------------------------------------------------------------------ */

uint32_t mikey2_pin_combos(size_t pin_len) {
    uint32_t n = 1;
    for(size_t i = 0; i < pin_len; i++)
        n *= 10;
    return n;
}

void mikey2_no_guess_text(char* dst, size_t size) {
    if(dst == NULL || size == 0) return;
    snprintf(
        dst,
        size,
        "Guessing the PIN does not work.\n"
        "\n"
        "A 4-digit PIN is 10,000 combos\n"
        "(0000-9999). The SKIM locks\n"
        "after 3 wrong PINs: 1-hour\n"
        "lockout, ignition on RUN to\n"
        "clear. Each OBD attempt takes\n"
        "seconds, so 10,000 guesses is\n"
        "hours of trying - and the\n"
        "module locks after 3. Keep\n"
        "guessing and only a dealer can\n"
        "sort it out, costing more\n"
        "than the $200 PIN.\n"
        "\n"
        "The PIN lives in the module\n"
        "and on FCA's server. It is\n"
        "NOT derived from the VIN by\n"
        "any public formula. There is\n"
        "no shortcut, and this app\n"
        "has no guessing mode.\n"
        "\n"
        "Cheaper than $200 at the\n"
        "counter. No endorsement here,\n"
        "just information - and only\n"
        "for a vehicle you own:\n"
        "- PIN read, OBD tool: the\n"
        "Chrysler PIN Puller app\n"
        "(~$15-20 in tokens), Autel,\n"
        "AlfaOBD read it from the RF\n"
        "Hub on 2005-2014/16 CAN cars.\n"
        "Their command is proprietary,\n"
        "so this app cannot do it.\n"
        "- Bench EEPROM read: SKIM out,\n"
        "programmer reads the chip,\n"
        "the tool shows the PIN (Autel\n"
        "XP200, Abrites Dump Tool).\n"
        "- Locksmith / VIN PIN service:\n"
        "some sell the same dealer PIN\n"
        "cheaper than a $200 counter\n"
        "visit. Compare prices first,\n"
        "check the service before\n"
        "paying, and only ever for a\n"
        "vehicle you own.\n"
        "\n"
        "No PIN and no PIN read for\n"
        "your make: this app says so\n"
        "and stops. It never guesses.\n");
}

/* ------------------------------------------------------------------ */
/* PIN                                                                 */
/* ------------------------------------------------------------------ */

bool mikey2_pin_valid(const char* pin) {
    if(pin == NULL) return false;
    size_t len = strlen(pin);
    if(len < MIKEY2_PIN_MIN_LEN || len > MIKEY2_PIN_MAX_LEN) return false;
    for(size_t i = 0; i < len; i++) {
        if(pin[i] < '0' || pin[i] > '9') return false;
    }
    return true;
}

void mikey2_pin_mask(char* dst, size_t size, size_t pin_len) {
    if(dst == NULL || size == 0) return;
    if(pin_len > MIKEY2_PIN_MAX_LEN) pin_len = MIKEY2_PIN_MAX_LEN;
    size_t n = pin_len < size - 1 ? pin_len : size - 1;
    memset(dst, '*', n);
    dst[n] = '\0';
}

/* ------------------------------------------------------------------ */
/* Profile                                                             */
/* ------------------------------------------------------------------ */

void mikey2_profile_init(Mikey2Profile* p) {
    if(p == NULL) return;
    memset(p, 0, sizeof(*p));
    p->make = Mikey2MakeChryslerWin;
    p->year = 2012;
    p->has_pin = false;
}

bool mikey2_profile_complete(const Mikey2Profile* p) {
    if(p == NULL) return false;
    if(p->model[0] == '\0') return false;
    if(p->year < 1980 || p->year > 2030) return false;
    if(p->make == Mikey2MakeChryslerSkim || p->make == Mikey2MakeChryslerWin) {
        /* PIN is required for the Chrysler live path AND for the
         * record that a PIN was used; the guided Customer Learn
         * does not need it, but the profile still asks for it so
         * the user has it on file. A profile without a PIN is
         * still usable for the guided flows. */
        return true;
    }
    return true;
}

void mikey2_profile_title(char* dst, size_t size, const Mikey2Profile* p) {
    if(dst == NULL || size == 0) return;
    if(p == NULL) {
        snprintf(dst, size, "(no vehicle)");
        return;
    }
    snprintf(dst, size, "%s %u", p->model, (unsigned)p->year);
}

void mikey2_build_filename(const char* name, char* out, size_t out_size) {
    if(out == NULL || out_size == 0) return;
    size_t j = 0;
    if(name != NULL) {
        for(size_t i = 0; name[i] != '\0' && j + 1 < out_size; i++) {
            char c = name[i];
            if((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_') {
                out[j++] = c;
            } else if(c == ' ') {
                out[j++] = '_';
            } else {
                out[j++] = '_';
            }
        }
    }
    if(j == 0) {
        snprintf(out, out_size, "vehicle");
        return;
    }
    out[j] = '\0';
}

bool mikey2_profile_serialize(const Mikey2Profile* p, char* out, size_t out_size) {
    if(p == NULL || out == NULL || out_size == 0) return false;
    /* NOTE: the PIN is in here on purpose — this is the profile
     * file on the owner's SD card, not the log. The result log
     * never gets the PIN (see mikey2_result_record, which takes no
     * PIN at all). */
    int n = snprintf(
        out,
        out_size,
        "make=%d\nmodel=%s\nyear=%u\npin=%s\nname=%s\n",
        (int)p->make,
        p->model,
        (unsigned)p->year,
        p->has_pin ? p->pin : "",
        p->name);
    return n > 0 && (size_t)n < out_size;
}

bool mikey2_profile_parse(const char* text, Mikey2Profile* out) {
    if(text == NULL || out == NULL) return false;
    mikey2_profile_init(out);
    char line[96];
    const char* cur = text;
    bool saw_model = false;
    while(*cur != '\0') {
        size_t i = 0;
        while(cur[i] != '\0' && cur[i] != '\n' && i + 1 < sizeof(line)) {
            line[i] = cur[i];
            i++;
        }
        line[i] = '\0';
        cur += i;
        if(*cur == '\n') cur++;
        if(strncmp(line, "make=", 5) == 0) {
            int m = atoi(line + 5);
            if(m >= 0 && m < Mikey2MakeCount) out->make = (Mikey2Make)m;
        } else if(strncmp(line, "model=", 6) == 0) {
            strncpy(out->model, line + 6, sizeof(out->model) - 1);
            out->model[sizeof(out->model) - 1] = '\0';
            saw_model = true;
        } else if(strncmp(line, "year=", 5) == 0) {
            int y = atoi(line + 5);
            if(y >= 1980 && y <= 2030) out->year = (uint16_t)y;
        } else if(strncmp(line, "pin=", 4) == 0) {
            if(mikey2_pin_valid(line + 4)) {
                strncpy(out->pin, line + 4, sizeof(out->pin) - 1);
                out->pin[sizeof(out->pin) - 1] = '\0';
                out->has_pin = true;
            }
        } else if(strncmp(line, "name=", 5) == 0) {
            strncpy(out->name, line + 5, sizeof(out->name) - 1);
            out->name[sizeof(out->name) - 1] = '\0';
        }
    }
    return saw_model;
}

/* ------------------------------------------------------------------ */
/* Result record (PIN-free by construction)                            */
/* ------------------------------------------------------------------ */

const char* mikey2_result_label(Mikey2Result r) {
    switch(r) {
    case Mikey2ResultSuccess:
        return "SUCCESS";
    case Mikey2ResultFailed:
        return "FAILED";
    case Mikey2ResultNotSupported:
        return "NOT-SUPPORTED";
    case Mikey2ResultAborted:
        return "ABORTED";
    case Mikey2ResultDemoSuccess:
        return "DEMO-SUCCESS";
    case Mikey2ResultDemoFail:
        return "DEMO-FAIL";
    default:
        return "UNKNOWN";
    }
}

void mikey2_result_record(
    char* dst,
    size_t size,
    const char* date_str,
    const Mikey2Profile* p,
    const char* flow,
    Mikey2Result result,
    const char* detail) {
    if(dst == NULL || size == 0) return;
    char title[64];
    mikey2_profile_title(title, sizeof(title), p);
    snprintf(
        dst,
        size,
        "%s | %s | %s | %s | %s\n",
        date_str != NULL ? date_str : "?",
        title,
        flow != NULL ? flow : "?",
        mikey2_result_label(result),
        detail != NULL ? detail : "");
}

/* ------------------------------------------------------------------ */
/* UDS frames (ISO 14229 transport — standard, no OEM secrets)         */
/* ------------------------------------------------------------------ */

size_t mikey2_uds_session_ext(uint8_t* out, size_t out_size) {
    if(out == NULL || out_size < 2) return 0;
    out[0] = 0x10;
    out[1] = 0x03;
    return 2;
}

size_t mikey2_uds_tester_present(uint8_t* out, size_t out_size) {
    if(out == NULL || out_size < 2) return 0;
    out[0] = 0x3E;
    out[1] = 0x00;
    return 2;
}

size_t mikey2_uds_request_seed(uint8_t* out, size_t out_size) {
    if(out == NULL || out_size < 2) return 0;
    out[0] = 0x27;
    out[1] = 0x01;
    return 2;
}

size_t mikey2_uds_send_key(uint8_t* out, size_t out_size, const uint8_t* key, size_t key_len) {
    if(out == NULL || key == NULL) return 0;
    if(key_len < 1 || key_len > 8) return 0;
    if(out_size < 2 + key_len) return 0;
    out[0] = 0x27;
    out[1] = 0x02;
    memcpy(out + 2, key, key_len);
    return 2 + key_len;
}

size_t mikey2_uds_routine_start(
    uint8_t* out,
    size_t out_size,
    uint16_t routine_id,
    const uint8_t* params,
    size_t params_len) {
    if(out == NULL) return 0;
    if(params_len > 0 && params == NULL) return 0;
    if(out_size < 4 + params_len) return 0;
    out[0] = 0x31;
    out[1] = 0x01;
    out[2] = (uint8_t)(routine_id >> 8);
    out[3] = (uint8_t)(routine_id & 0xFF);
    if(params_len > 0) memcpy(out + 4, params, params_len);
    return 4 + params_len;
}

Mikey2Resp mikey2_uds_parse(const uint8_t* resp, size_t len) {
    Mikey2Resp r;
    memset(&r, 0, sizeof(r));
    r.kind = Mikey2RespGarbage;
    if(resp == NULL || len < 1) return r;
    /* Negative response: 7F <sid> <nrc>. */
    if(len >= 3 && resp[0] == 0x7F) {
        r.sid = resp[1];
        r.nrc = resp[2];
        r.kind = (r.nrc == 0x78) ? Mikey2RespPending : Mikey2RespNegative;
        return r;
    }
    /* Positive response: SID+0x40. */
    if(len >= 2 && (resp[0] & 0x40) != 0) {
        r.sid = resp[0] - 0x40;
        r.kind = Mikey2RespPositive;
        /* 67 01 <seed...>: seed follows the subfunction byte. */
        if(resp[0] == 0x67 && len >= 3 && resp[1] == 0x01) {
            r.seed_len = len - 2;
            if(r.seed_len > sizeof(r.seed)) r.seed_len = sizeof(r.seed);
            memcpy(r.seed, resp + 2, r.seed_len);
        }
        return r;
    }
    return r;
}

const char* mikey2_nrc_label(uint8_t nrc) {
    switch(nrc) {
    case 0x10:
        return "generalReject";
    case 0x11:
        return "serviceNotSupported";
    case 0x12:
        return "subFunctionNotSupported";
    case 0x13:
        return "incorrectMessageLength";
    case 0x22:
        return "conditionsNotCorrect";
    case 0x24:
        return "requestSequenceError";
    case 0x31:
        return "requestOutOfRange";
    case 0x33:
        return "securityAccessDenied";
    case 0x35:
        return "invalidKey";
    case 0x36:
        return "exceededNumberOfAttempts";
    case 0x37:
        return "requiredTimeDelayNotExpired";
    case 0x72:
        return "generalProgrammingFailure";
    case 0x78:
        return "responsePending";
    case 0x7E:
        return "subFunctionNotSupportedInActiveSession";
    case 0x7F:
        return "serviceNotSupportedInActiveSession";
    default:
        return "unknownNRC";
    }
}

uint32_t mikey2_uds_resp_id(uint32_t req_id) {
    return req_id + 8; /* ISO 15765-4 physical addressing convention */
}

/* ------------------------------------------------------------------ */
/* ELM327 init                                                         */
/* ------------------------------------------------------------------ */

static const char* kElmInit[] = {
    "ATZ", /* reset, expect ELM327 */
    "ATE0", /* echo off */
    "ATL0", /* linefeeds off */
    "ATS0", /* spaces off */
    "ATH1", /* headers on (need CAN IDs in replies) */
    "ATSP6", /* CAN 11-bit 500 kbps */
};

const char* mikey2_elm_init_cmd(size_t step, size_t* count) {
    if(count != NULL) *count = sizeof(kElmInit) / sizeof(kElmInit[0]);
    if(step >= sizeof(kElmInit) / sizeof(kElmInit[0])) return NULL;
    return kElmInit[step];
}

void mikey2_elm_set_header(char* dst, size_t size, uint32_t can_id) {
    if(dst == NULL || size == 0) return;
    snprintf(dst, size, "ATSH %03lX", (unsigned long)(can_id & 0x7FF));
}

void mikey2_elm_set_rx_filter(char* dst, size_t size, uint32_t can_id) {
    if(dst == NULL || size == 0) return;
    snprintf(dst, size, "ATCRA %03lX", (unsigned long)(can_id & 0x7FF));
}

/* One hex byte token ("7E8", "67", "AB") -> value, or -1. */
static int mikey2_hex_tok(const char* s, size_t len) {
    if(len < 1 || len > 3) return -1;
    int v = 0;
    for(size_t i = 0; i < len; i++) {
        char c = s[i];
        int d;
        if(c >= '0' && c <= '9')
            d = c - '0';
        else if(c >= 'a' && c <= 'f')
            d = c - 'a' + 10;
        else if(c >= 'A' && c <= 'F')
            d = c - 'A' + 10;
        else
            return -1;
        v = (v << 4) | d;
    }
    return v;
}

size_t mikey2_elm_parse_hex(const char* text, uint8_t* out, size_t out_size) {
    if(text == NULL || out == NULL || out_size == 0) return 0;
    /* Tokenize on spaces / CR / LF into byte values. */
    int toks[32];
    size_t ntok = 0;
    const char* p = text;
    while(*p != '\0' && ntok < sizeof(toks) / sizeof(toks[0])) {
        while(*p == ' ' || *p == '\r' || *p == '\n' || *p == '\t')
            p++;
        if(*p == '\0') break;
        const char* start = p;
        while(*p != '\0' && *p != ' ' && *p != '\r' && *p != '\n' && *p != '\t')
            p++;
        size_t len = (size_t)(p - start);
        /* Non-hex tokens ("NO", "DATA", "?", "OK") kill the parse. */
        int v = mikey2_hex_tok(start, len);
        if(v < 0) return 0;
        toks[ntok++] = v;
    }
    if(ntok == 0) return 0;
    size_t i = 0;
    /* Leading CAN-ID token (3 hex digits, 0x100-0x7FF) — headers on. */
    if(ntok >= 2 && toks[0] >= 0x100 && toks[0] <= 0x7FF) i = 1;
    if(ntok - i < 1) return 0;
    /* Multi-frame first frame (0x10 ...) — not reassembled here. */
    if(toks[i] == 0x10) return 0;
    /* Single-frame PCI length byte: 0x02-0x07, must match the rest. */
    if(toks[i] >= 0x02 && toks[i] <= 0x07 && (size_t)toks[i] == ntok - i - 1) i++;
    size_t n = ntok - i;
    if(n > out_size) n = out_size;
    for(size_t j = 0; j < n; j++)
        out[j] = (uint8_t)toks[i + j];
    return n;
}

/* ------------------------------------------------------------------ */
/* Hex helpers                                                         */
/* ------------------------------------------------------------------ */

bool mikey2_hex_parse(const char* s, uint32_t* out) {
    if(s == NULL || out == NULL) return false;
    /* Optional 0x prefix, then 1-8 hex digits, nothing else. */
    const char* p = s;
    if(p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    if(*p == '\0') return false;
    uint32_t v = 0;
    size_t digits = 0;
    while(*p != '\0') {
        char c = *p++;
        uint32_t d;
        if(c >= '0' && c <= '9')
            d = (uint32_t)(c - '0');
        else if(c >= 'a' && c <= 'f')
            d = (uint32_t)(c - 'a' + 10);
        else if(c >= 'A' && c <= 'F')
            d = (uint32_t)(c - 'A' + 10);
        else
            return false;
        if(digits >= 8) return false;
        v = (v << 4) | d;
        digits++;
    }
    *out = v;
    return digits > 0;
}

void mikey2_hex_format(char* dst, size_t size, const uint8_t* data, size_t len) {
    static const char kHex[] = "0123456789ABCDEF";
    if(dst == NULL || size == 0) return;
    size_t j = 0;
    for(size_t i = 0; i < len && j + 2 < size; i++) {
        dst[j++] = kHex[(data[i] >> 4) & 0xF];
        dst[j++] = kHex[data[i] & 0xF];
    }
    dst[j] = '\0';
}

static int mikey2_hex_val(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int mikey2_parse_hex_bytes(const char* s, uint8_t* out, size_t max) {
    if(s == NULL || out == NULL || max == 0) return -1;
    /* Collect hex digits, ignoring spaces. */
    char digits[32];
    size_t ndig = 0;
    for(const char* p = s; *p != '\0'; p++) {
        if(*p == ' ' || *p == '\t') continue;
        if(mikey2_hex_val(*p) < 0) return -1;
        if(ndig >= sizeof(digits)) return -1;
        digits[ndig++] = *p;
    }
    if(ndig == 0 || (ndig % 2) != 0) return -1;
    size_t nbytes = ndig / 2;
    if(nbytes > max) return -1;
    for(size_t i = 0; i < nbytes; i++) {
        int hi = mikey2_hex_val(digits[2 * i]);
        int lo = mikey2_hex_val(digits[2 * i + 1]);
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)nbytes;
}

/* ------------------------------------------------------------------ */
/* Guided procedures                                                   */
/* ------------------------------------------------------------------ */

Mikey2LearnStep mikey2_learn_next(Mikey2LearnStep step) {
    switch(step) {
    case Mikey2LearnKey1On:
        return Mikey2LearnKey2On;
    case Mikey2LearnKey2On:
        return Mikey2LearnBlankOn;
    case Mikey2LearnBlankOn:
        return Mikey2LearnDone;
    default:
        return Mikey2LearnDone;
    }
}

const char* mikey2_learn_step_text(Mikey2LearnStep step) {
    switch(step) {
    case Mikey2LearnKey1On:
        return "Key 1 ON 3-15s, then OFF";
    case Mikey2LearnKey2On:
        return "Key 2 ON within 15s, wait 10s for chime+flash";
    case Mikey2LearnBlankOn:
        return "Blank key ON within 60s, wait 10s for chime";
    case Mikey2LearnDone:
        return "Done - light solid 3s, off = programmed";
    default:
        return "?";
    }
}

uint32_t mikey2_learn_step_timeout_s(Mikey2LearnStep step) {
    switch(step) {
    case Mikey2LearnKey1On:
        return MIKEY2_LEARN_KEY1_MAX_S;
    case Mikey2LearnKey2On:
        return MIKEY2_LEARN_KEY2_WITHIN_S;
    case Mikey2LearnBlankOn:
        return MIKEY2_LEARN_BLANK_WITHIN_S;
    default:
        return 0;
    }
}

Mikey2GmStep mikey2_gm_next(Mikey2GmStep step, int cycle) {
    switch(step) {
    case Mikey2GmCycleOn:
        return Mikey2GmCycleOff;
    case Mikey2GmCycleOff:
        if(cycle + 1 >= MIKEY2_GM_CYCLES) return Mikey2GmStart;
        return Mikey2GmCycleOn;
    case Mikey2GmStart:
        return Mikey2GmDone;
    default:
        return Mikey2GmDone;
    }
}

const char* mikey2_gm_step_text(Mikey2GmStep step, int cycle) {
    static char buf[48];
    switch(step) {
    case Mikey2GmCycleOn:
        snprintf(buf, sizeof(buf), "Cycle %d/3: key ON, wait ~10 min", cycle + 1);
        return buf;
    case Mikey2GmCycleOff:
        return "Key OFF, wait 5s";
    case Mikey2GmStart:
        return "Key OFF, then START the vehicle";
    case Mikey2GmDone:
        return "Done - key learned";
    default:
        return "?";
    }
}

/* ------------------------------------------------------------------ */
/* Live-session safety                                                 */
/* ------------------------------------------------------------------ */

void mikey2_session_init(Mikey2Session* s) {
    if(s == NULL) return;
    s->key_sent = false;
    s->session_open = false;
}

bool mikey2_key_send_allowed(const Mikey2Session* s) {
    if(s == NULL) return false;
    if(!s->session_open) return false;
    if(s->key_sent) return false; /* one key send per session, no retry */
    return true;
}
