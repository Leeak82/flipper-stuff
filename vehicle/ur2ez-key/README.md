# UR2EZ Key v1.0

Back up **your own** car key fob / garage remote, so losing the physical one is not a disaster. Read it, name it, save it, replay it from My Keys.

> This is the divided replacement for the 187,308-byte UR2EZ Hub v1.0 `.fap`, which was too big to load on the Flipper — same Key Backup features, split out into its own app so it fits. No features were cut: `key_backup.c`, `key_logic.c` and `hub_logic.c` are copied verbatim from the hub; the only new code is the small `main.c` launcher (splash + hand-off to Key Backup).

## Features (all kept from the hub)

- **Read Car Fob** — 315 MHz
- **Read Garage Remote** — 390 MHz
- **Read Any Frequency** — 433.92 MHz (also 868.35 MHz via Up/Down on the read screen)
- **Protocol + FIXED / ROLLING / UNKNOWN** — the stock decoder names the protocol and its type (Static = fixed, Dynamic = rolling); the screen labels it and warns in plain language
- **Save named to SD** — stock `.sub` file (`/ext/apps_data/key_backup/`, so the stock SubGHz app can also open it) plus a `.txt` sidecar with name / kind / protocol / frequency / class / date
- **My Keys** — list of saved backups, with protocol, frequency and FIXED / ROLLING / UNKNOWN
- **Double-OK to send your own saved key** — OK arms, OK again transmits (emulates) the saved remote via the CC1101
- **Live rename of saved backups** — in My Keys, open a key and press Right: the `.sub` and `.txt` on SD are renamed at once, the sidecar `Name=` line is rewritten, empty names and duplicates are rejected
- **Delete** — in My Keys, press Left twice on a key
- **Demo Read** — a fake fixed Princeton capture, so you can test the save flow with no remote
- **Sound ON/OFF** toggle (global beep setting, shared with the hub via `HubState`)
- **About & Limits** screen with the honest limits below
- **Modulation presets** on the read screen: AM650 / AM270 / FM238 / FM476 (Left/Right), frequency Up/Down, live RSSI + peak bar

## Controls

| Screen | Controls |
|---|---|
| Splash ("UR2EZ Key") | Any key to start |
| Menu | Up/Down + OK. "Back to Hub" exits the app (there is no hub in this standalone build — it returns to the Flipper menu) |
| Read (listening) | Up/Down = frequency, Left/Right = preset, OK when CAPTURED = save it, Back = menu |
| Captured detail | OK = name + save, Back = back to listening (after a save, Back = menu) |
| My Keys | OK on a key = open it |
| Key detail | OK = arm send, OK again = SEND it; Left = delete (press twice); Right = rename live |
| Name / rename editor | Type the name, OK to confirm, Back to cancel |

## Demo first

Use **Demo Read** first: it runs the whole save flow (name it, save it, find it in My Keys, rename it, send it) with a fake fixed Princeton capture and no remote, no radio, no risk.

## Install

Copy `dist/ur2ez_key.fap` to the Flipper via qFlipper:

```
/ext/apps/Sub-GHz/ur2ez_key.fap
```

Then open it from Apps → Sub-GHz → UR2EZ Key.

## Honest limits

- **Your own keys only.** Do not read, save or transmit anyone else's remote.
- **Immobilizer transponder is NOT backed up.** The remote buttons are saved, not the transponder chip. A saved remote alone will not start a car whose immobilizer does not already recognise a key. Programming a new immobilizer key needs the dealer PIN / manufacturer tool. This app does not do that.
- **Rolling codes will not work twice from one capture.** Most modern cars and most garage openers use rolling codes. One captured code will NOT work twice. FIXED replays reliably; ROLLING is saved for reference / protocol ID and the screen says so before you rely on it.
- **Not tested on live hardware yet.** Use Demo first, then test on your own remote before relying on a backup.

## Build (from source)

```sh
cd ~/workspace/ur2ez-key
PYTHONPATH=$HOME/.local/lib/python3.12/site-packages python3.12 -m ufbt build
# output: dist/ur2ez_key.fap
```

Host logic tests (no Flipper needed):

```sh
gcc -Wall -Wextra -I. -o /tmp/ur2ez_key_test tests/test_key.c key_logic.c && /tmp/ur2ez_key_test
gcc -Wall -Wextra -I. -o /tmp/ur2ez_key_edit_test tests/test_key_edit.c key_logic.c && /tmp/ur2ez_key_edit_test
```

## Files

- `main.c` — only new code: splash + hand-off to `key_backup_run()`
- `key_backup.c`, `key_logic.c`, `key_logic.h` — Key Backup, verbatim from the hub
- `hub_logic.c`, `hub_logic.h` — shared hub state (global beep), verbatim from the hub
- `tests/test_key.c`, `tests/test_key_edit.c` — host tests, verbatim from the hub

Made by UR2EZ.
