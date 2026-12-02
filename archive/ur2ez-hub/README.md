# UR2EZ Hub v1.0 — Vehicle Tools for Flipper Zero

> **SUPERSEDED — DO NOT INSTALL `ur2ez_hub.fap`.** The 187,308-byte hub .fap was too big to load on the Flipper ("not enough mem"). It has been divided, with NO features cut, into four separate .faps that replace it:
> - UR2EZ OBD — `~/workspace/ur2ez-obd/dist/ur2ez_obd.fap` (93,544 bytes)
> - UR2EZ CAN — `~/workspace/ur2ez-can/dist/ur2ez_can.fap` (37,444 bytes)
> - UR2EZ Key — `~/workspace/ur2ez-key/dist/ur2ez_key.fap` (31,100 bytes)
> - Mikey2 — `vehicle/mikey2/mikey2.fap` (38,468 bytes, v1.1)
> Install those four instead. This README is kept for reference only.

**Made by UR2EZ.**

One app, four vehicle tools. Pick a module from the hub menu and it opens —
nothing runs in the background when you go back to the hub. One shared
Beep ON/OFF setting (hub menu) applies to every module. Every module has a
Demo mode so you can learn the screens with no car plugged in — every Demo
screen is labelled DEMO and nothing is ever sent in Demo.

**App:** `ur2ez_hub.fap` — appid `ur2ez_hub`, name "UR2EZ Hub", category
Tools, author UR2EZ, version 1.0, Target 7, API 88.2.

**Install:** copy `ur2ez_hub.fap` to the Flipper SD card under
`/ext/apps/Tools/` (or install with qFlipper). No other files are needed —
the app creates its SD folders itself on first use.

**Transport (all UART modules):** Flipper USART, GPIO 13 TX / GPIO 14 RX,
3.3V TTL, 38400 baud, to an ELM327 / STN UART OBD-II adapter. OBD Gauges,
CAN Switches and Immobilizer share the USART and release it on exit.
Key Backup uses the SubGHz radio and releases it on exit.

## The four modules

| # | Module | What it does |
|---|--------|--------------|
| 1 | **OBD Gauges** | Live OBD-II gauges, full diagnostics, misfire, DTCs (confirmed / pending / permanent), Sensor Health, Readiness monitors, Vehicle Info, Odometer + swap tracker + Sale Sheet, Clear Codes (Mode $04, two confirms) |
| 2 | **CAN Switches** | Comfort switches (lock / unlock / windows / lights / trunk / horn), listen-only default, double-confirm sends, live button editing, Window Motor Test, Switch Test Mode |
| 3 | **Key Backup** | Back up YOUR OWN car fob + garage remote (SubGHz), fixed / rolling, save / replay, live rename |
| 4 | **Immobilizer / Add Key** | Add a key to a vehicle you own, with a dealer-issued PIN. ON/OFF toggle, DEFAULT OFF. No brute force, no bypass |

Hub menu: OBD Gauges, CAN Switches, Key Backup, Immobilizer / Add Key,
"Immobilizer: OFF/ON", "Beep: ON/OFF", About, Exit.

## Screens — what it looks like

The Flipper screen is 128x64 monochrome, so there is no colour — GOOD/BAD
and warnings are shown with icons, bars and flashing, not colour.

- **Splash:** animated dial (needle sweeps) + car silhouette, big "UR2EZ",
  "Made by UR2EZ", "4 tools in one app". Any key to enter.
- **Hub menu:** a drawn icon next to each module — gauge, switch, key,
  chip (with a lock slash while Immobilizer is OFF), speaker, wrench.
- **Live gauges:** page 1 is a big RPM dial/arc with a needle + big
  numbers + thick bars; page 2 is the bar gauges; page 3 is sparklines
  (history graphs, last ~30 samples scrolling) for RPM / Speed / Coolant /
  MAP, with the current value at the right. Min/max markers on the bars.
  Left/Right flips pages. Updates every 50-100 ms.
- **Diagnostics / Sensor Health:** GOOD = checkmark icon, BAD = X (row
  flashes), UNKNOWN = ?. Live value + bar next to the icon. Out-of-range
  values show WARN with a "!" that flashes.
- **Misfire:** cylinders 1-8 as boxes, a bad cylinder is filled and
  flashes, total + worst cylinder shown. DTC lists show each code with an
  icon; tap a code for its plain-English meaning, system and causes.
- **Clear Codes:** two-confirm screen that says exactly what clearing
  erases before the second OK.

Every screen fits 128x64 — no text overflow, no clipped bars.

---

## 1. OBD Gauges — live diagnostics

Read-only Mode 01 + Mode 03/07/0A + Mode 06 + Mode 09, **except** Clear
Codes (Mode $04), which is the one write and needs two confirms. Nothing
else writes to the car.

### How to use it

Menu > OBD Gauges > Live Gauges (page 1 dial, page 2 bars, page 3
sparklines), or Diagnostics (scrolling list of every ON item), Sensor
Health, Misfire, DTCs, Readiness, Vehicle Info, Mode 06, Odometer,
Diagnostics Settings, Custom PID, Demo Mode, Settings, About.

**Turning items on/off (live, no rebuild):** Diagnostics Settings lists
all 81 items with `[x]` / `[ ]`. OK toggles one, "All ON" / "All OFF" are
at the top. Every toggle saves to SD immediately
(`/ext/apps_data/obd_gauges/diag.txt`) and takes effect immediately — OFF
items are not polled and not shown. 15 items are ON by default: RPM,
Speed, Coolant, Load, Throttle, Intake Temp, Fuel Level, MAP, MAF,
Battery, Fuel System, Readiness, DTC Confirmed, Misfire, Sensor Health.

Each item is either **READ** (live value + unit + bar + min/max) or
**GOOD/BAD** (with the live value where one exists) — never both
confusingly, and never a fake value. Unsupported = UNKNOWN / NO DATA.

### Full diagnostics table (81 items)

Formulas are SAE J1979, host-tested. Stored units are documented in the
code; the display converts to °F / mph / psi where noted.

| Item | Mode/PID | Formula | Unit | WARN / BAD rule |
|---|---|---|---|---|
| RPM | 01 0C | (256A+B)/4 | rpm | > redline |
| Speed | 01 0D | A | mph (km/h x0.621) | — |
| Coolant Temp | 01 05 | A-40 | °F | >230 °F |
| Engine Load | 01 04 | A*100/255 | % | — |
| Throttle Position | 01 11 | A*100/255 | % | stuck / no signal |
| Intake Air Temp | 01 0F | A-40 | °F | — |
| Fuel Level | 01 2F | A*100/255 | % | — |
| Fuel Pressure | 01 0A | A*3 | kPa | — |
| Fuel Rail Pressure (rel) | 01 22 | (256A+B)*0.079 | kPa | — |
| Fuel Rail Pressure (direct) | 01 23 | (256A+B)*10 | kPa | — |
| Fuel Rail Pressure (abs) | 01 59 | (256A+B)*10 | kPa | — |
| MAP | 01 0B | A | kPa | implausible (<10 or >250 kPa at idle) |
| MAF | 01 10 | (256A+B)/100 | g/s | implausible (0 while RPM >0, or >600) |
| Timing Advance | 01 0E | A/2-64 | ° | — |
| Short Term Fuel Trim B1 | 01 06 | (A-128)*100/128 | % | > ±10% |
| Long Term Fuel Trim B1 | 01 07 | (A-128)*100/128 | % | > ±10% |
| Short Term Fuel Trim B2 | 01 08 | (A-128)*100/128 | % | > ±10% |
| Long Term Fuel Trim B2 | 01 09 | (A-128)*100/128 | % | > ±10% |
| O2 Sensor B1S1..B4S2 | 01 14-1B | A*0.005 | V | stuck flat / out of 0.1-0.9 V |
| Wideband O2 B1S1 / B2S1 | 01 24/25 | lambda (256A+B)/32768 | λ | — |
| Barometric Pressure | 01 33 | A | kPa | — |
| EGR Commanded | 01 2C | A*100/255 | % | — |
| EGR Error | 01 2D | (A-128)*100/128 | % | outside ±50% |
| EVAP Purge | 01 2E | A*100/255 | % | — |
| EVAP Pressure | 01 32 | (int16)(256A+B)/4 | Pa | — |
| EVAP Absolute Pressure | 01 53 | (256A+B)/200 | kPa | — |
| Catalyst Temp B1 / B2 | 01 3C/3D | (256A+B)/10-40 | °C | — |
| Control Module Voltage | 01 42 | (256A+B)/1000 | V | <12 V running |
| Absolute Load | 01 43 | (256A+B)*100/255 | % | — |
| Commanded Equivalence Ratio | 01 44 | (256A+B)/32768 | λ | — |
| Relative Throttle | 01 45 | A*100/255 | % | — |
| Ambient Air Temp | 01 46 | A-40 | °C | — |
| Absolute Throttle B / C / D | 01 47/48/49 | A*100/255 | % | — |
| Accelerator Pedal | 01 5A | A*100/255 | % | — |
| Commanded Throttle Actuator | 01 4C | A*100/255 | % | — |
| Oil Temp | 01 5C | A-40 | °C | **temp only — NOT pressure** |
| Fuel Injection Timing | 01 5D | (256A+B)/128-210 | ° | — |
| Engine Fuel Rate | 01 5E | (256A+B)/20 | L/h | — |
| Ethanol Fuel % | 01 52 | A*100/255 | % | — |
| Hybrid Battery Life | 01 5B | A*100/255 | % | — |
| Max MAF | 01 50 | A*10 | g/s | — |
| Secondary STFT B1/B2, LTFT B1/B2 | 01 55-58 | (A-128)*100/128 | % | > ±10% |
| Time Since Engine Start | 01 1F | 256A+B | s | — |
| Distance Travelled MIL On | 01 21 | 256A+B | km | — |
| Warm-ups Since Codes Cleared | 01 30 | A | count | — |
| Distance Since Codes Cleared | 01 31 | 256A+B | km | — |
| Time Run With MIL On | 01 4D | 256A+B | min | — |
| Time Since Codes Cleared | 01 4E | 256A+B | min | — |
| Fuel System Status | 01 03 | decoded | — | GOOD = closed loop; BAD = open loop due to fault |
| Fuel Type | 01 51 | decoded | — | label only |
| OBD Standard | 01 1C | decoded | — | label only |
| O2 Sensor Locations | 01 13 | bitmask | — | label only |
| Aux Input Status | 01 1E | bit | — | label only |
| Emission Requirements | 01 5F | decoded | — | label only |
| Freeze Frame DTC | 01 02 | J2012 code | — | label only |
| Battery Voltage | AT RV | adapter | V | <12 V running |
| Injector | — | — | — | **INFO only — NO DATA (see below)** |
| Oil Pressure | — | — | — | **INFO only — NO DATA (see below)** |
| Misfire Counts | Mode 06 | per-cylinder counts | count | any cylinder >0 |
| DTC Confirmed | Mode 03 | J2012 codes | — | list |
| DTC Pending | Mode 07 | J2012 codes | — | list |
| DTC Permanent | Mode 0A | J2012 codes | — | list |
| Mode 06 Results | Mode 06 | test value vs min/max | — | PASS/FAIL |
| Readiness / I/M Monitors | 01 01 | bitmask | — | READY / NOT READY / N/A |
| Vehicle Info | Mode 09 | VIN / CALID / CVN / ECU | — | read-only |
| Sensor Health | (screen) | GOOD/BAD/UNKNOWN per sensor | — | see Sensor Health |
| Custom PID | 01 xx or 22 xxxx | A/B formulas | — | user-defined |

**Not decoded / NO DATA:** PID 0x4F (max-values record), PIDs 0x61-0x63
(J1979-2, rarely supported). Anything the car does not support shows
NO DATA — never a made-up number.

### Injector — read this

There is **NO standard Mode 01 PID for injector pulse width**. Do not
expect one. The app shows injector-related data that IS standard (fuel
trims, fuel pressure, MAF/MAP, load) and labels a separate "Injector"
row as "Manufacturer-specific — not a standard OBD PID, shows NO DATA
unless the vehicle supports it via Mode 22 / custom PID". It never fakes
a value. If your car has a documented Mode 22 injector PID, use the
Custom PID slot below.

### Oil pressure — read this

There is **NO standard Mode 01 PID for oil pressure**. Oil temp is
0x5C — that is temperature, not pressure. Oil pressure is
manufacturer-specific (Mode 22 / custom). The app shows Oil Pressure as
UNKNOWN / NO DATA unless the vehicle supports it via the Custom PID
slot, and never invents a value. Same rule for any other non-standard
sensor.

### Custom PID slot

One slot, saved to SD. Set Mode (01 or 22), PID/DID (hex), and a formula
from the list (A, A-40, A*100/255, (256A+B)/100, (256A+B)/4, A*3,
A*0.005, 256A+B), plus a short label. Use it for oil pressure,
injector pulse width, or any other manufacturer-specific PID your car
documents. If the car does not answer it, the slot shows NO DATA.

### Misfire (Mode $06)

Live misfire counts per cylinder (Cyl 1-8 as supported), total misfires,
worst cylinder highlighted. A cylinder with counts >0 is filled/flashing.
Mode $06 test IDs: A1 general misfire, A2-AD cylinders 1-12, test ID
0x0C (this cycle) preferred, 0x0B (EWMA) as fallback, unit 0x24 = raw
counts. Ford pre-CAN TID $53/CID scheme is NOT decoded on CAN.
If the vehicle does not support Mode $06 misfire, the screen says
"NO DATA — vehicle does not support Mode $06 misfire" — counts are
never faked. Demo: Cyl 3 with a few counts, others 0.

### DTCs — three lists

- **Mode $03 confirmed** — codes that turned the MIL on.
- **Mode $07 pending** — codes seen once, not yet confirmed.
- **Mode $0A permanent** — codes that stay until the monitor passes.

Each list shows its count and "No codes" when empty. Tap a code for its
plain-English meaning + system + causes from the 120-code database
(codes outside the table still show their number). Demo: confirmed
P0300 + P0303, pending P0303, permanent none.

### Sensor Health

Every sensor the app can see, GOOD / BAD / UNKNOWN, live, with the live
value next to it. Sensor Health is itself a toggleable diagnostics item,
and each row is tappable for detail (live value, min/max, plausible
range, related DTCs).

- Speed sensor (0x0D), Oil pressure (NO DATA — see above), EGR
  Commanded (0x2C) + EGR Error (0x2D), O2 (0x14-0x1B), MAP (0x0B),
  MAF (0x10), Coolant (0x05), Intake Temp (0x0F), Throttle (0x11),
  Engine Load (0x04), Crank/Cam via RPM stability + DTCs, Fuel Pressure
  (0x0A), Barometric (0x33), Catalyst Temp (0x3C/0x3D), EVAP
  (0x2F/0x32), plus every other verifiable standard Mode 01 PID.

**GOOD/BAD rules:** GOOD = value in plausible range + no DTC for that
sensor + Mode $06 pass where available. BAD = value out of range /
stuck (same value for 30+ samples while RPM >0) / no signal / DTC
present for that sensor / Mode $06 fail. UNKNOWN = vehicle does not
support that PID (NO DATA) — shown as UNKNOWN, never GOOD, never BAD.

Demo: most sensors GOOD, one BAD (O2 stuck / EGR error high), one
UNKNOWN.

### Readiness / I/M monitors (Mode 01 PID 0x01)

MIL status, DTC count, and each monitor — Misfire, Fuel System,
Comprehensive Components, Catalyst, Heated Catalyst, Evap, Secondary
Air, A/C Refrigerant, O2 Sensor, O2 Heater, EGR — each READY / NOT
READY / N/A. Bit layout is SAE J1979 (A7 = MIL, A6-0 = DTC count;
B0/B1/B2 = misfire/fuel/comprehensive support, B3 = 0 spark / 1
compression; support/completeness bits paired positionally, ready bit
0 = ready). Demo: most READY, Catalyst + Evap NOT READY, Secondary Air
+ A/C N/A.

### Mode $09 Vehicle Info

VIN, Calibration ID, Calibration Verification Number, ECU Name —
read-only, on the Vehicle Info screen. The ELM327 reassembles the
multi-frame ISO-TP responses itself; the app reads the reassembled
payload (49 02 = VIN, 49 04 = CALID, 49 06 = CVN, 49 0A = ECU name).

### Mode $06 — all test results

Every available Mode $06 test result, with test ID, value, min/max and
PASS/FAIL (GOOD/BAD). Covers misfire, catalyst, O2, EGR, EVAP and any
other MID the car reports (support bitmasks 06 00 / 20 / 40 / 60 / 80 /
A0 are read first).

### Clear Codes (Mode $04) — the one write

DTC screen > Clear Codes. Read-only is lifted for this one function
only — everything else stays read-only.

1. First OK **arms** it. The screen shows exactly what clearing does:
   erases confirmed + pending DTCs, freeze frame data, and resets
   readiness monitors to NOT READY — the car will need a drive cycle
   to re-run the monitors.
2. Second OK **sends Mode $04**. Back cancels at any point.
3. After sending, the app re-reads Mode $03 / $07 / $0A and shows
   "Codes cleared — 0 codes" or "Clear failed — codes still present"
   with the response. It never claims success unless the re-read
   confirms it (all three lists at 0).
4. The clear is logged to SD (`/ext/apps_data/obd_gauges/clear.log`)
   with a timestamp and the codes that were present before clearing.
   Never automatic — only when he explicitly chooses it and confirms
   twice.

Demo: simulates clear (codes go to 0, monitors reset to NOT READY),
labelled DEMO, nothing sent.

### Odometer, engine swap, Sale Sheet, cluster correction

**Odometer = CHASSIS mileage, not engine mileage.** After a motor swap
the chassis odometer is still the true vehicle mileage, and it stays.
The engine mileage is separate. The app shows BOTH clearly, so a buyer
sees the honest numbers.

- **Odometer screen:** Chassis Odometer read live from the car
  (Mode 01 PID 0xA6, where supported; 4 bytes, km/10 — e.g.
  `7E8 06 41 A6 00 01 E2 40` = 12,345.6 km). Read-only. NO DATA /
  UNKNOWN if unsupported — never an invented number. Engine Mileage
  Since Swap, Install Date, Engine Starting Mileage (app-side tracker,
  below). Engine Hours: NO verified standard formula (PID 0x7F is
  composite / manufacturer-specific, not decoded) — shows NO DATA,
  never faked.
- **Swap / Custom Motor tracker (app-side, safe):** enter install
  date, chassis mileage at install, and engine starting mileage (0
  for a new motor, or the donor motor's mileage). The app shows, live:
  Chassis Odometer (from the car), Engine Mileage Since Swap
  (chassis now − chassis at install + engine starting mileage).
  All saved to SD (`/ext/apps_data/obd_gauges/swap.txt`), editable live
  in the app. This is APP tracking, not changing the car's odometer.
  Demo: chassis 142,500 mi, engine since swap 1,240 mi.
- **Disclosure note on the Odometer screen:** "Chassis mileage is the
  vehicle's true mileage. Engine mileage is since swap. Keep both on
  any sale paperwork."
- **Sale Sheet / Disclosure screen:** shows Chassis Odometer (from the
  car), Engine Mileage Since Swap, Install Date, Engine Starting
  Mileage, and the line "Engine replaced on [date] — chassis mileage
  is [X], engine mileage is [Y]". Saved to SD as a text file
  (`/ext/apps_data/obd_gauges/sale_sheet.txt`) he can show a buyer.
  With no swap recorded it says "No engine swap recorded — chassis
  mileage is the only mileage on this vehicle." This is what makes the
  car sellable honestly after a swap.
- **Cluster correction — legitimate case only:** if a cluster is
  replaced and reads WRONG (0, or a donor cluster's mileage), the
  "Correct Cluster to True Chassis Mileage" flow reads the true chassis
  mileage from the car itself (Mode 01 PID 0xA6 / Mode 09 / other ECUs
  where supported), shows it, and — ONLY if that true mileage is
  verifiable from the car itself — generates a signed correction
  record (SD log `cluster.log` + Sale Sheet line: date, true mileage,
  source module, reason: cluster replacement) that the
  dealer/manufacturer tool uses. The record's target is always the
  verified true mileage, never an arbitrary number, never the engine
  mileage. If true mileage cannot be verified from the car, the app
  says "Cannot verify true mileage — use dealer tool with proof" and
  stops.

**The legal line, plainly:** rolling an odometer back to deceive a
buyer is federal odometer fraud, illegal, and this app does not do it.
There is NO standard OBD sequence that writes a cluster odometer — it
is OEM-proprietary UDS + security access per make — so the app does NOT
send any cluster write and does NOT program the cluster itself. It
verifies the true mileage and records it so the dealer tool (with proof
of true mileage) can do the programming. A wrong odometer blocks a
sale; the Sale Sheet + correction record is how the car stays sellable
honestly.

---

## 2. CAN Switches — comfort switches

Comfort switches ONLY: lock, unlock, windows, lights, trunk, horn.
NO brakes, steering, throttle, airbags or transmission — those switches
do not exist in this app.

### Safety gates (always on)

- Default is **LISTEN-ONLY**. TX needs "Allow Send" ON + **two OK
  presses per send** (first arms, second sends). One frame per press.
- **PARKED ONLY** — never send while driving.
- Every send is logged to SD (`/ext/apps_data/can_switches/sent.log`).
- Editing a switch does NOT enable sending — TX stays OFF until
  enabled, double-confirm still required.

### How to edit a button live (no rebuild, no reflash)

1. Switches view: **Long OK** on a switch opens its edit screen.
   Or menu > Configure Switches.
2. Edit fields: **NAME** (Flipper keyboard — type the label),
   **FUNCTION** (Lock / Unlock / Windows / Lights / Trunk / Horn /
   Custom), **CAN ID** (hex, 11-bit or 29-bit), **EXT** (11/29-bit),
   **DLC** (0-8), **data bytes D0-D7** (hex), **SAVE**, **RESET**.
   Up/Down moves between fields, Left/Right changes the ID nibble,
   OK on NAME opens the keyboard, OK on FUNCTION cycles it.
3. **OK on SAVE** (or Long OK) validates and saves. Invalid CAN ID,
   invalid hex, bad DLC, or a duplicate name shows the error on screen
   and **does not save**. Back cancels without saving.
4. Saves go immediately to SD (`/ext/apps_data/can_switches/config.txt`)
   and take effect at once — the switch list updates, no restart, no
   rebuild. "Saved" confirmation on screen.
5. **Add a new custom switch:** slot 8 is a free Custom switch —
   configure it like any other. **Delete:** set a switch back to
   NOT SET, or RESET restores its factory default. **Rename:** edit
   NAME (names must be unique). **Reset:** RESET on the edit screen
   restores that switch to default and saves.
6. **Demo mode:** edits touch the demo config only, labelled DEMO,
   never written to SD.

Config file format (you can also edit it on a computer):
`SW0 ID=000002F0 EXT=0 DLC=2 DATA=01 02 FUNC=0 NAME=Lock` and
`WIN0U ID=...` window frames. Old files without NAME/FUNC/WIN lines
still load.

### Window Motor Test

Menu > Window Test. Pick a window (Driver / Passenger / Rear L /
Rear R), Left/Right picks Up/Down, OK arms, OK again sends one frame
(same safety gates: send enabled, double-confirm, parked only, one
frame per press, logged to SD). After sending it listens for a
response / state change on the bus for 2 seconds:

- A window-state frame arrives → **"Response seen"** + the frame ID.
- Nothing arrives → **"No response seen — check ID / wiring /
  vehicle support"**.

It never claims the motor moved unless a response is seen. The window
frames are configured in the edit screen or learned in Switch Test
Mode. Demo simulates a response. Limit: the test needs the correct
CAN ID for that vehicle/make — a wrong ID means no response, and the
app says so.

### Switch Test Mode

Menu > Switch Test. **Listen-only, nothing is sent — safe by
default.** Press a physical switch in the car — window switch, door
lock switch, light switch, trunk switch, etc. — and the app shows
live, in real time: the CAN ID + data bytes that just appeared, which
switch it most likely is (from the configured switch table, or
"Unknown switch" if it is not in the table), timestamp, and a hit
count. This is how you identify unknown switches: press it, see its
frame.

**Learn this switch:** OK saves the seen ID/data as that switch's
config — pick a switch slot and type a name, or pick a window frame
(Driver Up, Passenger Down, etc., no name needed). The learned frame
is saved to SD immediately.

### Vehicles

CAN vehicles only (2006+). A 2003 Dodge Ram 1500 has NO CAN on OBD2
(Chrysler PCI / J1850 VPW) — this app shows NO DATA on it. ELM327 max
500 kbit/s; 1M is refused. CAN Commander is NOT integrated: no
documented send protocol for a third-party app exists.

---

## 3. Key Backup — your own remotes

Backs up YOUR OWN car key fob and garage remote, so losing the
physical one is not a disaster. Read it, name it, save it, replay it
from My Keys.

- **Read:** SubGHz capture, fixed / rolling classification, frequency
  presets (AM270 / AM650 / FM238 / FM476), live RSSI.
- **Save:** named, with a `.txt` sidecar (name, kind, protocol,
  frequency, class, date) next to the stock `.sub` file in
  `/ext/apps_data/key_backup/`.
- **Replay:** My Keys > open a key > OK arms, OK again sends (two
  presses). Only a backup you saved yourself, only after two OKs.
- **Rename (live):** in My Keys, open a saved key and press **Right**
  to rename it — the `.sub` and `.txt` on SD are renamed at once and
  the sidecar's Name line is rewritten. Empty names and duplicates
  ("Name taken") are rejected on screen. Left deletes a key (two
  presses, second confirms).

**Honest limits:** the IMMOBILIZER IS NOT BACKED UP. The remote
buttons are saved, not the transponder chip. A saved remote alone will
not start a car whose immobilizer does not already know a key. A new
immobilizer key needs the dealer PIN / manufacturer tool (see module
4). ROLLING CODES: most rolling remotes will not replay twice — the
code changes each press, so a saved rolling code is a one-shot at
best; test it, do not rely on it. YOUR KEYS ONLY — do not read, save
or transmit anyone else's remote.

---

## 4. Immobilizer / Add Key — ON/OFF, default OFF

**For a vehicle you own, with a dealer-issued PIN. No bypass. No
guessing.**

### How to turn it on (at an auction car)

1. Hub menu > **"Immobilizer: OFF"** — select it.
2. Confirm screen: "Only use on a vehicle you own. PIN must be
   dealer-issued for that vehicle. No bypass." — **OK enables it**,
   Back cancels. The setting is saved
   (`/ext/apps_data/ur2ez_hub/hub_settings.txt`, `immo=1`).
3. Now hub menu > **Immobilizer / Add Key** opens the flow.
4. Turning it OFF again is one tap, no confirm. When OFF, selecting
   the module shows "Immobilizer OFF — turn it ON in Settings to
   use" and does nothing.

### The flow

Select vehicle profile (make / model / year — start with Chrysler /
Dodge / Ram, then Generic UDS) → Enter PIN (dealer-issued, owner
proof) → Connect via ELM327 UART (same transport as OBD/CAN) →
SecurityAccess with PIN → Add Key / program transponder → Verify
(new key starts / remote works) → Save result (success/fail, date,
vehicle — **NOT the PIN**) to SD
(`/ext/apps_data/ur2ez_hub/keys/`, profiles `<name>.txt`,
log `immo_log.txt`). Every step shows its status; any failure shows
the exact response / NO DATA / security denied, not a generic error.

PIN rules: 4-6 digits only, shown as `****` after entry, never
hardcoded, never a default PIN, never logged in plain text, stored
only in the vehicle profile file on SD. One key send per session.

### Why guessing does not work (read this before wishing for it)

A 4-digit PIN is **10,000 combinations**. The SKIM / immobilizer
module **locks after 3 wrong PINs = 1-hour lockout** (ignition on RUN
to clear). Each OBD attempt takes seconds, so 10,000 attempts is
hours/days — with a lockout long before that: 10,000 ÷ 3 ≈ **3,333
lockout-hours**. Wrong guesses can lock the module so only a dealer
can unlock it, costing more than the ~$200 PIN. The PIN lives in the
module + the FCA server; it is not derived from the VIN by any public
formula. **There is no guessing mode in this app, and there never
will be.**

### PIN read vs PIN entry — support table

"No make has an in-app PIN read" is the honest headline. Where a PIN
can be read, it needs a commercial tool or bench work — this app does
not do it, and does not pretend to.

| Make / system | Live add-key in this app | PIN read | Notes |
|---|---|---|---|
| Chrysler/Dodge/Ram SKIM, PCI bus ~1998-2004 | NOT SUPPORTED | Bench EEPROM dump only | DRB-III only; raw PCI commands not public. Module out, programmer reads chip (HC908AZ32 / 24C02 / 95080 / Motorola L72A); Autel XP200/XP400 or Abrites Dump Tool shows the PIN. Guide in app: Customer Learn. |
| Chrysler/Dodge/Ram WIN/RFH FOBIK, CAN ~2005-2017 | NOT SUPPORTED | Commercial OBD tool only | AlfaOBD / wiTECH only; routine IDs + seed/key not public; 2018+ SGW blocks diagnostics. PIN Puller app (~$15-20 tokens), Autel, AlfaOBD read from RF Hub, 2005-2014/16; command proprietary. Guide in app: Customer Learn. |
| GM Passkey III / Passlock | NOT SUPPORTED | None — no PIN, no tool needed | Guide in app: 30-min relearn, no PIN. |
| Generic UDS (CAN) | DIAGNOSTIC ONLY | None | Standard ISO 14229 transport is implemented (session 0x10, SecurityAccess 0x27 seed→key, routine 0x31); the seed→key algorithm is OEM-proprietary and cannot be computed. |

**Guides in the app (no PIN needed, host-tested step machines):**
- **Chrysler Customer Learn:** key 1 ON 3-15 s → OFF → key 2 ON
  within 15 s → after 10 s chime + security light flashes → blank key
  ON within 60 s → after 10 s chime, light solid 3 s then off =
  programmed. Up to 8 keys, US country code only, needs 2 valid keys.
- **GM 30-min relearn:** 3 cycles × key ON ~10 min until the SECURITY
  telltale goes off → OFF 5 s → start. Erases all learned keys. Not
  for Z49/BAE. Learning happens on the OFF→CRANK transition.

**Cheaper than a $200 dealer PIN (information only, no
endorsement):** some locksmiths / VIN-based PIN services sell the same
dealer PIN cheaper than $200 at a dealership counter — compare prices
before paying $200, and only use a service for a vehicle you own with
proof. Dealer PIN cost context: Anthony was quoted ~$200; sources say
typically $50-150, some dealers free; one advertised VIN-PIN rate card
listed Chrysler/Dodge key + 4-digit PIN 1990-2020 at $49; locksmith
all-keys-lost jobs $150-350. Or read the PIN from the module itself
where documented above (commercial OBD PIN read, or bench EEPROM
read) — the app lists which makes support a PIN read vs PIN entry
only, and if neither exists for a make it says "Need dealer PIN —
cannot proceed" and stops.

### UDS details (Generic flow)

Target CAN ID `0x7E0`, response ID = request + 8 (ISO 15765-4).
ELM327 init: ATZ / ATE0 / ATL0 / ATS0 / ATH1 / ATSP6. Session
`10 03`, seed `27 01`, key entered by hand (from the user's licensed
tool — the app does not compute it), routine `31 01 xx xx` or skip,
verify. Positive response = SID + 0x40; negative = `7F SID NRC`
(0x35 invalidKey, 0x36 exceededNumberOfAttempts, 0x33
securityAccessDenied, 0x78 pending). Demo mode simulates the PIN +
simulated success/fail so the UI can be tested with no car.

---

## SD files

| File | What |
|---|---|
| `/ext/apps_data/ur2ez_hub/hub_settings.txt` | Hub settings (`immo=1/0`, beep) |
| `/ext/apps_data/ur2ez_hub/keys/<name>.txt` | Immobilizer vehicle profiles (PIN in profile file by design) |
| `/ext/apps_data/ur2ez_hub/keys/immo_log.txt` | Immobilizer results (success/fail, date, vehicle — never the PIN) |
| `/ext/apps_data/obd_gauges/diag.txt` | Diagnostics ON/OFF toggles + Custom PID |
| `/ext/apps_data/obd_gauges/swap.txt` | Odometer swap record |
| `/ext/apps_data/obd_gauges/sale_sheet.txt` | Sale Sheet / Disclosure |
| `/ext/apps_data/obd_gauges/cluster.log` | Cluster correction records |
| `/ext/apps_data/obd_gauges/clear.log` | Clear Codes log (codes present before clearing) |
| `/ext/apps_data/obd_gauges/log.csv` | OBD log |
| `/ext/apps_data/can_switches/config.txt` | Switch + window frame config |
| `/ext/apps_data/can_switches/sent.log` | CAN sends |
| `/ext/apps_data/key_backup/*.sub` + `*.txt` | Saved remotes + sidecars |

## Honest limits

- **Nothing is tested on live hardware yet.** Use Demo modes first.
  The OBD/CAN/Immobilizer flows need a real ELM327 adapter and a
  compatible vehicle; the Key Backup flow needs a real remote.
- **Frequency stuff is NOT in this hub.** GovScan and FreqID stay as
  their own separate `.fap`s (already delivered). This hub is
  vehicle-only: no SubGHz scan, no frequency analysis, no 470-520,
  no Tune mode.
- **2003 Ram is PCI, not CAN.** A 2003 Dodge Ram 1500 has no CAN on
  OBD2 — OBD Gauges and CAN Switches show NO DATA on it.
- **Immobilizer is not backed up** by Key Backup, and most makes
  still need dealer online tools — listed as unsupported above, not
  pretended otherwise.
- **Rolling codes won't replay twice** — a saved rolling remote is a
  one-shot at best.
- **CAN Commander is not integrated** — no documented send protocol
  for a third-party app exists.
- **ELM327 max 500 kbit/s** — 1M is refused.
- **Oil pressure and injector pulse width have no standard Mode 01
  PID** — the app shows NO DATA for them unless a documented custom
  PID is entered.
- **The app does NOT write a cluster odometer.** It verifies the true
  chassis mileage and records it for the dealer tool. Rolling an
  odometer back to deceive a buyer is federal odometer fraud.
- **The app does NOT guess PINs.** Guessing locks the module after
  3 wrong PINs (1-hour lockout) and can cost more than the PIN.
