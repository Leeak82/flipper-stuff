/*
 * host_test.c — host tests for volt_logic.c (gcc only, no SDK).
 *
 *   gcc -Wall -Wextra -I.. -o /tmp/volt_logic_test tests/host_test.c ../volt_logic.c
 *   /tmp/volt_logic_test
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "volt_logic.h"

static int failures = 0;

#define CHECK(cond, msg)                                     \
    do {                                                     \
        if(!(cond)) {                                        \
            printf("FAIL: %s (line %d)\n", msg, __LINE__);    \
            failures++;                                      \
        }                                                    \
    } while(0)

#define CHECK_CLOSE(a, b, msg) CHECK(fabsf((a) - (b)) < 0.001f, msg)

int main(void) {
    /* Ranges. */
    CHECK_CLOSE(volt_range_ratio(VoltRangeDirect), 1.0f, "direct ratio 1");
    CHECK_CLOSE(volt_range_ratio(VoltRangeDiv6), 6.0f, "div6 ratio 6");
    CHECK_CLOSE(volt_range_ratio(VoltRangeDiv11), 11.0f, "div11 ratio 11");
    CHECK_CLOSE(volt_range_full_scale_v(VoltRangeDirect), 2.048f, "direct FS 2.048 V");
    CHECK_CLOSE(volt_range_full_scale_v(VoltRangeDiv6), 12.288f, "div6 FS 12.288 V");
    CHECK_CLOSE(volt_range_full_scale_v(VoltRangeDiv11), 22.528f, "div11 FS 22.528 V");
    CHECK(strcmp(volt_range_label(VoltRangeDirect), "x1") == 0, "label x1");
    CHECK(strcmp(volt_range_label(VoltRangeDiv6), "x6") == 0, "label x6");
    CHECK(strcmp(volt_range_label(VoltRangeDiv11), "x11") == 0, "label x11");

    /* Scaling: raw mV at the pin -> displayed volts. */
    CHECK_CLOSE(volt_scale_mv_to_v(1000.0f, VoltRangeDirect), 1.0f, "1.000 V direct");
    CHECK_CLOSE(volt_scale_mv_to_v(2048.0f, VoltRangeDirect), 2.048f, "2.048 V direct");
    /* 12 V car battery through a 10k/2k divider: tap is 12/6 = 2.0 V. */
    CHECK_CLOSE(volt_scale_mv_to_v(2000.0f, VoltRangeDiv6), 12.0f, "12 V via x6");
    /* 12 V through a 10k/1k divider: tap is 12/11 = 1.091 V. */
    CHECK_CLOSE(volt_scale_mv_to_v(1091.0f, VoltRangeDiv11), 12.001f, "12 V via x11");
    /* 24 V through x11: tap is 24/11 = 2.182 V — over full scale,
     * so the ADC would saturate before this; scaling itself is still
     * linear, the clamp is in the app display. */
    CHECK_CLOSE(volt_scale_mv_to_v(2048.0f, VoltRangeDiv11), 22.528f, "22.528 V via x11 FS");
    CHECK_CLOSE(volt_scale_mv_to_v(-50.0f, VoltRangeDirect), 0.0f, "negative clamps to 0");

    /* Fuse verdicts. */
    CHECK(volt_fuse_verdict(2048.0f) == VoltFuseGood, "saturated = GOOD");
    CHECK(volt_fuse_verdict(3000.0f) == VoltFuseGood, "3.3 V feed = GOOD");
    CHECK(volt_fuse_verdict(1000.0f) == VoltFuseGood, "1000 mV boundary GOOD");
    CHECK(volt_fuse_verdict(999.0f) == VoltFuseSuspect, "999 mV SUSPECT");
    CHECK(volt_fuse_verdict(500.0f) == VoltFuseSuspect, "500 mV SUSPECT");
    CHECK(volt_fuse_verdict(151.0f) == VoltFuseSuspect, "151 mV SUSPECT");
    CHECK(volt_fuse_verdict(150.0f) == VoltFuseBlown, "150 mV boundary BLOWN");
    CHECK(volt_fuse_verdict(0.0f) == VoltFuseBlown, "0 mV BLOWN");
    CHECK(strcmp(volt_fuse_label(VoltFuseGood), "GOOD") == 0, "GOOD label");
    CHECK(strcmp(volt_fuse_label(VoltFuseSuspect), "SUSPECT") == 0, "SUSPECT label");
    CHECK(strcmp(volt_fuse_label(VoltFuseBlown), "BLOWN") == 0, "BLOWN label");

    /* Min/max. */
    VoltMinMax mm;
    volt_minmax_reset(&mm);
    CHECK(!mm.have, "minmax starts empty");
    volt_minmax_update(&mm, 12.0f);
    CHECK(mm.have && mm.min_v == 12.0f && mm.max_v == 12.0f, "first sample seeds");
    volt_minmax_update(&mm, 11.5f);
    volt_minmax_update(&mm, 12.6f);
    CHECK_CLOSE(mm.min_v, 11.5f, "min tracks");
    CHECK_CLOSE(mm.max_v, 12.6f, "max tracks");
    volt_minmax_reset(&mm);
    CHECK(!mm.have, "reset clears");

    if(failures == 0) {
        printf("All host tests passed.\n");
        return 0;
    }
    printf("%d test(s) failed.\n", failures);
    return 1;
}
