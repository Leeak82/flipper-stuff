# Volt Probe — Flipper Zero app

A Flipper Zero app (`.fap`, built with uFBT) that turns the GPIO header
into three tools: a **voltmeter**, a **fuse tester**, and a **power probe**.

> **TESTED ON REAL HARDWARE.** Dec 1, 2026 — Anthony Lee tested it
> on his Flipper and it works. Before trusting it on a car, check it
> on a known source first: a AA battery should read about 1.5 V on
> direct range, x1, PA7.

## What it can actually do — and what it cannot

The Flipper is not a multimeter. It has a 12-bit ADC with a 2.048 V
reference, 3.3 V logic pins (20 mA max each), a 5 V rail and a 3.3 V
rail. This app stays inside those limits and says so on screen. It
does **not** measure resistance/ohms, current, or high voltage
directly, and it will not run a motor, lamp, injector or starter.

## 1. Voltmeter

Reads the ADC on a selectable GPIO pin, 10 times a second, with
min/max and hold.

| Pin (header) | ADC channel |
|---|---|
| PA7 (pin 2, default) | Ch12 |
| PA6 (pin 3) | Ch11 |
| PA4 (pin 4) | Ch9 |
| PC3 (pin 7) | Ch4 |
| PC1 (pin 15) | Ch2 |
| PC0 (pin 16) | Ch1 |

- **Up / Down:** change sense pin
- **Left / Right:** change range
- **OK:** hold / release
- **Back:** menu

Ranges:

| Range | What it means | Max |
|---|---|---|
| x1 Direct | No divider, pin straight to source | 2.048 V |
| x6 | 10k source-to-tap + 2k tap-to-GND divider, tap to sense pin | ~12.29 V |
| x11 | 10k + 1k divider, same wiring | ~22.53 V |

**Direct range is 0–2.048 V only. Never put more than 3.3 V straight
on a pin.** A 12 V car battery straight on PA7 will damage the
Flipper. Use the divider for anything over 2 V, and check the divider
on a known source first.

## 2. Fuse Tester

A voltage-presence test, **not** an ohms meter — the Flipper cannot
read resistance.

Wiring (circuit **power OFF**, fuse isolated):

```
Flipper 3V3 (pin 9) -> 1k resistor -> fuse -> PA7 (pin 2)
                                          PA7 -> 10k resistor -> GND
```

- **GOOD** — voltage present through the fuse (sense near 3.3 V,
  ADC saturates). Beeps + vibrates once.
- **BLOWN** — sense at ~0 V, pulled down by the 10k.
- **SUSPECT** — sense in between (150 mV – 1 V): high resistance,
  corroded fuse or bad contact. Pull it and look at it.

The 1k resistor limits current if you short the probes; the 10k
pull-down is what makes a blown fuse read 0 V instead of floating.

## 3. Power Probe

- **5 V out (pin 1):** toggled in the app, via OTG. Up to 1.2 A on
  USB, less on battery. The app watches for an OTG fault and shuts
  5 V off if one happens.
- **3.3 V out (pin 9):** always on by default, shown on screen.
  It is not toggled from the app because that rail also powers the
  SD card.
- **Signal PB2 (pin 6):** OFF / LOW (0 V) / HIGH (3.3 V) / PULSE
  (1 Hz). 3.3 V logic, **20 mA max**.

Use it to trigger a relay, feed a sensor, or drive a logic input.
It will **not** power a motor, lamp, injector or starter directly —
use a relay for those. Fuse your probe lead. All outputs turn off
when the app exits. The screen also shows the live sense voltage
(PA7) and the Flipper battery voltage while you probe.

**Never probe airbag wiring, and never backfeed an ECU power pin
with 5 V.**

## Install

Copy `dist/volt_probe.fap` to `/ext/apps/GPIO/` on the Flipper's
microSD card (or `ufbt launch` while the Flipper is connected over
USB), then open Apps → GPIO → Volt Probe.

Remove any GPIO module (WiFi Devboard, etc.) before probing — PA7 /
PA6 / PA4 are also the external SPI pins.

## Build

Requires Python 3 and uFBT:

```sh
pip install --user ufbt
ufbt update          # fetch the Flipper SDK (1.5.1 used here)
cd volt-probe
PYTHONPATH=~/.local/lib/python3.12/site-packages ufbt   # -> dist/volt_probe.fap
```

## Host tests

The scaling, fuse verdicts and min/max logic live in `volt_logic.c`
(no Flipper includes) and are tested on the host:

```sh
gcc -Wall -Wextra -I. -o /tmp/volt_logic_test tests/host_test.c volt_logic.c
/tmp/volt_logic_test   # "All host tests passed."
```

They cover: divider ratios and full-scales (x1 2.048 V, x6 12.288 V,
x11 22.528 V), 12 V through both dividers, fuse verdict boundaries
(1000 mV GOOD / 150 mV BLOWN, middle band SUSPECT), and min/max
tracking.

## Files

| File | What it is |
|---|---|
| `application.fam` | uFBT manifest (appid `volt_probe`, GPIO category) |
| `volt_probe.c` | App: UI, sampling timer, ADC + power HAL |
| `volt_logic.h` / `volt_logic.c` | Pure scaling / fuse / min-max logic |
| `volt_probe_10px.png` | 10×10 app icon |
| `tests/host_test.c` | Host tests for `volt_logic.c` |

## Limits — read before trusting a reading

- ADC is 12-bit, ~10 effective bits, noisy SMPS supply; expect
  roughly ±0.1 V accuracy on direct range, worse through a divider.
  This is a go/no-go probe, not a calibrated meter.
- Direct range saturates at 2.048 V — anything higher shows as
  `>2.05 V` (x1) and tells you nothing about the true voltage.
- Fuse test cannot tell a 0.1 Ω fuse from a 5 Ω corroded one
  precisely; SUSPECT means "look closer", not a resistance value.
- Power probe is low-current only (see above).
- **Tested on real hardware Dec 1, 2026** — see the note at the top.
