# Flipper Stuff

Made by UR2EZ.

Flipper Zero apps. Source only — no .fap binaries in this repo. Each app folder also has a prebuilt `.fap.txt` (base64). To install one without building: download the `.fap.txt`, run `base64 -d blue_scan.fap.txt > blue_scan.fap`, then copy the .fap to the Flipper.

## Scanner

- BlueScan v1.5 — Passive Sub-GHz signal scanner, 300-928 MHz, Tune mode. `scanner/blue-scan/`
- FreqID v1.2 — Frequency analysis, live device-type guess, pick your scan ranges. `scanner/freq-id/`

## Vehicle

- UR2EZ OBD v1.0 — OBD diagnostics, 81 toggleable items, misfires, DTC, clear codes. `vehicle/ur2ez-obd/`
- UR2EZ CAN v1.1 — CAN switches with live button editing, window motor test. Switch Test: press a button, see what it does, label it. `vehicle/ur2ez-can/`
- UR2EZ Key v1.0 — Back up your own car fob and garage remote. `vehicle/ur2ez-key/`
- Mikey2 v1.1 — Add a key with a dealer PIN, ON/OFF, no brute-force. `vehicle/mikey2/`

## Tools

- Volt Probe v1.0 — Voltage meter, fuse tester, power probe. `tools/volt-probe/`
- Boot Sniffer 2.4 — WiFi PMF vulnerability scanner (Flipper app + ESP32 firmware). `tools/boot-sniffer/` — also in Leeak82/Boot-Sniffer-2.4

## Archive

- UR2EZ Hub v1.0 — SUPERSEDED. Too big to load (187 KB). Use the four vehicle apps above instead. `archive/ur2ez-hub/`

## Build

In the app folder:

```sh
PYTHONPATH=$HOME/.local/lib/python3.12/site-packages python3.12 -m ufbt build
```

The .fap goes to `dist/` in that folder. Boot Sniffer firmware: see `tools/boot-sniffer/README.md`.

Note: app icons (`*_10px.png`) are not in this repo — add your own icon file next to `application.fam` before building, or remove the `fap_icon` line.

## Install

Copy the built .fap to the Flipper SD card with qFlipper:

- Sub-GHz: `blue_scan.fap`, `freq_id.fap`, `ur2ez_key.fap` → `/ext/apps/Sub-GHz/`
- GPIO: `ur2ez_obd.fap`, `ur2ez_can.fap`, `mikey2.fap`, `volt_probe.fap`, `boot_sniffer_24.fap` → `/ext/apps/GPIO/`

Run Demo mode first in the vehicle apps — no car or adapter needed.

## Limits

- Nothing tested on live hardware unless a folder README says so.
- 2003 Ram is PCI, not CAN — CAN apps show NO DATA on it.
- Stock firmware refuses 464-779 MHz, so 470-520 MHz shows as skipped.
- Mikey2 needs a dealer PIN for a vehicle you own. No PIN brute-force.
- No odometer rollback. Odometer is chassis mileage, not engine mileage.
- CAN Switches and Mikey2 are parked-only, never while driving.
