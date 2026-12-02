# UR2EZ OBD v1.0 — Live OBD Diagnostics for Flipper Zero

**Made by UR2EZ.**

The OBD Gauges module split out of the UR2EZ Hub into its own app.
This is the divided replacement for the 187,308-byte UR2EZ Hub v1.0
`.fap`, which was too big to load on the Flipper — same OBD features,
nothing cut, split out so it fits. The module code (`obd_gauges.c`,
`obd_logic.c`, `obd_dtc.h`) is copied verbatim from the hub; only
`main.c` (splash + entry point) is new.

**App:** `ur2ez_obd.fap` — appid `ur2ez_obd`, name "UR2EZ OBD",
category GPIO, author UR2EZ, version 1.0.

**Install:** copy `ur2ez_obd.fap` to the Flipper SD card under
`/ext/apps/GPIO/ur2ez_obd.fap` (or install with qFlipper). No other
files are needed — the app creates its SD folders itself on first use.

**Standalone behaviour:** there is no hub to go back to. Picking
"Back to Hub" on the OBD menu exits the app — that is correct here,
the menu label is unchanged from the hub on purpose.

## Try Demo mode first

Every screen works with no car plugged in. Menu > Demo Mode — every
Demo screen is labelled DEMO and nothing is ever sent in Demo. Demo
shows: RPM/speed/coolant driving pattern, Cyl 3 misfire, confirmed
P0300 + P0303, pending P0303, most sensors GOOD with O2 B1S2 stuck
(BAD) and EGR error high (BAD), most readiness monitors READY with
Catalyst + Evap NOT READY, chassis 142,500 mi / engine since swap
1,240 mi.

## Features — nothing cut

- **Live Gauges:** page 1 big RPM dial + numbers + bars, page 2 bar
  gauges, page 3 sparklines (history graphs, last ~30 samples) for
  RPM / Speed / Coolant / MAP. Left/Right flips pages.
- **81 toggleable diagnostics** (SAE J1979 Mode 01): RPM, speed,
  coolant, load, throttle, IAT, fuel level/pressure/rail, MAP, MAF,
  timing, fuel trims (B1/B2 + secondary), O2 B1S1–B4S2, wideband O2,
  baro, EGR, purge, EVAP, catalyst temps, module voltage, absolute
  load, equivalence ratio, throttle B/C/D, accelerator, oil temp,
  injection timing, fuel rate, ethanol, hybrid battery, max MAF,
  times/distances since start / MIL on / codes cleared, fuel system,
  fuel type, OBD standard, O2 locations, aux input, emission
  requirements, freeze-frame DTC, battery voltage. Menu > Diag ON/OFF
  lists all 81 with `[x]` / `[ ]`; OK toggles, All ON / All OFF at
  the top. Toggles save to SD immediately
  (`/ext/apps_data/obd_gauges/diag.txt`); OFF items are not polled
  or shown. 15 items are ON by default.
- **Sensor Health:** every visible sensor GOOD / BAD / UNKNOWN with
  its live value. GOOD = in plausible range + no DTC + Mode 06 pass
  where available; BAD = out of range / stuck / DTC present / Mode 06
  fail; UNKNOWN = vehicle does not support that PID.
- **Misfire (Mode $06):** per-cylinder counts (Cyl 1–8), total +
  worst cylinder, bad cylinder filled/flashing. TID 0x0C (this cycle)
  preferred, 0x0B (EWMA) fallback, UASID 0x24 raw counts.
- **DTCs:** confirmed (Mode $03), pending (Mode $07), permanent
  (Mode $0A). Tap a code for its plain-English meaning, system and
  causes from the embedded 120-code table (codes outside the table
  still show their number). **Clear Codes (Mode $04)** is the one
  write: two confirms, re-reads all three lists to verify 0 codes,
  logs to `/ext/apps_data/obd_gauges/clear.log`.
- **Readiness / I/M monitors** (Mode 01 PID 0x01): MIL, DTC count,
  each monitor READY / NOT READY / N/A.
- **Mode 06 Tests:** every available test result with value vs
  min/max and PASS/FAIL.
- **Vehicle Info (Mode $09):** VIN, CALID, CVN, ECU name.
- **Odometer + Sale Sheet:** chassis odometer live from the car
  (Mode 01 PID 0xA6 where supported), engine-swap tracker (install
  date, chassis at install, engine starting mileage — app-side only,
  saved to `swap.txt`), Sale Sheet / disclosure text saved to
  `sale_sheet.txt`. Chassis mileage is the vehicle's true mileage;
  engine mileage is separate. Cluster correction only generates a
  record when the true mileage is verified from the car itself.
- **Custom PID slot:** one slot, Mode 01 or 22, hex PID/DID, formula
  (A, A-40, A*100/255, (256A+B)/100, (256A+B)/4, A*3, A*0.005,
  256A+B), short label. Saved to SD.
- **Settings:** Units MPH/kmh, Temp °F/°C, redline (default 6000
  RPM), Beep ON/OFF, baud (default 38400).

## Controls

- Splash: any key to enter (Back on the splash exits the app).
- Menus: Up/Down to move, OK to open, Back to go back.
- Live Gauges: Left/Right flips dial / bars / sparklines pages.
- Diagnostics list: Up/Down scrolls, OK on an item for detail.
- Diag ON/OFF: OK toggles one item.
- DTC list: OK on a code shows its meaning; Clear Codes needs two
  OKs, Back cancels at any point.

## Transport

Flipper USART, GPIO 13 TX / GPIO 14 RX, GND pin 18, 3.3V TTL,
38400 baud, to an ELM327 / STN UART OBD-II adapter. Read-only
except Clear Codes (Mode $04, two confirms). Nothing else writes
to the car.

## Honest limits

- **Nothing is tested on live hardware yet.** Use Demo mode first.
- **CAN 2006+ only.** A 2003 Dodge Ram 1500 is Chrysler PCI /
  J1850 VPW on pin 2 — no CAN on its OBD2 port — so this app shows
  NO DATA on that truck.
- **Oil pressure and injector pulse width have no standard Mode 01
  PID** — the app shows NO DATA for them unless a documented custom
  PID is entered in the Custom PID slot. Oil temp (0x5C) is
  temperature, not pressure. Never a faked value.
- **CAN Commander is not integrated** — no documented UART ELM327
  protocol for it was found; transport is the standard ELM327 UART
  path above.
- **The app does NOT write a cluster odometer.** Rolling an
  odometer back to deceive a buyer is federal odometer fraud.
- DTC meanings come from a 120-code embedded table, not the full
  4,452-code database — codes outside the table still show their
  number.
- Mode 06 decodes the CAN (ISO 15765-4) layout only; pre-CAN
  J1850/VPW TID/CID layouts are not decoded.

## SD files

| File | What |
|---|---|
| `/ext/apps_data/obd_gauges/diag.txt` | Diagnostics ON/OFF toggles + Custom PID |
| `/ext/apps_data/obd_gauges/swap.txt` | Odometer swap record |
| `/ext/apps_data/obd_gauges/sale_sheet.txt` | Sale Sheet / Disclosure |
| `/ext/apps_data/obd_gauges/cluster.log` | Cluster correction records |
| `/ext/apps_data/obd_gauges/clear.log` | Clear Codes log |
| `/ext/apps_data/obd_gauges/log.csv` | OBD log |
