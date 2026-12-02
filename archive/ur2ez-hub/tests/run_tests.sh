#!/bin/sh
# run_tests.sh — host tests for the UR2EZ Hub (plain gcc, no SDK).
# Run from ~/workspace/ur2ez-hub:  ./tests/run_tests.sh
# Each module's pure-logic test is the same test the standalone app
# shipped with, copied unchanged apart from the header comment;
# test_hub.c covers hub menu routing + enter/exit resource state.
set -e
cd "$(dirname "$0")/.."
CC=${CC:-gcc}
CFLAGS="-Wall -Wextra -I."
TMPDIR_BIN="${TMPDIR:-/tmp}"

run_one() {
    name="$1"; test="$2"; src="$3"; libs="$4"
    echo "--- $name ---"
    $CC $CFLAGS -o "$TMPDIR_BIN/$name" "$test" $src $libs
    "$TMPDIR_BIN/$name"
}

run_one hub_logic_test tests/test_hub.c hub_logic.c ""
run_one obd_logic_test tests/test_obd.c obd_logic.c ""
run_one can_logic_test tests/test_can.c can_logic.c ""
run_one can_edit_test tests/test_can_edit.c can_logic.c ""
run_one key_logic_test tests/test_key.c key_logic.c ""
run_one key_edit_test tests/test_key_edit.c key_logic.c ""
run_one immo_logic_test tests/test_immo.c immo_logic.c ""

echo "ALL HOST TESTS PASSED"
