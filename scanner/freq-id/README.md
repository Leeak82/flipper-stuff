# FreqID — live device-type guess from frequency analysis (Flipper Zero)

Built by **LeeAK907**.

A passive scanner: it sweeps the Flipper's CC1101 across the
sub-GHz bands, measures RSSI over time on each frequency, and
shows a LIVE best guess of what kind of device is transmitting —
key fob, garage remote, TPMS, weather sensor, public-safety
radio, ISM / LoRa — with a confidence and the pattern behind the
guess. Hold on a strong signal (or open Analyze Frequency) and
it parks on that frequency and keeps analysing live as more
samples arrive: pattern, duty cycle, bandwidth estimate and
burst time all update in real time.

> **NOT yet tested on real hardware.** v1.2 is built with uFBT
> and passed APPCHK on the VM — run it on your Flipper first,
> that is the real test.

## What's new in v1.2

- **470–520 MHz is in now.** It was missing two ways: 513–520
  was in *no* band at all, so it was never scanned, and stock
  firmware's HAL refuses 464–779 MHz, so 470–512 was refused
  at runtime too. The old 450–512 band is split into 450–470
  + 470–520, and 470–520 gets its own toggle in Scan Ranges
  (`470-520 MHz`, label `UHF 470`). The classifier adds a
  T-band rule: steady carrier on 470–520 = Public safety /
  UHF T-band radio, burst/repeat = UHF sensor / GMRS-type
  device — capped at **MED, never HIGH** on frequency alone.
- **Skipped steps are now visible.** When the firmware HAL
  refuses steps, the scan screen's bottom line shows
  `SKIP n` instead of the ranges, and the Scan Ranges screen
  footer shows `SKIP n steps (HAL)`. On **stock** firmware a
  470–520 sweep shows `SKIP 251` — those steps are never
  actually scanned. On Unleashed / wider HAL they scan.
  The band is in the app; the firmware is the limit.

## What's new in v1.1

- **Beep ON/OFF in the menu.** Menu → **Beep: ON** toggles it
  to OFF. Beep OFF silences every beep in Scan and Analyze, on
  any signal level, including auto-hold. It toggles the same
  mute flag Long OK already used, so menu and Long OK can never
  disagree — the menu label always shows the real state, and the
  Scan/Analyze screens show `MUTE` top-right while the beep is
  off. **Vibration on HOT+ still works** — only the beep is
  silenced. Default is Beep ON.

## Opening screen

On launch FreqID shows a splash screen — **FreqID / Built by
LeeAK907** — before the menu. Any key dismisses it. The same
credit is in About & Limits.

## What it measures (live)

For the frequency it is parked on, every 30 ms it samples RSSI
and tracks:

- **Peak / current RSSI** — strongest and live signal strength.
- **Pattern** — `BURST` (one short burst < 500 ms then gone),
  `INTERMIT` (repeating short bursts), `CONTIN` (steady,
  present ≥ 2 s), `---` while sweeping (pattern unknown until
  a hold parks on the frequency).
- **Duty %** — share of the analyse window the signal was present.
- **BW** — bandwidth estimate from neighbour probes at
  −200 / −100 / +100 / +200 kHz, run once every ~2 s while
  analysing. `BW --` means the probe has not run yet, not that
  the signal is narrow. 50 / 100 / 200 / 400 kHz.
- **Burst ms** — longest single burst seen.

## How it guesses (and why it is only a guess)

| Frequency | Pattern | Likely device |
|---|---|---|
| 315 MHz | Burst | Car key fob / garage remote |
| 315 MHz | Intermittent | TPMS / tire sensor / weather sensor |
| 433.92 MHz | Burst | Garage remote / key fob / alarm sensor |
| 433.92 MHz | Intermittent | Weather station / wireless sensor |
| 380–420 / 700 / 800 MHz | Continuous | Public safety radio / P25 trunking |
| 380–420 / 700 / 800 MHz | Intermittent | Public safety radio / P25 trunking |
| 470–520 MHz | Continuous | Public safety / UHF T-band radio |
| 470–520 MHz | Burst / Intermittent | UHF sensor / GMRS-type device |
| 902–928 MHz, 863–870 MHz | Any | ISM sensor / LoRa device |
| Anything else / too weak | Any | Unknown device |

Confidence: **LOW** while sweeping (one 30 ms sample says
nothing about the pattern) and for weak signals; **MED** for a
strong signal with a matching pattern; **HIGH** only for a
steady carrier on a public-safety band — except 470–520 MHz,
which is capped at **MED** even when strong (T-band is shared
with GMRS, business and sensors, so frequency alone never
earns HIGH there). The screen says `LIKELY MED` /
`LIKELY HIGH` — the type is never stated as fact.

## Scan Ranges — pick what it scans

Menu → **Scan Ranges**. The sweep only scans what you picked,
and the scan screen's bottom line shows the active ranges
(`ALL`, `FED`, `PUBSAFE`, `ISM`, `3 bands`, `CUSTOM 400-420`).

- **Preset row:** Left/Right (or OK) cycles
  ALL → FED → PUBSAFE → ISM → CUSTOM → ALL. If you toggle
  bands by hand the preset shows `MIXED`.
- **Band toggles:** 315, 380–400, 406–420, 433.92, 450–470,
  470–520, 700, 800, 902–928 — each ON/OFF. (The two 700 MHz
  bands share one toggle.) Toggling a band turns Custom off.
- **Custom row:** turn Custom ON to sweep a custom range
  instead of the bands.
- **Start / End rows:** set the custom range in 300–928 MHz.
  Left/Right steps the frequency, OK steps it up. Start is
  never allowed past End (End follows Start up, and vice versa).
- **Step row:** cycles the step size for Start/End —
  10 kHz / 100 kHz / 1 MHz / 10 MHz.

Presets: ALL = all 9 toggles; FED = 380–400 + 406–420;
PUBSAFE = 450–470 + 470–520 + 700 + 800; ISM = 315 + 433.92 + 902–928.
A custom range is swept at 200 kHz steps; a full 300–928 MHz
custom range is 3,141 steps. If nothing is enabled (or the
region/HAL refuses every step) the scan shows NO FREQUENCIES.

## Passive only

Receive / RSSI only. This app **never transmits**: there is no
TX call anywhere in it. No jamming, no decryption, no decoding
of any content. It measures received energy over time only.

## Bands

| Frequency | Label | What lives there |
|---|---|---|
| 315 MHz (spot) | 315MHz | Key fobs, TPMS, sensors |
| 380–400 MHz | DoD P25 | DoD / federal P25 trunking |
| 406.1–420 MHz | Federal | Federal band |
| 433.92 MHz (spot) | 433MHz | Garage remotes, weather stations |
| 450–470 MHz | UHF 450 | UHF public safety / federal |
| 470–520 MHz | UHF 470 | UHF T-band public safety / GMRS |
| 764–776 MHz | 700 PS | 700 MHz public safety |
| 794–806 MHz | 700 PS | 700 MHz public safety |
| 851–869 MHz | 800 Trk | 800 MHz public safety trunking |
| 902–928 MHz | ISM 900 | ISM / LoRa |

## Controls

### Main menu

| Item | Action |
|---|---|
| Start Scan | Sweep the picked ranges, live guess on screen |
| Analyze Frequency | Park on any frequency in 300–928 MHz, analyse live |
| Scan Ranges | Pick bands / preset / custom range |
| Beep: ON / OFF | Turn beeps off in Scan + Analyze (vibration still works) |
| Recent IDs | Last 10 identified devices |
| About & Limits | Guesses, ranges, limits |
| Exit | Clean exit — stops the timer, releases the radio |
| Back (from menu) | Same as Exit |

### Scan screen

| Key | Action |
|---|---|
| OK | Hold on current frequency (analyse live) / resume sweep |
| OK (on an error screen) | Retry starting the radio |
| Long OK | Mute / unmute beeps (same as menu Beep: ON/OFF) |
| Up / Down | Threshold ±5 dB (−95 to −55 dBm, default −85) |
| Back | Back to menu |

Auto-hold: at −60 dBm (HOT) and above the sweep locks onto
that frequency and starts analysing it live. Any key resumes
the sweep. Leaving a hold records the ID (if ≥ 10 samples and
a signal was actually present).

Beep OFF (menu → Beep: OFF, or Long OK) silences every beep
in Scan and Analyze, including on auto-hold. The screens show
`MUTE` top-right while off. Vibration on HOT+ still works.

### Analyze screen

| Key | Action |
|---|---|
| OK | Lock / unlock the tuned frequency |
| OK (on an error screen) | Retry starting the radio |
| Long OK | Mute / unmute beeps (same as menu Beep: ON/OFF) |
| Left / Right | Cycle step size (10 kHz → 100 kHz → 1 MHz → 10 MHz) |
| Up / Down | Frequency ± one step (hold to keep stepping) |
| Back | Back to menu (records the ID if analysed) |

### Scan screen layout

```
433.920 MHz 433MHz        SCAN
Garage remote
[##########--------------------]
RSSI -55 dBm   Pk -52 dBm
BURST 12% BW 50k 300ms
LIKELY MED HOLD ALL
```

- Line 1: frequency + band, with `SCAN` / `ANLZ` (or `MUTE`)
  top-right.
- Line 2: live device guess, big. Never stated as fact —
  the bottom line says LIKELY + confidence.
- Bar: RSSI −100..−30 dBm.
- Line 3: live RSSI and peak.
- Line 4: pattern + duty + bandwidth + longest burst while
  analysing; `Sweeping - hold to ID` while sweeping.
- Line 5: `LIKELY <confidence> <HOLD/SWEEP> <ranges>`.

### Analyze screen layout

Same, but the bottom line reads `LIKELY MED STEP 100 kHz`
(or `LIKELY MED LOCKED`, or `INVALID 348.000 MHz skipped`
when a step was refused by the firmware).

## What it can and cannot do — read this first

- **A guess is a guess.** Frequency + RSSI + burst pattern
  cannot definitively identify a device. The same frequency
  is shared by many device types. Trust the pattern, not the
  name — and never act on an ID as if it were proven.
- **RSSI is NOT distance.** A weak nearby transmitter and a
  strong distant one read the same.
- **RSSI is NOT identity, NOT direction, NOT content.**
- **VHF government band (138–174 MHz) is NOT scanned.**
  The stock CC1101 only covers ~300–928 MHz.
- **No 2.4 GHz.** That needs the WiFi devboard, which this
  app does not use.
- **Stock HAL path ranges filter some steps at runtime.**
  Only 300–348, 387–464 and 779–928 MHz pass
  `is_frequency_valid` on stock firmware; the app asks the
  radio per step, so whatever your firmware allows is what
  gets scanned — Unleashed may allow more. That is why
  470–520 looked missing: on stock, all 251 of its steps
  are refused and the scan screen shows `SKIP 251`.
  On Unleashed / wider HAL they scan.
- **200 kHz steps can miss a narrowband signal** sitting
  between steps. The neighbour probe only runs while
  analysing a parked frequency.
- **External CC1101:** FreqID scans with the *internal*
  radio. On entering a scan it probes for an external CC1101
  the stock way; the result is only used for the antenna
  scale in BlueScan and is not shown here.

## Recent IDs + log

Identifications are kept in a last-10 list (menu → Recent IDs)
and appended to the SD card:

```
/ext/apps_data/freq_id/hits.log
```

One line per ID: timestamp, frequency, guessed type,
confidence, pattern, duty, bandwidth, longest burst, peak RSSI.
A missing SD card never breaks the scan — logging is
best-effort.

## Build

Requires uFBT with the Flipper 1.5.1 SDK (same setup as BlueScan):

```sh
cd freq-id
PYTHONPATH=$HOME/.local/lib/python3.12/site-packages python3.12 -m ufbt build
```

Output: `dist/freq_id.fap` (APPCHK passed, API 88.2, Target 7).
Copy the fresh build into `dist/` — uFBT leaves it in
`~/.ufbt/build/freq_id.fap`.

Host tests for the pure logic (classifier table, burst vs
continuous, duty cycle, bandwidth, stability, step list,
range presets / toggles / custom range, tune stepping,
formatting) — no SDK needed:

```sh
gcc -Wall -Wextra -I. -o /tmp/freq_id_logic_test tests/host_test.c freq_id_logic.c
/tmp/freq_id_logic_test
# All FreqID logic tests passed.
```

Lint (clang-format) is clean: `ufbt lint` (run `ufbt format`
first if it complains).

## Install (qFlipper)

1. Connect the Flipper over USB and open qFlipper.
2. Copy `dist/freq_id.fap` to the Flipper SD card at
   `/ext/apps/Sub-GHz/freq_id.fap` (create the folder if needed).
3. On the Flipper: Apps → Sub-GHz → FreqID.
4. Splash screen shows **FreqID / Built by LeeAK907** — any
   key dismisses it to the menu.
5. Menu → Start Scan. Hold the Flipper upright; the stock
   antenna is the PCB trace, so orientation matters — rotate
   it if a signal reads weak.
6. First test: press a 433 MHz garage remote / car fob near
   the Flipper and watch the guess, pattern and duty update
   live on the hold.

## Files

| File | What it is |
|---|---|
| `freq_id.c` | App: splash, UI, sweep + analyze + ranges views, timer, radio, beeps, vibration, SD log |
| `freq_id_logic.h` / `.c` | Pure logic: band table, levels, bar, formatting, step list, tune stepping, analyser, classifier, range selection |
| `tests/host_test.c` | Host tests for the logic (gcc, no SDK) |
| `application.fam` | uFBT manifest (appid `freq_id`, v1.2) |
| `LICENSE` | MIT license |
| `freq_id_10px.png` | App icon (placeholder — BlueScan icon reused) |
| `dist/freq_id.fap` | Built app, APPCHK passed — NOT committed, upload as a Release asset |
