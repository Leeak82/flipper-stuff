/* fw_parse_test.c — host test for the FIRMWARE's beacon parsing.
 *
 * Compiles the REAL firmware/main/pmf_audit.c with stubbed ESP-IDF
 * headers (tests/stubs/), so the RSN AKM mapping, the WPS TLV parsing
 * and the AP wire format are tested — not re-implemented in the test.
 *
 * Run (from the repo root):
 *   gcc -Wall -Wextra -Ifirmware/tests/stubs -o /tmp/fw_parse_test \
 *       firmware/tests/fw_parse_test.c firmware/tests/esp_stubs.c \
 *       && /tmp/fw_parse_test
 *
 * AKM suite numbers are IEEE 802.11-2020 Table 9-151 as implemented in
 * hostapd wpa_common.h: 6 = PSK-SHA256, 19 = FT-PSK SHA-384,
 * 20 = PSK SHA-384, 21 = PASN, 22 = FT 802.1X SHA-384,
 * 23 = 802.1X SHA-384, 24 = SAE EXT KEY, 25 = FT SAE EXT KEY,
 * 10 = AP-PEER-KEY, 7 = TDLS.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>

#include "../main/pmf_audit.c"

static int failures = 0;

#define CHECK(cond, msg)                                        \
    do {                                                        \
        if(!(cond)) {                                           \
            printf("FAIL: %s (line %d)\n", msg, __LINE__);      \
            failures++;                                         \
        }                                                       \
    } while(0)

/* ------------------------------------------------------------------ */
/* RSN IE builder                                                      */
/* ------------------------------------------------------------------ */

/* Build a minimal RSN IE body: version 1, group CCMP, one pairwise
 * CCMP, the given AKM list, RSN caps. Returns the body length. */
static size_t build_rsn(uint8_t* buf, const uint8_t* akms, int nakms, uint16_t caps) {
    size_t p = 0;
    buf[p++] = 0x01;
    buf[p++] = 0x00; /* version 1 */
    buf[p++] = 0x00;
    buf[p++] = 0x0F;
    buf[p++] = 0xAC;
    buf[p++] = 0x04; /* group cipher CCMP */
    buf[p++] = 0x01;
    buf[p++] = 0x00; /* pairwise count 1 */
    buf[p++] = 0x00;
    buf[p++] = 0x0F;
    buf[p++] = 0xAC;
    buf[p++] = 0x04; /* pairwise CCMP */
    buf[p++] = (uint8_t)nakms;
    buf[p++] = 0x00; /* AKM count */
    for(int i = 0; i < nakms; i++) {
        buf[p++] = 0x00;
        buf[p++] = 0x0F;
        buf[p++] = 0xAC;
        buf[p++] = akms[i];
    }
    buf[p++] = (uint8_t)(caps & 0xFF);
    buf[p++] = (uint8_t)(caps >> 8); /* RSN caps (MFPC bit 6, MFPR bit 7) */
    return p;
}

static void check_akm(const uint8_t* akms, int nakms, const char* want_enc, const char* msg) {
    ap_entry_t ap;
    uint8_t rsn[128];
    memset(&ap, 0, sizeof(ap));
    size_t n = build_rsn(rsn, akms, nakms, 0x00C0); /* MFPC + MFPR */
    parse_rsn_ie(rsn, n, &ap);
    CHECK(strcmp(encryption_string(&ap), want_enc) == 0, msg);
}

static void test_akm(void) {
    /* Bug 1: AKM 6 is PSK-SHA256, not enterprise. */
    check_akm((uint8_t[]){6}, 1, "WPA2", "AKM 6 only -> WPA2, not WPA2-ENT");
    check_akm((uint8_t[]){8, 6}, 2, "WPA2-WPA3", "SAE + AKM 6 -> WPA2-WPA3, not WPA3-ENT");
    /* Baselines that must not change. */
    check_akm((uint8_t[]){2}, 1, "WPA2", "AKM 2 (PSK) -> WPA2");
    check_akm((uint8_t[]){8}, 1, "WPA3", "AKM 8 (SAE) -> WPA3");
    check_akm((uint8_t[]){1}, 1, "WPA2-ENT", "AKM 1 (802.1X) -> WPA2-ENT");
    check_akm((uint8_t[]){8, 1}, 2, "WPA3-ENT", "SAE + AKM 1 -> WPA3-ENT");
    check_akm((uint8_t[]){4}, 1, "WPA2", "AKM 4 (FT PSK) -> WPA2");
    check_akm((uint8_t[]){3}, 1, "WPA2-ENT", "AKM 3 (FT 802.1X) -> WPA2-ENT");
    check_akm((uint8_t[]){5}, 1, "WPA2-ENT", "AKM 5 (802.1X SHA-256) -> WPA2-ENT");
    /* Newly mapped families. */
    check_akm((uint8_t[]){11}, 1, "WPA2-ENT", "AKM 11 (Suite-B) -> WPA2-ENT");
    check_akm((uint8_t[]){12}, 1, "WPA2-ENT", "AKM 12 (CNSA SHA-384) -> WPA2-ENT");
    check_akm((uint8_t[]){13}, 1, "WPA2-ENT", "AKM 13 (FT 802.1X SHA-384) -> WPA2-ENT");
    check_akm((uint8_t[]){14}, 1, "WPA2-ENT", "AKM 14 (FILS SHA-256) -> WPA2-ENT");
    check_akm((uint8_t[]){15}, 1, "WPA2-ENT", "AKM 15 (FILS SHA-384) -> WPA2-ENT");
    check_akm((uint8_t[]){16}, 1, "WPA2-ENT", "AKM 16 (FT FILS SHA-256) -> WPA2-ENT");
    check_akm((uint8_t[]){17}, 1, "WPA2-ENT", "AKM 17 (FT FILS SHA-384) -> WPA2-ENT");
    check_akm((uint8_t[]){19}, 1, "WPA2", "AKM 19 (FT-PSK SHA-384) -> WPA2");
    check_akm((uint8_t[]){20}, 1, "WPA2", "AKM 20 (PSK SHA-384) -> WPA2");
    check_akm((uint8_t[]){22}, 1, "WPA2-ENT", "AKM 22 (FT 802.1X SHA-384) -> WPA2-ENT");
    check_akm((uint8_t[]){23}, 1, "WPA2-ENT", "AKM 23 (802.1X SHA-384) -> WPA2-ENT");
    check_akm((uint8_t[]){24}, 1, "WPA3", "AKM 24 (SAE EXT KEY) -> WPA3");
    check_akm((uint8_t[]){25}, 1, "WPA3", "AKM 25 (FT SAE EXT KEY) -> WPA3");
    check_akm((uint8_t[]){18}, 1, "OWE", "AKM 18 (OWE) -> OWE");
    /* Deliberately unhandled: TDLS / AP-PEER-KEY / PASN fall to the
     * "WPA2" default label for an RSN IE with no known AKM. */
    check_akm((uint8_t[]){7}, 1, "WPA2", "AKM 7 (TDLS) unhandled -> WPA2 default");
    check_akm((uint8_t[]){10}, 1, "WPA2", "AKM 10 (AP-PEER-KEY) unhandled -> WPA2 default");
    check_akm((uint8_t[]){21}, 1, "WPA2", "AKM 21 (PASN) unhandled -> WPA2 default");
}

/* ------------------------------------------------------------------ */
/* WPS TLV / AP-line tests                                             */
/* ------------------------------------------------------------------ */

static size_t add_tlv(uint8_t* buf, uint16_t type, const uint8_t* val, uint16_t vlen) {
    buf[0] = (uint8_t)(type >> 8);
    buf[1] = (uint8_t)(type & 0xFF);
    buf[2] = (uint8_t)(vlen >> 8);
    buf[3] = (uint8_t)(vlen & 0xFF);
    memcpy(buf + 4, val, vlen);
    return 4 + (size_t)vlen;
}

/* Build a beacon IE blob: SSID "Test", RSN (AKM 6, MFPC+MFPR), then a
 * WPS vendor IE carrying `tlvs` (NULL = no WPS IE at all). Returns the
 * blob length. */
static size_t build_beacon_ies(uint8_t* ies, const uint8_t* tlvs, size_t tlv_len) {
    size_t p = 0;
    uint8_t rsn[128];
    size_t rsn_len = build_rsn(rsn, (uint8_t[]){6}, 1, 0x00C0);

    ies[p++] = 0;
    ies[p++] = 4; /* SSID "Test" */
    memcpy(ies + p, "Test", 4);
    p += 4;

    ies[p++] = 48;
    ies[p++] = (uint8_t)rsn_len;
    memcpy(ies + p, rsn, rsn_len);
    p += rsn_len;

    if(tlvs != NULL) {
        size_t wps_len = 4 + tlv_len;
        ies[p++] = 221;
        ies[p++] = (uint8_t)wps_len;
        ies[p++] = 0x00;
        ies[p++] = 0x50;
        ies[p++] = 0xF2;
        ies[p++] = 0x04; /* WPS vendor IE */
        memcpy(ies + p, tlvs, tlv_len);
        p += tlv_len;
    }
    return p;
}

static char captured[256];

static void capture_ap_line(const ap_entry_t* ap) {
    int saved_fd = dup(STDOUT_FILENO);
    fflush(stdout);
    FILE* tmp = freopen("/tmp/fw_apline.txt", "w", stdout);
    if(tmp == NULL) {
        CHECK(0, "freopen for capture failed");
        return;
    }
    print_ap_line(ap);
    fflush(stdout);
    dup2(saved_fd, STDOUT_FILENO);
    close(saved_fd);
    FILE* f = fopen("/tmp/fw_apline.txt", "r");
    if(f == NULL) {
        CHECK(0, "reopen capture file failed");
        return;
    }
    size_t n = fread(captured, 1, sizeof(captured) - 1, f);
    captured[n] = '\0';
    fclose(f);
}

/* Run one WPS scenario: parse the beacon IEs, check the struct flags,
 * then check the exact emitted AP line. */
static void check_wps(const char* msg, const uint8_t* tlvs, size_t tlv_len,
                      bool want_wps, bool want_configured, bool want_locked,
                      const char* want_line) {
    ap_entry_t ap;
    uint8_t ies[512];
    memset(&ap, 0, sizeof(ap));
    memcpy(ap.bssid, (uint8_t[]){0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}, 6);
    ap.channel = 6;
    ap.rssi = -50;
    size_t n = build_beacon_ies(ies, tlvs, tlv_len);
    parse_beacon_ies(ies, n, &ap);
    CHECK(ap.wps == want_wps, msg);
    CHECK(ap.wps_configured == want_configured, msg);
    CHECK(ap.wps_locked == want_locked, msg);
    capture_ap_line(&ap);
    CHECK(strcmp(captured, want_line) == 0, msg);
}

static void test_wps(void) {
    uint8_t tlvs[64];
    size_t n;
    uint8_t state2 = 2, state1 = 1, locked1 = 1, locked0 = 0;

    /* Bug 2: WPS Configured + unlocked -> wps=1, wps_adv=0. */
    n = 0;
    n += add_tlv(tlvs + n, 0x1044, &state2, 1);
    n += add_tlv(tlvs + n, 0x1057, &locked0, 1);
    check_wps("WPS configured+unlocked -> wps=1", tlvs, n, true, true, false,
              "AP|aa:bb:cc:dd:ee:ff|VGVzdA==|6|-50|WPA2|1|1|0|1|0|0\n");

    /* WPS Configured + locked -> wps=0, wps_adv=1. */
    n = 0;
    n += add_tlv(tlvs + n, 0x1044, &state2, 1);
    n += add_tlv(tlvs + n, 0x1057, &locked1, 1);
    check_wps("WPS configured+locked -> wps_adv=1", tlvs, n, true, true, true,
              "AP|aa:bb:cc:dd:ee:ff|VGVzdA==|6|-50|WPA2|1|1|0|0|0|1\n");

    /* WPS Unconfigured -> wps=0, wps_adv=1. */
    n = 0;
    n += add_tlv(tlvs + n, 0x1044, &state1, 1);
    check_wps("WPS unconfigured -> wps_adv=1", tlvs, n, true, false, false,
              "AP|aa:bb:cc:dd:ee:ff|VGVzdA==|6|-50|WPA2|1|1|0|0|0|1\n");

    /* No State attribute at all -> not confirmed configured. */
    n = 0;
    n += add_tlv(tlvs + n, 0x1057, &locked0, 1);
    check_wps("WPS no State attr -> wps_adv=1", tlvs, n, true, false, false,
              "AP|aa:bb:cc:dd:ee:ff|VGVzdA==|6|-50|WPA2|1|1|0|0|0|1\n");

    /* Unknown TLV before the State attribute: skipped, State still found. */
    n = 0;
    n += add_tlv(tlvs + n, 0x1049, (uint8_t*)"Router", 6); /* Device Name */
    n += add_tlv(tlvs + n, 0x1044, &state2, 1);
    check_wps("WPS unknown TLV skipped, State found", tlvs, n, true, true, false,
              "AP|aa:bb:cc:dd:ee:ff|VGVzdA==|6|-50|WPA2|1|1|0|1|0|0\n");

    /* Truncated TLV (declared length runs past the IE): no crash, the
     * AP is reported as advertised-only. */
    {
        uint8_t bad[16];
        size_t m = 0;
        bad[m++] = 0x10;
        bad[m++] = 0x44; /* type 0x1044 */
        bad[m++] = 0x00;
        bad[m++] = 0x0A; /* length 10, but only 2 bytes follow */
        bad[m++] = 0x02;
        bad[m++] = 0x00;
        check_wps("WPS truncated TLV -> no crash, wps_adv=1", bad, m, true, false, false,
                  "AP|aa:bb:cc:dd:ee:ff|VGVzdA==|6|-50|WPA2|1|1|0|0|0|1\n");
    }

    /* No WPS IE at all -> wps=0, wps_adv=0. */
    check_wps("no WPS IE -> wps=0, wps_adv=0", NULL, 0, false, false, false,
              "AP|aa:bb:cc:dd:ee:ff|VGVzdA==|6|-50|WPA2|1|1|0|0|0|0\n");
}

int main(void) {
    /* Unbuffered stdout so the capture tests (which redirect fd 1)
     * cannot lose buffered output. */
    setvbuf(stdout, NULL, _IONBF, 0);
    test_akm();
    test_wps();
    if(failures == 0) {
        printf("All firmware host tests passed.\n");
        return 0;
    }
    printf("%d firmware test(s) FAILED.\n", failures);
    return 1;
}
