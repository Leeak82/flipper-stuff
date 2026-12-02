/*
 * can_logic.c — pure logic for CAN Switches. See can_logic.h.
 *
 * Config file format (one item per line, order-independent):
 *   CAN-SWITCHES-V1
 *   TX=0|1
 *   BITRATE=125|250|500|1000
 *   SOUND=0|1
 *   DEMO=0|1
 *   SW<n> ID=<hex> EXT=0|1 DLC=<0..8> DATA=<hex bytes, e.g. "01 00">
 * A switch line with ID=0 and DLC=0 is unconfigured (NOT SET).
 */
#include "can_logic.h"

#include <stdio.h>
#include <string.h>

static const char* can_switch_names[CAN_SWITCH_COUNT] = {
    "Door Lock",
    "Door Unlock",
    "Windows Up",
    "Windows Down",
    "Lights",
    "Trunk Release",
    "Horn Beep",
    "Custom",
};

const char* can_switch_name(int idx) {
    if(idx < 0 || idx >= CAN_SWITCH_COUNT) return "?";
    return can_switch_names[idx];
}

static const char* can_function_labels[CanFuncCount] = {
    "Lock",
    "Unlock",
    "Windows",
    "Lights",
    "Trunk",
    "Horn",
    "Custom",
};

const char* can_function_label(CanFunction f) {
    if(f >= CanFuncCount) return "?";
    return can_function_labels[f];
}

void can_switch_display_name(const CanSwitchCfg* sw, int idx, char* dst, size_t size) {
    if(dst == NULL || size == 0) return;
    if(sw != NULL && sw->name[0] != '\0') {
        snprintf(dst, size, "%s", sw->name);
        return;
    }
    snprintf(dst, size, "%s", can_switch_name(idx));
}

const char* can_edit_error_label(CanEditError e) {
    switch(e) {
    case CanEditOk:
        return "OK";
    case CanEditBadId:
        return "Bad CAN ID (0 or out of range)";
    case CanEditBadDlc:
        return "Bad DLC (need 1..8)";
    case CanEditDupName:
        return "Name already used";
    case CanEditBadFunction:
        return "Bad function";
    default:
        return "?";
    }
}

CanEditError can_edit_validate(const CanConfig* cfg, int idx) {
    if(cfg == NULL || idx < 0 || idx >= CAN_SWITCH_COUNT) return CanEditBadId;
    const CanSwitchCfg* sw = &cfg->sw[idx];
    if(sw->dlc == 0) return CanEditOk; /* saved as NOT SET */
    if(sw->id == 0 || !can_id_valid(sw->id, sw->ext)) return CanEditBadId;
    if(sw->dlc < 1 || sw->dlc > CAN_DATA_MAX) return CanEditBadDlc;
    if(sw->function >= CanFuncCount) return CanEditBadFunction;
    if(sw->name[0] != '\0') {
        for(int i = 0; i < CAN_SWITCH_COUNT; i++) {
            if(i == idx) continue;
            if(cfg->sw[i].name[0] != '\0' && strcmp(cfg->sw[i].name, sw->name) == 0)
                return CanEditDupName;
            /* Also clash with another switch's fixed name. */
            if(cfg->sw[i].name[0] == '\0' && strcmp(can_switch_name(i), sw->name) == 0)
                return CanEditDupName;
        }
    }
    return CanEditOk;
}

static CanFunction can_default_function(int idx) {
    switch(idx) {
    case 0:
        return CanFuncLock;
    case 1:
        return CanFuncUnlock;
    case 2:
    case 3:
        return CanFuncWindows;
    case 4:
        return CanFuncLights;
    case 5:
        return CanFuncTrunk;
    case 6:
        return CanFuncHorn;
    default:
        return CanFuncCustom;
    }
}

void can_switch_reset(CanConfig* cfg, int idx) {
    if(cfg == NULL || idx < 0 || idx >= CAN_SWITCH_COUNT) return;
    CanSwitchCfg* sw = &cfg->sw[idx];
    sw->id = 0;
    sw->ext = false;
    sw->dlc = 0;
    memset(sw->data, 0, sizeof(sw->data));
    sw->configured = false;
    sw->name[0] = '\0';
    sw->function = can_default_function(idx);
}

const char* can_window_label(CanWindow w) {
    switch(w) {
    case CanWindowDriver:
        return "Driver";
    case CanWindowPassenger:
        return "Passenger";
    case CanWindowRearL:
        return "Rear L";
    case CanWindowRearR:
        return "Rear R";
    default:
        return "?";
    }
}

bool can_frame_send_allowed(
    const CanConfig* cfg,
    const CanSwitchCfg* frame,
    bool armed,
    CanSendReason* reason) {
    CanSendReason r = CanSendOk;
    bool ok = false;
    if(cfg == NULL || frame == NULL || !frame->configured) {
        r = CanSendNotConfigured;
    } else if(cfg->demo) {
        r = CanSendDemo;
    } else if(!cfg->tx_enabled) {
        r = CanSendTxDisabled;
    } else if(!armed) {
        r = CanSendNotArmed;
    } else {
        char tmp[8];
        if(!can_bitrate_sp_cmd(cfg->bitrate_kbps, frame->ext, tmp, sizeof(tmp))) {
            r = CanSendBitrateUnsupported;
        } else {
            ok = true;
        }
    }
    if(reason != NULL) *reason = r;
    return ok;
}

int can_switch_match(const CanConfig* cfg, uint32_t id, bool ext, const uint8_t* data, uint8_t dlc) {
    if(cfg == NULL || data == NULL) return -1;
    for(int i = 0; i < CAN_SWITCH_COUNT; i++) {
        const CanSwitchCfg* sw = &cfg->sw[i];
        if(!sw->configured) continue;
        if(sw->id != id || sw->ext != ext) continue;
        if(sw->dlc != dlc) continue;
        bool same = true;
        for(int k = 0; k < dlc; k++)
            if(sw->data[k] != data[k]) same = false;
        if(same) return i;
    }
    return -1;
}

bool can_id_valid(uint32_t id, bool ext) {
    return ext ? (id <= CAN_ID_29BIT_MAX) : (id <= CAN_ID_11BIT_MAX);
}

bool can_bitrate_sp_cmd(int bitrate_kbps, bool ext, char* out, size_t out_size) {
    const char* cmd = NULL;
    if(!ext) {
        if(bitrate_kbps == 500)
            cmd = "ATSP6";
        else if(bitrate_kbps == 250)
            cmd = "ATSP7";
        else if(bitrate_kbps == 125)
            cmd = "ATSP8";
    } else {
        if(bitrate_kbps == 500)
            cmd = "ATSPA";
        else if(bitrate_kbps == 250)
            cmd = "ATSPB";
        else if(bitrate_kbps == 125)
            cmd = "ATSPC";
    }
    if(cmd == NULL) return false;
    if(out == NULL || out_size == 0) return false;
    snprintf(out, out_size, "%s", cmd);
    return true;
}

static int can_hex_val(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool can_hex_parse(const char* s, uint32_t* out) {
    if(s == NULL || out == NULL) return false;
    while(*s == ' ' || *s == '\t')
        s++;
    if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if(*s == '\0') return false;
    uint64_t v = 0;
    int digits = 0;
    while(*s != '\0') {
        if(*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') break; /* end of token */
        int d = can_hex_val(*s);
        if(d < 0) return false;
        v = (v << 4) | (uint64_t)d;
        digits++;
        if(v > 0xFFFFFFFFu) return false;
        s++;
    }
    if(digits == 0) return false;
    *out = (uint32_t)v;
    return true;
}

void can_fmt_id(char* dst, size_t size, uint32_t id, bool ext) {
    if(dst == NULL || size == 0) return;
    if(ext)
        snprintf(dst, size, "0x%08lX", (unsigned long)id);
    else
        snprintf(dst, size, "0x%03lX", (unsigned long)id);
}

void can_fmt_data(char* dst, size_t size, const uint8_t* data, uint8_t dlc) {
    if(dst == NULL || size == 0) return;
    dst[0] = '\0';
    if(dlc == 0 || data == NULL) return;
    size_t pos = 0;
    for(uint8_t i = 0; i < dlc && i < CAN_DATA_MAX; i++) {
        int n = snprintf(dst + pos, size - pos, "%s%02X", (i > 0) ? " " : "", data[i]);
        if(n < 0 || (size_t)n >= size - pos) break;
        pos += (size_t)n;
    }
}

int can_parse_data_bytes(const char* s, uint8_t* out, size_t max) {
    if(s == NULL || out == NULL) return -1;
    int count = 0;
    while(*s != '\0') {
        while(*s == ' ' || *s == '\t')
            s++;
        if(*s == '\0' || *s == '\r' || *s == '\n') break;
        int hi = can_hex_val(*s);
        if(hi < 0) return -1;
        s++;
        if(*s == '\0') return -1;
        int lo = can_hex_val(*s);
        if(lo < 0) return -1;
        s++;
        if((size_t)count >= max) return -1;
        out[count++] = (uint8_t)((hi << 4) | lo);
    }
    return count;
}

bool can_frame_build(
    const CanSwitchCfg* sw,
    char* header_cmd,
    size_t header_size,
    char* data_cmd,
    size_t data_size) {
    if(sw == NULL || !sw->configured) return false;
    if(!can_id_valid(sw->id, sw->ext)) return false;
    if(sw->dlc < 1 || sw->dlc > CAN_DATA_MAX) return false;
    if(header_cmd == NULL || data_cmd == NULL) return false;
    if(sw->ext)
        snprintf(header_cmd, header_size, "ATSH%08lX", (unsigned long)sw->id);
    else
        snprintf(header_cmd, header_size, "ATSH%03lX", (unsigned long)sw->id);
    size_t pos = 0;
    data_cmd[0] = '\0';
    for(uint8_t i = 0; i < sw->dlc; i++) {
        int n = snprintf(data_cmd + pos, data_size - pos, "%02X", sw->data[i]);
        if(n < 0 || (size_t)n >= data_size - pos) return false;
        pos += (size_t)n;
    }
    return true;
}

bool can_send_allowed(const CanConfig* cfg, int idx, bool armed, CanSendReason* reason) {
    if(cfg == NULL || idx < 0 || idx >= CAN_SWITCH_COUNT) {
        if(reason != NULL) *reason = CanSendNotConfigured;
        return false;
    }
    return can_frame_send_allowed(cfg, &cfg->sw[idx], armed, reason);
}

const char* can_send_reason_label(CanSendReason reason) {
    switch(reason) {
    case CanSendOk:
        return "OK";
    case CanSendNotConfigured:
        return "NOT SET";
    case CanSendTxDisabled:
        return "TX OFF";
    case CanSendDemo:
        return "DEMO";
    case CanSendNotArmed:
        return "OK AGAIN TO SEND";
    case CanSendBitrateUnsupported:
        return "1M NOT SUPPORTED";
    default:
        return "?";
    }
}

void can_config_defaults(CanConfig* cfg) {
    if(cfg == NULL) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->tx_enabled = false;
    cfg->sound = true;
    cfg->demo = false;
    cfg->bitrate_kbps = CAN_BITRATE_DEFAULT;
    for(int i = 0; i < CAN_SWITCH_COUNT; i++) {
        cfg->sw[i].id = 0;
        cfg->sw[i].ext = false;
        cfg->sw[i].dlc = 0;
        cfg->sw[i].configured = false;
        cfg->sw[i].name[0] = '\0';
        cfg->sw[i].function = can_default_function(i);
    }
    for(int w = 0; w < CanWindowCount; w++) {
        cfg->win_up[w].id = 0;
        cfg->win_up[w].ext = false;
        cfg->win_up[w].dlc = 0;
        cfg->win_up[w].configured = false;
        cfg->win_up[w].name[0] = '\0';
        cfg->win_up[w].function = CanFuncWindows;
        cfg->win_down[w].id = 0;
        cfg->win_down[w].ext = false;
        cfg->win_down[w].dlc = 0;
        cfg->win_down[w].configured = false;
        cfg->win_down[w].name[0] = '\0';
        cfg->win_down[w].function = CanFuncWindows;
    }
}

bool can_config_serialize(const CanConfig* cfg, char* out, size_t out_size) {
    if(cfg == NULL || out == NULL || out_size == 0) return false;
    size_t pos = 0;
    int n = snprintf(
        out + pos,
        out_size - pos,
        "CAN-SWITCHES-V1\nTX=%d\nBITRATE=%d\nSOUND=%d\nDEMO=%d\n",
        cfg->tx_enabled ? 1 : 0,
        cfg->bitrate_kbps,
        cfg->sound ? 1 : 0,
        cfg->demo ? 1 : 0);
    if(n < 0 || (size_t)n >= out_size - pos) return false;
    pos += (size_t)n;
    for(int i = 0; i < CAN_SWITCH_COUNT; i++) {
        char data_buf[32];
        can_fmt_data(data_buf, sizeof(data_buf), cfg->sw[i].data, cfg->sw[i].dlc);
        n = snprintf(
            out + pos,
            out_size - pos,
            "SW%d ID=%08lX EXT=%d DLC=%d DATA=%s FUNC=%d NAME=%s\n",
            i,
            (unsigned long)cfg->sw[i].id,
            cfg->sw[i].ext ? 1 : 0,
            cfg->sw[i].dlc,
            data_buf,
            (int)cfg->sw[i].function,
            cfg->sw[i].name);
        if(n < 0 || (size_t)n >= out_size - pos) return false;
        pos += (size_t)n;
    }
    for(int w = 0; w < CanWindowCount; w++) {
        for(int d = 0; d < 2; d++) {
            const CanSwitchCfg* fr = (d == 0) ? &cfg->win_up[w] : &cfg->win_down[w];
            char data_buf[32];
            can_fmt_data(data_buf, sizeof(data_buf), fr->data, fr->dlc);
            n = snprintf(
                out + pos,
                out_size - pos,
                "WIN%d%c ID=%08lX EXT=%d DLC=%d DATA=%s\n",
                w,
                (d == 0) ? 'U' : 'D',
                (unsigned long)fr->id,
                fr->ext ? 1 : 0,
                fr->dlc,
                data_buf);
            if(n < 0 || (size_t)n >= out_size - pos) return false;
            pos += (size_t)n;
        }
    }
    return true;
}

/* Parse "KEY=VALUE" tokens from one line. Returns pointer to the
 * value for key, or NULL. */
static const char* can_line_value(const char* line, const char* key) {
    size_t klen = strlen(key);
    const char* p = line;
    while(*p != '\0') {
        while(*p == ' ' || *p == '\t')
            p++;
        if(strncmp(p, key, klen) == 0 && p[klen] == '=') return p + klen + 1;
        while(*p != '\0' && *p != ' ')
            p++;
    }
    return NULL;
}

static int can_parse_int(const char* s, int fallback) {
    if(s == NULL) return fallback;
    int v = 0;
    int sign = 1;
    if(*s == '-') {
        sign = -1;
        s++;
    }
    if(*s < '0' || *s > '9') return fallback;
    while(*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v * sign;
}

/* Copy a DATA value (hex bytes) up to the next KEY= token on the
 * line, so trailing FUNC=/NAME= tokens are not fed to the hex
 * parser. */
static void can_data_value_copy(const char* v, char* dst, size_t size) {
    size_t i = 0;
    while(v[i] != '\0' && i + 1 < size) {
        if(v[i] == ' ') {
            size_t j = i + 1;
            while(v[j] >= 'A' && v[j] <= 'Z')
                j++;
            if(v[j] == '=') break;
        }
        dst[i] = v[i];
        i++;
    }
    dst[i] = '\0';
}

bool can_config_parse(const char* text, CanConfig* cfg) {
    if(text == NULL || cfg == NULL) return false;
    can_config_defaults(cfg);
    char line[128];
    const char* p = text;
    while(*p != '\0') {
        size_t i = 0;
        while(*p != '\0' && *p != '\n' && i < sizeof(line) - 1)
            line[i++] = *p++;
        line[i] = '\0';
        if(*p == '\n') p++;
        if(line[0] == '\0') continue;
        const char* v;
        if((v = can_line_value(line, "TX")) != NULL)
            cfg->tx_enabled = can_parse_int(v, 0) != 0;
        else if((v = can_line_value(line, "BITRATE")) != NULL) {
            int b = can_parse_int(v, CAN_BITRATE_DEFAULT);
            if(b == 125 || b == 250 || b == 500 || b == 1000) cfg->bitrate_kbps = b;
        } else if((v = can_line_value(line, "SOUND")) != NULL)
            cfg->sound = can_parse_int(v, 1) != 0;
        else if((v = can_line_value(line, "DEMO")) != NULL)
            cfg->demo = can_parse_int(v, 0) != 0;
        else if(line[0] == 'S' && line[1] == 'W' && line[2] >= '0' && line[2] <= '9') {
            int idx = line[2] - '0';
            if(idx < CAN_SWITCH_COUNT) {
                CanSwitchCfg* sw = &cfg->sw[idx];
                uint32_t id = 0;
                if((v = can_line_value(line, "ID")) != NULL) {
                    if(can_hex_parse(v, &id)) sw->id = id;
                }
                if((v = can_line_value(line, "EXT")) != NULL) sw->ext = can_parse_int(v, 0) != 0;
                if((v = can_line_value(line, "DLC")) != NULL) {
                    int d = can_parse_int(v, 0);
                    if(d >= 0 && d <= (int)CAN_DATA_MAX) sw->dlc = (uint8_t)d;
                }
                if((v = can_line_value(line, "DATA")) != NULL) {
                    char dv[48];
                    can_data_value_copy(v, dv, sizeof(dv));
                    uint8_t buf[CAN_DATA_MAX];
                    int n = can_parse_data_bytes(dv, buf, sizeof(buf));
                    if(n >= 0) {
                        for(int k = 0; k < n; k++)
                            sw->data[k] = buf[k];
                        if(sw->dlc == 0) sw->dlc = (uint8_t)n;
                    }
                }
                if((v = can_line_value(line, "FUNC")) != NULL) {
                    int f = can_parse_int(v, (int)can_default_function(idx));
                    if(f >= 0 && f < CanFuncCount) sw->function = (CanFunction)f;
                }
                if((v = can_line_value(line, "NAME")) != NULL) {
                    /* NAME is last on the line: take the rest. */
                    size_t len = strlen(v);
                    while(len > 0 && (v[len - 1] == ' ' || v[len - 1] == '\r'))
                        len--;
                    if(len >= sizeof(sw->name)) len = sizeof(sw->name) - 1;
                    memcpy(sw->name, v, len);
                    sw->name[len] = '\0';
                }
                sw->configured =
                    (sw->dlc >= 1 && sw->dlc <= CAN_DATA_MAX && can_id_valid(sw->id, sw->ext) &&
                     sw->id != 0);
            }
        } else if(
            line[0] == 'W' && line[1] == 'I' && line[2] == 'N' && line[3] >= '0' &&
            line[3] <= '3' && (line[4] == 'U' || line[4] == 'D')) {
            int w = line[3] - '0';
            CanSwitchCfg* fr = (line[4] == 'U') ? &cfg->win_up[w] : &cfg->win_down[w];
            uint32_t id = 0;
            if((v = can_line_value(line, "ID")) != NULL) {
                if(can_hex_parse(v, &id)) fr->id = id;
            }
            if((v = can_line_value(line, "EXT")) != NULL) fr->ext = can_parse_int(v, 0) != 0;
            if((v = can_line_value(line, "DLC")) != NULL) {
                int d = can_parse_int(v, 0);
                if(d >= 0 && d <= (int)CAN_DATA_MAX) fr->dlc = (uint8_t)d;
            }
            if((v = can_line_value(line, "DATA")) != NULL) {
                char dv[48];
                can_data_value_copy(v, dv, sizeof(dv));
                uint8_t buf[CAN_DATA_MAX];
                int n = can_parse_data_bytes(dv, buf, sizeof(buf));
                if(n >= 0) {
                    for(int k = 0; k < n; k++)
                        fr->data[k] = buf[k];
                    if(fr->dlc == 0) fr->dlc = (uint8_t)n;
                }
            }
            fr->configured =
                (fr->dlc >= 1 && fr->dlc <= CAN_DATA_MAX && can_id_valid(fr->id, fr->ext) &&
                 fr->id != 0);
        }
    }
    return true;
}

bool can_resp_is_error(const char* line) {
    if(line == NULL) return false;
    return (
        strstr(line, "NO DATA") != NULL || strstr(line, "UNABLE TO CONNECT") != NULL ||
        strstr(line, "STOPPED") != NULL || strstr(line, "BUFFER FULL") != NULL ||
        strstr(line, "ERROR") != NULL || strcmp(line, "?") == 0);
}

bool can_parse_monitor_line(const char* line, uint32_t* id, bool* ext, uint8_t* data, uint8_t* dlc) {
    if(line == NULL || id == NULL || ext == NULL || data == NULL || dlc == NULL) return false;
    while(*line == ' ' || *line == '\t')
        line++;
    if(*line == '\0' || *line == '>' || *line == '\r' || *line == '\n') return false;
    if(can_resp_is_error(line)) return false;
    /* First token = CAN ID in hex (3 digits 11-bit, 8 digits 29-bit). */
    char id_tok[16];
    size_t i = 0;
    while(line[i] != '\0' && line[i] != ' ' && line[i] != '\t' && i < sizeof(id_tok) - 1) {
        id_tok[i] = line[i];
        i++;
    }
    id_tok[i] = '\0';
    if(i < 3 || i > 8) return false;
    uint32_t v = 0;
    if(!can_hex_parse(id_tok, &v)) return false;
    bool is_ext = (i > 3) || (v > CAN_ID_11BIT_MAX);
    if(!can_id_valid(v, is_ext)) return false;
    /* Rest of the line = data bytes. */
    int n = can_parse_data_bytes(line + i, data, CAN_DATA_MAX);
    if(n < 0) return false;
    *id = v;
    *ext = is_ext;
    *dlc = (uint8_t)n;
    return true;
}
