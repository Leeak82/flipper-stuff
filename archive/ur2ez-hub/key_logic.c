/*
 * key_logic.c — pure logic for Key Backup. See key_logic.h for the
 * honest-limits note: remote buttons only, never the immobilizer;
 * rolling codes do not replay from a single capture.
 */
#include "key_logic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- Frequency presets --- */

static const uint32_t key_freq_table[KEY_FREQ_COUNT] = {
    315000000u, /* car fobs, US */
    390000000u, /* garage openers (390 MHz band) */
    433920000u, /* car fobs / garage, EU + US */
    868350000u, /* garage / remotes, EU */
};

static const char* key_freq_labels[KEY_FREQ_COUNT] = {
    "315.00",
    "390.00",
    "433.92",
    "868.35",
};

uint32_t key_preset_freq(size_t idx) {
    if(idx >= KEY_FREQ_COUNT) idx = 2;
    return key_freq_table[idx];
}

const char* key_preset_label(size_t idx) {
    if(idx >= KEY_FREQ_COUNT) idx = 2;
    return key_freq_labels[idx];
}

size_t key_preset_next(size_t idx, int direction) {
    if(direction > 0) return (idx + 1) % KEY_FREQ_COUNT;
    if(direction < 0) return (idx + KEY_FREQ_COUNT - 1) % KEY_FREQ_COUNT;
    return idx;
}

/* --- Classification --- */

/* Known rolling-code protocol names (stock decoder names). The
 * decoder's Dynamic type is the primary signal; this table is a
 * backstop for names that imply rolling even if the type is
 * reported oddly, and for the warning text. */
static bool key_name_is_rolling(const char* name) {
    if(name == NULL) return false;
    static const char* rolling_names[] = {
        "KeeLoq",
        "Nice Flor-S",
        "Faac SLH",
        "CAME Atomo",
        "Alutech AT-4N",
        "Nero Sketch",
        "Somfy Telis",
        "Dooya",
        "KingGates Stylo 4K",
        "Hormann HSM",
        NULL,
    };
    for(size_t i = 0; rolling_names[i] != NULL; i++) {
        if(strstr(name, rolling_names[i]) != NULL) return true;
    }
    return false;
}

static bool key_name_is_fixed(const char* name) {
    if(name == NULL) return false;
    static const char* fixed_names[] = {
        "Princeton",
        "PT2262",
        "Holtek",
        "CAME 12bit",
        "CAME 24bit",
        "Linear",
        "Star Line",
        NULL,
    };
    for(size_t i = 0; fixed_names[i] != NULL; i++) {
        if(strstr(name, fixed_names[i]) != NULL) return true;
    }
    return false;
}

KeyClassification key_classify(const char* protocol_name, bool is_dynamic) {
    KeyClassification out;
    if(is_dynamic || key_name_is_rolling(protocol_name)) {
        out.cls = KeyClassRolling;
        out.replay_reliable = false;
        out.label = "ROLLING";
        out.warning = "Rolling code: capture will NOT work twice.";
    } else if(key_name_is_fixed(protocol_name)) {
        out.cls = KeyClassFixed;
        out.replay_reliable = true;
        out.label = "FIXED";
        out.warning = "Fixed code: replay should work.";
    } else if(protocol_name != NULL && protocol_name[0] != '\0') {
        /* A named protocol with a Static type: treat as fixed, but
         * the warning stays cautious — the decoder type is the
         * authority and it said Static, so replay is expected. */
        out.cls = KeyClassFixed;
        out.replay_reliable = true;
        out.label = "FIXED";
        out.warning = "Fixed code: replay should work.";
    } else {
        out.cls = KeyClassUnknown;
        out.replay_reliable = false;
        out.label = "UNKNOWN";
        out.warning = "Unknown protocol: test before relying on it.";
    }
    return out;
}

const char* key_kind_label(KeyKind kind) {
    switch(kind) {
    case KeyKindCar:
        return "Car Fob";
    case KeyKindGarage:
        return "Garage Remote";
    default:
        return "Other Remote";
    }
}

const char* key_kind_short(KeyKind kind) {
    switch(kind) {
    case KeyKindCar:
        return "CAR";
    case KeyKindGarage:
        return "GARAGE";
    default:
        return "OTHER";
    }
}

/* --- Names / filenames --- */

bool key_sanitize_name(const char* in, char* out, size_t out_size) {
    if(in == NULL || out == NULL || out_size < 2) return false;
    size_t w = 0;
    bool last_space = true; /* trims leading spaces */
    bool any = false;
    for(size_t i = 0; in[i] != '\0' && w + 1 < out_size; i++) {
        char c = in[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_';
        if(c == ' ' || c == '\t') {
            if(!last_space && w + 1 < out_size) {
                out[w++] = ' ';
                last_space = true;
            }
            continue;
        }
        if(!ok) continue;
        out[w++] = c;
        last_space = false;
        any = true;
    }
    /* Trim trailing space. */
    while(w > 0 && out[w - 1] == ' ')
        w--;
    out[w] = '\0';
    return any && w > 0;
}

bool key_build_filename(const char* name, char* out, size_t out_size) {
    char clean[KEY_NAME_MAX + 1];
    if(!key_sanitize_name(name, clean, sizeof(clean))) return false;
    if(out == NULL || out_size < 6) return false;
    size_t w = 0;
    for(size_t i = 0; clean[i] != '\0' && w + 5 < out_size; i++) {
        out[w++] = (clean[i] == ' ') ? '_' : clean[i];
    }
    if(w == 0) return false;
    memcpy(out + w, ".sub", 5); /* incl. NUL */
    return true;
}

bool key_rename_filename(const char* new_name, char* out, size_t out_size) {
    /* Same mapping as a new save: sanitize, spaces -> '_', ".sub".
     * The UI rejects a result that equals the old filename or
     * collides with another saved backup. */
    return key_build_filename(new_name, out, out_size);
}

bool key_sidecar_filename(const char* sub_filename, char* out, size_t out_size) {
    if(sub_filename == NULL || out == NULL || out_size < 5) return false;
    size_t len = strlen(sub_filename);
    if(len < 5 || strcmp(sub_filename + len - 4, ".sub") != 0) return false;
    if(len - 4 + 4 + 1 > out_size) return false;
    memcpy(out, sub_filename, len - 4);
    memcpy(out + len - 4, ".txt", 5);
    return true;
}

/* --- Formatting --- */

void key_fmt_freq(char* dst, size_t size, uint32_t freq_hz) {
    if(dst == NULL || size == 0) return;
    snprintf(
        dst,
        size,
        "%lu.%03lu MHz",
        (unsigned long)(freq_hz / 1000000u),
        (unsigned long)((freq_hz / 1000u) % 1000u));
}

void key_fmt_rssi(char* dst, size_t size, float rssi_dbm) {
    if(dst == NULL || size == 0) return;
    int v = (int)rssi_dbm;
    if(rssi_dbm < 0) v = (int)(rssi_dbm - 0.5f);
    snprintf(dst, size, "%d dBm", v);
}

/* --- Sidecar meta --- */

static KeyKind key_kind_from_short(const char* s) {
    if(s == NULL) return KeyKindOther;
    if(strcmp(s, "CAR") == 0) return KeyKindCar;
    if(strcmp(s, "GARAGE") == 0) return KeyKindGarage;
    return KeyKindOther;
}

static KeyClass key_class_from_label(const char* s) {
    if(s == NULL) return KeyClassUnknown;
    if(strcmp(s, "FIXED") == 0) return KeyClassFixed;
    if(strcmp(s, "ROLLING") == 0) return KeyClassRolling;
    return KeyClassUnknown;
}

/* Read one "Key=value" line; value is copied (no newline). */
static bool key_meta_line(const char* text, const char* key, char* out, size_t out_size) {
    size_t klen = strlen(key);
    const char* p = text;
    while(p != NULL && *p != '\0') {
        if(strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char* v = p + klen + 1;
            size_t i = 0;
            while(v[i] != '\0' && v[i] != '\n' && v[i] != '\r' && i + 1 < out_size) {
                out[i] = v[i];
                i++;
            }
            out[i] = '\0';
            return true;
        }
        p = strchr(p, '\n');
        if(p != NULL) p++;
    }
    return false;
}

bool key_parse_meta(const char* text, KeyMeta* out) {
    if(text == NULL || out == NULL) return false;
    memset(out, 0, sizeof(*out));
    out->kind = KeyKindOther;
    out->cls = KeyClassUnknown;
    char buf[64];
    if(!key_meta_line(text, "Name", out->name, sizeof(out->name))) return false;
    if(key_meta_line(text, "File", out->filename, sizeof(out->filename))) {
        /* keep */
    }
    if(key_meta_line(text, "Kind", buf, sizeof(buf))) out->kind = key_kind_from_short(buf);
    if(key_meta_line(text, "Protocol", out->protocol, sizeof(out->protocol))) {
        /* keep */
    }
    if(key_meta_line(text, "Freq", buf, sizeof(buf)))
        out->freq_hz = (uint32_t)strtoul(buf, NULL, 10);
    if(key_meta_line(text, "Class", buf, sizeof(buf))) out->cls = key_class_from_label(buf);
    key_meta_line(text, "Date", out->date, sizeof(out->date));
    return true;
}

void key_render_meta(
    char* dst,
    size_t size,
    const char* name,
    KeyKind kind,
    const char* protocol,
    uint32_t freq_hz,
    KeyClass cls,
    const char* date) {
    if(dst == NULL || size == 0) return;
    const char* cls_label = (cls == KeyClassFixed)   ? "FIXED" :
                            (cls == KeyClassRolling) ? "ROLLING" :
                                                       "UNKNOWN";
    snprintf(
        dst,
        size,
        "Name=%s\nKind=%s\nProtocol=%s\nFreq=%lu\nClass=%s\nDate=%s\n",
        name ? name : "",
        key_kind_short(kind),
        protocol ? protocol : "",
        (unsigned long)freq_hz,
        cls_label,
        date ? date : "");
}
