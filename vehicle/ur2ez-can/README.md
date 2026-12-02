# UR2EZ CAN v1.0 — CAN Comfort Switches for Flipper Zero

**Made by UR2EZ.**

A switch panel for a vehicle over CAN bus. Comfort functions ONLY:
door lock, door unlock, windows up/down, lights, trunk, horn — plus a
free Custom slot (slot 8). No brakes, steering, throttle, airbags or
transmission switches exist in this app, by design.

**App:** `ur2ez_can.fap` — appid `ur2ez_can`, name "UR2EZ CAN",
category GPIO, author UR2EZ, version 1.0.

> **Why this exists:** this is the divided replacement for the
> 187,308-byte UR2EZ Hub v1.0 `.fap`, which was too big to load on the
> Flipper. Same features, split out so it fits. Nothing was cut:
> `can_switches.c`, `can_logic.c` and `hub_logic.c` are copied
> verbatim from the hub — the only new code is a small `main.c`
> (splash screen + entry point).

## Install

Copy `ur2ez_can.fap` to the Flipper SD card under
`/ext/apps/GPIO/ur2ez_can.fap` (or install with qFlipper). No other
files are needed — the app creates its SD folders itself on first use.

**Try Demo first:** menu > Demo Mode: ON. The screen always says
DEMO and nothing is ever sent in Demo mode.

## Features — full list, nothing cut

- **7 comfort switches + Custom slot 8:** Lock, Unlock, Windows
  Up/Down, Lights, Trunk, Horn, + Custom. A switch with no
  configured CAN ID shows NOT SET and does nothing.
- **Listen-only by default.** TX is OFF until you explicitly enable
  "Allow Send" in the menu, through a warning screen.
- **Double-confirm sends.** Every send needs TWO OK presses (arm,
  then send). No single-press sends, no auto-send, no hold-to-send.
- **One frame per confirmed press** (max 3 ELM327 commands: protocol
  select, header, data — one CAN frame). Never continuous flooding.
- **PARKED ONLY.** Every send screen says so: vehicle parked,
  parking brake set, never send while driving.
- **SD logging.** Every sent frame is logged to SD with a timestamp
  (`/ext/apps_data/can_switches/sent.log`).
- **Live button editing.** Long OK on a switch, or menu >
  Configure Switches. Edit NAME (Flipper keyboard), FUNCTION
  (Lock / Unlock / Windows / Lights / Trunk / Horn / Custom),
  CAN ID (hex, 11-bit or 29-bit), EXT (11/29-bit), DLC (0-8),
  data bytes D0-D7 (hex), SAVE, RESET. Up/Down moves between
  fields, Left/Right changes the ID nibble, OK on NAME opens the
  keyboard, OK on FUNCTION cycles it. Validation on save: invalid
  CAN ID, invalid hex, bad DLC, or a duplicate name shows the
  error on screen and **does not save**. Back cancels without
  saving. Saves go immediately to SD
  (`/ext/apps_data/can_switches/config.txt`) and take effect at
  once — no restart, no rebuild. RESET restores that switch to
  default and saves. Demo-mode edits touch the demo config only,
  labelled DEMO, never written to SD.
- **Window Motor Test.** Menu > Window Test. Pick a window
  (Driver / Passenger / Rear L / Rear R), Left/Right picks
  Up/Down, OK arms, OK again sends one frame (same safety gates:
  send enabled, double-confirm, parked only, one frame per press,
  logged to SD). After sending it listens for a response on the
  bus for 2 seconds: a window-state frame arrives → "Response
  seen" + the frame ID; nothing arrives → "No response — check
  ID/wiring". It never claims the motor moved unless a response
  is seen. Demo simulates a response.
- **Switch Test Mode (listen + Learn).** Menu > Switch Test.
  **Listen-only, nothing is sent.** Press a physical switch in
  the car and the app shows live: the CAN ID + data bytes that
  just appeared, which switch it most likely is (or "Unknown
  switch"), timestamp and hit count. OK learns the seen frame:
  pick a switch slot and type a name, or pick a window frame
  (Driver Up, Passenger Down, etc., no name needed). The learned
  frame is saved to SD immediately.
- **Bitrate menu:** 125 / 250 / 500 kbit/s, plus 1000 listed and
  refused honestly (no ELM327 protocol for 1M).
- **Sound:** global Beep ON/OFF, shared with the hub via HubState.
- **About & Limits** screen in the menu.

## Controls

- Splash: any key to start.
- Menu: Switches, Switch Test, Window Test, Configure Switches,
  Allow Send, Bitrate, Sound, Demo Mode, About & Limits,
  **Back to Hub** — in this standalone app, "Back to Hub" exits
  the app (there is no hub menu here; picking it returns you to
  the Flipper launcher).
- Switches view: Up/Down pick a switch, Left/Right jumps 4,
  OK arms / OK again sends, Long OK opens the edit screen for
  that switch. Back returns to the menu.
- Switch Test view: Up/Down picks the learn target, OK learns
  the most recent seen frame into it.
- Window Test view: Up/Down picks the window, Left/Right picks
  Up/Down, OK arms / OK again sends, then listens 2 s.

## Transport

Flipper USART (GPIO 13 TX / 14 RX, 3.3 V TTL) at 38400 baud to an
ELM327/STN-compatible UART adapter. ATSPn selects the CAN protocol,
ATSH sets the transmit header (CAN ID), the data bytes that follow
are sent as one CAN frame. ATMA is the listen/monitor mode. This is
the documented ELM327 AT-command set.

The Rabbit-Labs CAN Commander has its own Flipper app and firmware,
and no documented command protocol for a third-party .fap to send
arbitrary CAN frames through it was found — this app does NOT claim
CAN Commander integration.

## Honest limits

- **Not tested on live hardware yet.** Use Demo mode first.
- **CAN 2006+ only.** A 2003 Dodge Ram 1500 has no CAN on its OBD2
  port (Chrysler PCI / J1850 VPW, pin 2) — this app shows NO DATA
  on that truck.
- **ELM327 max 500 kbit/s.** 1M is refused.
- **CAN Commander is NOT integrated** — no documented send protocol
  for a third-party app exists.
- **Window Motor Test needs the correct CAN ID** for that
  vehicle/make — a wrong ID means no response, and the app says so.
- Config: `/ext/apps_data/can_switches/config.txt` (also editable
  on a computer). Sent log: `/ext/apps_data/can_switches/sent.log`.

## Build / tests

Host tests (plain gcc, no SDK):
`gcc -Wall -Wextra -I. -o /tmp/ur2ez_can_test tests/test_can.c can_logic.c`
and `gcc -Wall -Wextra -I. -o /tmp/ur2ez_can_edit_test tests/test_can_edit.c can_logic.c`
— both must pass.

Flipper build: `PYTHONPATH=$HOME/.local/lib/python3.12/site-packages python3.12 -m ufbt build`
— output `dist/ur2ez_can.fap`.
