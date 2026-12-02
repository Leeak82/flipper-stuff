/*
 * host_test.c — host tests for key_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I. -o /tmp/key_logic_test tests/test_key.c key_logic.c
 *   /tmp/key_logic_test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "key_logic.h"

static int failures = 0;

#define CHECK(cond, msg)                                   \
    do {                                                   \
        if(!(cond)) {                                      \
            printf("FAIL: %s (line %d)\n", msg, __LINE__); \
            failures++;                                    \
        }                                                  \
    } while(0)

int main(void) {
    /* Frequency presets: 315 / 390 garage / 433.92 / 868.35. */
    CHECK(key_preset_freq(0) == 315000000u, "preset 0 is 315");
    CHECK(key_preset_freq(1) == 390000000u, "preset 1 is 390 garage");
    CHECK(key_preset_freq(2) == 433920000u, "preset 2 is 433.92");
    CHECK(key_preset_freq(3) == 868350000u, "preset 3 is 868.35");
    CHECK(key_preset_freq(99) == 433920000u, "preset OOB defaults 433.92");
    CHECK(strcmp(key_preset_label(1), "390.00") == 0, "preset label 390");
    CHECK(key_preset_next(3, 1) == 0, "preset wraps forward");
    CHECK(key_preset_next(0, -1) == 3, "preset wraps backward");
    CHECK(key_preset_next(1, 0) == 1, "preset no step");

    /* Classification: Dynamic type -> rolling, never replayable. */
    KeyClassification c = key_classify("KeeLoq", true);
    CHECK(c.cls == KeyClassRolling, "KeeLoq dynamic is rolling");
    CHECK(!c.replay_reliable, "rolling not replayable");
    CHECK(strcmp(c.label, "ROLLING") == 0, "rolling label");
    /* Known rolling name even if type says static (backstop). */
    c = key_classify("Nice Flor-S", false);
    CHECK(c.cls == KeyClassRolling, "Nice Flor-S name is rolling");
    c = key_classify("Faac SLH", false);
    CHECK(c.cls == KeyClassRolling, "Faac SLH is rolling");
    /* Fixed protocols replay. */
    c = key_classify("Princeton", false);
    CHECK(c.cls == KeyClassFixed, "Princeton is fixed");
    CHECK(c.replay_reliable, "fixed is replayable");
    CHECK(strcmp(c.label, "FIXED") == 0, "fixed label");
    c = key_classify("CAME 12bit", false);
    CHECK(c.cls == KeyClassFixed, "CAME 12bit is fixed");
    /* Named static protocol defaults to fixed. */
    c = key_classify("SomeStatic", false);
    CHECK(c.cls == KeyClassFixed, "named static defaults fixed");
    /* Unknown / empty protocol. */
    c = key_classify("", false);
    CHECK(c.cls == KeyClassUnknown, "empty protocol unknown");
    CHECK(!c.replay_reliable, "unknown not replayable");
    c = key_classify(NULL, false);
    CHECK(c.cls == KeyClassUnknown, "NULL protocol unknown");
    /* Dynamic beats a fixed-sounding name. */
    c = key_classify("Princeton", true);
    CHECK(c.cls == KeyClassRolling, "dynamic beats fixed name");

    /* Kind labels. */
    CHECK(strcmp(key_kind_label(KeyKindCar), "Car Fob") == 0, "car label");
    CHECK(strcmp(key_kind_label(KeyKindGarage), "Garage Remote") == 0, "garage label");
    CHECK(strcmp(key_kind_short(KeyKindGarage), "GARAGE") == 0, "garage short");

    /* Name sanitising. */
    char out[32];
    CHECK(key_sanitize_name("Truck Fob", out, sizeof(out)), "sanitize truck fob");
    CHECK(strcmp(out, "Truck Fob") == 0, "sanitize keeps spaces");
    CHECK(key_sanitize_name("  Garage   Door  ", out, sizeof(out)), "sanitize trims/collapses");
    CHECK(strcmp(out, "Garage Door") == 0, "sanitize collapsed");
    CHECK(key_sanitize_name("Key#1!", out, sizeof(out)), "sanitize strips punctuation");
    CHECK(strcmp(out, "Key1") == 0, "sanitize stripped #!");
    CHECK(!key_sanitize_name("!!!", out, sizeof(out)), "sanitize !!! is empty");
    CHECK(!key_sanitize_name("", out, sizeof(out)), "sanitize empty fails");
    CHECK(!key_sanitize_name(NULL, out, sizeof(out)), "sanitize NULL fails");

    /* Filenames. */
    char fn[40];
    CHECK(key_build_filename("Truck Fob", fn, sizeof(fn)), "filename truck fob");
    CHECK(strcmp(fn, "Truck_Fob.sub") == 0, "filename underscores");
    CHECK(key_build_filename("Garage Door", fn, sizeof(fn)), "filename garage");
    CHECK(strcmp(fn, "Garage_Door.sub") == 0, "filename garage door");
    CHECK(!key_build_filename("!!!", fn, sizeof(fn)), "filename !!! fails");
    char sc[40];
    CHECK(key_sidecar_filename("Truck_Fob.sub", sc, sizeof(sc)), "sidecar name");
    CHECK(strcmp(sc, "Truck_Fob.txt") == 0, "sidecar is .txt");
    CHECK(!key_sidecar_filename("Truck_Fob.txt", sc, sizeof(sc)), "sidecar needs .sub");
    CHECK(!key_sidecar_filename("x.sub", sc, 4), "sidecar too small fails");

    /* Formatting. */
    char buf[32];
    key_fmt_freq(buf, sizeof(buf), 433920000u);
    CHECK(strcmp(buf, "433.920 MHz") == 0, "fmt 433.920");
    key_fmt_freq(buf, sizeof(buf), 315000000u);
    CHECK(strcmp(buf, "315.000 MHz") == 0, "fmt 315");
    key_fmt_rssi(buf, sizeof(buf), -72.4f);
    CHECK(strcmp(buf, "72 dBm") == 0 || strcmp(buf, "-72 dBm") == 0, "fmt -72");
    /* The rssi formatter must keep the minus sign. */
    CHECK(buf[0] == '-', "fmt rssi keeps minus");

    /* Sidecar round-trip. */
    char meta[256];
    key_render_meta(
        meta, sizeof(meta), "Truck Fob", KeyKindCar, "KeeLoq", 315000000u, KeyClassRolling, "12-02");
    KeyMeta m;
    CHECK(key_parse_meta(meta, &m), "parse rendered meta");
    CHECK(strcmp(m.name, "Truck Fob") == 0, "meta name");
    CHECK(m.kind == KeyKindCar, "meta kind car");
    CHECK(strcmp(m.protocol, "KeeLoq") == 0, "meta protocol");
    CHECK(m.freq_hz == 315000000u, "meta freq");
    CHECK(m.cls == KeyClassRolling, "meta class rolling");
    CHECK(strcmp(m.date, "12-02") == 0, "meta date");
    /* Missing name fails; missing other fields get defaults. */
    CHECK(!key_parse_meta("Kind=CAR\n", &m), "parse without name fails");
    CHECK(key_parse_meta("Name=Garage\n", &m), "parse name-only ok");
    CHECK(m.kind == KeyKindOther, "name-only kind defaults other");
    CHECK(m.cls == KeyClassUnknown, "name-only class defaults unknown");
    CHECK(m.freq_hz == 0, "name-only freq defaults 0");
    CHECK(
        key_parse_meta("Name=X\nKind=GARAGE\nClass=FIXED\nFreq=390000000\n", &m),
        "parse garage fixed");
    CHECK(
        m.kind == KeyKindGarage && m.cls == KeyClassFixed && m.freq_hz == 390000000u,
        "garage fixed fields");

    if(failures == 0) {
        printf("All Key Backup logic tests passed.\n");
        return 0;
    }
    printf("%d test(s) failed.\n", failures);
    return 1;
}
