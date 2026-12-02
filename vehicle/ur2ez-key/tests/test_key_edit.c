/* Host tests for Key Backup live rename (hub edit feature).
 * Pure logic only: sanitize, rename filename mapping, sidecar
 * mapping, duplicate detection as the UI does it (filename
 * compare over the saved list). */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "../key_logic.h"

static int checks = 0;
static int failures = 0;

#define CHECK(cond)                                   \
    do {                                              \
        checks++;                                     \
        if(!(cond)) {                                 \
            failures++;                               \
            printf("FAIL %d: %s\n", __LINE__, #cond); \
        }                                             \
    } while(0)

static bool filename_in_list(const char* name, const char* list[], int count) {
    for(int i = 0; i < count; i++) {
        if(strcmp(list[i], name) == 0) return true;
    }
    return false;
}

int main(void) {
    char out[KEY_FILENAME_MAX + 1];

    /* Rename filename mapping (same as a new save). */
    CHECK(key_rename_filename("Truck Fob", out, sizeof(out)));
    CHECK(strcmp(out, "Truck_Fob.sub") == 0);
    CHECK(key_rename_filename("garage-door 2", out, sizeof(out)));
    CHECK(strcmp(out, "garage-door_2.sub") == 0);
    /* Same name maps back to the same filename (no-op case). */
    CHECK(key_rename_filename("Truck Fob", out, sizeof(out)));
    CHECK(strcmp(out, "Truck_Fob.sub") == 0);
    /* Bad names rejected. */
    CHECK(!key_rename_filename("", out, sizeof(out)));
    CHECK(!key_rename_filename("   ", out, sizeof(out)));
    CHECK(!key_rename_filename("!!!", out, sizeof(out)));
    /* Sanitizing: illegal chars dropped, spaces collapsed. */
    CHECK(key_rename_filename("My Truck! Fob #1", out, sizeof(out)));
    CHECK(strcmp(out, "My_Truck_Fob_1.sub") == 0);
    CHECK(key_rename_filename("  Spare   Key  ", out, sizeof(out)));
    CHECK(strcmp(out, "Spare_Key.sub") == 0);

    /* Sidecar mapping for the renamed file. */
    char side[KEY_FILENAME_MAX + 1];
    CHECK(key_sidecar_filename("Truck_Fob.sub", side, sizeof(side)));
    CHECK(strcmp(side, "Truck_Fob.txt") == 0);
    CHECK(!key_sidecar_filename("Truck_Fob.txt", side, sizeof(side)));
    CHECK(!key_sidecar_filename("x.sub", side, 4)); /* too small */

    /* Duplicate detection (UI rule): a rename that lands on an
     * existing filename must be rejected. */
    const char* saved[] = {"Truck_Fob.sub", "Garage_Door.sub"};
    CHECK(filename_in_list("Truck_Fob.sub", saved, 2));
    CHECK(!filename_in_list("Spare_Key.sub", saved, 2));
    /* A rename to the key's OWN filename is not a duplicate. */
    CHECK(key_rename_filename("Truck Fob", out, sizeof(out)));
    CHECK(strcmp(out, "Truck_Fob.sub") == 0); /* same as its own file */

    /* key_build_filename agrees with the rename mapping. */
    char via_build[KEY_FILENAME_MAX + 1];
    CHECK(key_build_filename("Spare Key", via_build, sizeof(via_build)));
    CHECK(key_rename_filename("Spare Key", out, sizeof(out)));
    CHECK(strcmp(out, via_build) == 0);

    if(failures == 0) {
        printf("All Key Backup edit logic tests passed (%d checks).\n", checks);
        return 0;
    }
    printf("FAILED: %d/%d key edit checks failed.\n", failures, checks);
    return 1;
}
