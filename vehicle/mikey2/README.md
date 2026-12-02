# UR2EZ Mikey2

**Mikey2 / Add Key for a vehicle you own, with a dealer-issued PIN. No bypass. No guessing.**

Made by UR2EZ. This is the Mikey2 module split out of the UR2EZ Hub into its own standalone `.fap` — every hub Mikey2 feature is here, nothing cut, nothing slimmed. The hub's single 187,308-byte `ur2ez_hub.fap` (v1.0) was too big to load on the Flipper, so the module was divided out so it fits. Same features, smaller app.

## v1.1 — BusFault fix (Dec 2, 2026)

v1.0 BusFaulted after the splash, on the way into the menu / module. Cause, measured with `arm-none-eabi-gcc -fstack-usage` on the real ARM build:

- **The crash point: `mikey2_show_no_pin()` (`mikey2.c`)** — it built the "No PIN? Read This" text in a **1,800-byte stack buffer (1,808-byte stack frame)** on a **4,096-byte app thread** (the hub ran the same code on an 8,192-byte stack). On top of the ViewDispatcher + submenu frames, that blew the stack on the exact path splash → menu → "No PIN? Read This", and the Cortex-M raised a BusFault. The text now goes straight into the heap `app->info_text[2400]` (never through `snprintf` with src == dst — that is UB).
- **Same stack pressure, fixed at the same time:** `mikey2_log_result()` (512-byte stack buffer, 584-byte frame, called from the 100 ms timer callback) and `mikey2_save_profile()` (256-byte stack buffer, 424-byte frame) now use heap fields in the malloc'd `Mikey2App` (`log_rec[512]`, `profile_text[256]`). Largest stack frame in the app is now **168 bytes** (was 1,808).
- **`main.c`: menu built once, not on every entry.** v1.0 ran `submenu_reset()` + re-add inside the menu view's enter callback on every splash → menu transition. The toggle label is now updated in place with `submenu_change_item_label` (the BlueScan/FreqID pattern — the submenu copies the label).
- **`main.c`: single run, no re-alloc loop.** v1.0 re-allocated the whole standalone dispatcher in a `while(1)` loop after `mikey2_run()` returned. Like the OBD/CAN/Key splits, the app now runs once and exits — **"Back to Hub" in the module menu exits the app** (there is no hub to return to).
- **Stack raised 4,096 → 8,192** in `application.fam` (the hub value).

**v1.1: `dist/mikey2.fap`, 38,468 bytes, Target 7, API 88.2, APPCHK passed, lint clean, host tests pass (137 mikey2 + 63 hub checks).** The crash cannot be reproduced on the VM (no Flipper here) — the fix is by measured stack frames + removing the unproven paths, and it needs a live test on the Flipper: splash → menu → "No PIN? Read This" first, then the toggle, then Demo.

## Features (all carried over from the hub, unchanged)

- **Vehicle profile** — make / model / year, saved to SD (`<name>.txt`).
- **PIN entry** — dealer-issued, **4-6 digits only**, shown as `****` after entry. Never hardcoded, never a default PIN, never logged in plain text, stored only in the vehicle profile file on SD.
- **SecurityAccess + Add Key flow** — connect via ELM327 UART, SecurityAccess with the PIN, Add Key / program transponder.
- **Verify + result log** — verify the new key starts / remote works, save the result (success/fail, date, vehicle — **NOT the PIN**) to `mikey2_log.txt`.
- **PIN-read status per make** — the support table says honestly which makes have a PIN read and which do not (see below).
- **Demo mode** — simulates the PIN + simulated success/fail so the UI can be tested with no car.
- **Guided procedures (no PIN needed)** — Chrysler Customer Learn (2 valid keys) and GM 30-minute relearn (3 × ~10-min cycles), with host-tested step machines and timers.
- **Generic UDS (ISO 14229)** — standard transport implemented (session `10 03`, seed `27 01`, key `27 02`, routine `31 01`), diagnostic conversation only. The seed→key algorithm is OEM-proprietary and cannot be computed; the app sends a key only if you type one in from your own licensed tool, after a double-confirm, **once per session**.

## Controls

- **Splash:** any key dismisses.
- **Menu:** Up/Down + OK. Back exits the app.
  - `Mikey2: OFF/ON` — the toggle (see below).
  - `Enter Mikey2` — opens the module.
  - `About` — about + limits.
  - `Exit`.
- **Inside the module:** same menus and flows as in the hub (vehicle, PIN, live, guide, Demo, info). "Back to Hub" on its menu exits the app (v1.1 — no hub to return to, same as the OBD/CAN/Key splits).

## How the ON/OFF toggle works

- **Default OFF.** The setting is saved in `/ext/apps_data/mikey2/settings.txt` (`mikey2=1` / `mikey2=0`) and survives restarts.
- **Turning ON asks once:** "Only use on a vehicle you own. PIN must be dealer-issued for that vehicle. No bypass." — **OK enables it**, Back cancels.
- **Turning OFF is one tap, no confirm.**
- **Enter while OFF** shows "Mikey2 OFF — turn it ON to use" and stays in the menu.

## Demo first

**Use Demo mode before any live attempt.** The module is **not tested on live hardware yet**. Demo simulates the PIN + success/fail so the whole UI can be exercised with no car and no ELM327.

## Install

Copy the built file to the Flipper with qFlipper (or drag it onto the SD card):

```
/ext/apps/GPIO/mikey2.fap
```

## Honest limits

- **No make has an in-app PIN read.** Where a PIN can be read it needs a commercial tool or bench work — this app does not do it and does not pretend to.
  - Chrysler/Dodge/Ram SKIM (PCI bus, ~1998-2004): live programming **NOT SUPPORTED** — raw PCI commands are not public. PIN read is **bench EEPROM dump only** (module out, programmer reads the chip). Guide in app: Customer Learn.
  - Chrysler/Dodge/Ram WIN/RFH FOBIK (CAN, ~2005-2017): live programming **NOT SUPPORTED** — routine IDs + seed/key not public. PIN read is **commercial OBD tool only**. Guide in app: Customer Learn. 2018+ Secure Gateway blocks diagnostics — not supported at all.
  - GM Passkey III / Passlock: live programming **NOT SUPPORTED**, no PIN and no tool needed. Guide in app: 30-minute relearn.
  - Generic UDS (CAN): **diagnostic only** — the app can run the conversation and show the exact seed and every exact response, but cannot compute a key.
- **No brute force, and there never will be.** A 4-digit PIN is 10,000 combinations. The SKIM / mikey2 module **locks after 3 wrong PINs = 1-hour lockout** (ignition on RUN to clear). 10,000 ÷ 3 ≈ **3,333 lockout-hours**. Wrong guesses can lock the module so only a dealer can unlock it, costing more than the ~$200 PIN.
- **Transport:** Flipper USART (GPIO 13 TX / 14 RX, 3.3 V TTL) to a 3.3 V TTL ELM327 adapter at 38400 baud.
- **SD files:** settings at `/ext/apps_data/mikey2/settings.txt`. Vehicle profiles and the result log live in `/ext/apps_data/mikey2/` (`<name>.txt` profiles, `mikey2_log.txt`).

## Tests

Host tests (plain gcc, no SDK) in `tests/`:

```
gcc -Wall -Wextra -I. -o /tmp/mikey2_test tests/test_mikey2.c mikey2_logic.c
/tmp/mikey2_test
gcc -Wall -Wextra -I. -o /tmp/ur2ez_hub_test tests/test_hub.c hub_logic.c
/tmp/ur2ez_hub_test
```

They cover the safety-critical promises: PIN 4-6 digits only, no default, masked display never leaks a digit, the result log never contains the PIN, UDS frames byte-exact, support table, guided-procedure step order + timings, one key send per session with no retry.

## Build

```
PYTHONPATH=$HOME/.local/lib/python3.12/site-packages python3.12 -m ufbt build
```

Output: `dist/mikey2.fap`.
