# BlueScan — passive gov / sub-GHz signal radar detector for Flipper Zero

A radar-detector-style scanner: it sweeps the Flipper's CC1101 radio
across government and sub-GHz bands, reads RSSI (received signal
strength) at each step, and shows how strong the signal is — FAR /
SIGNAL / WARM / HOT / VERY CLOSE — with a big bar, a beep rate that
speeds up as the signal gets stronger, and vibration on HOT and above.

> **TESTED ON REAL HARDWARE.** v1.1 was tested Dec 1, 2026:
> 413.099 MHz Federal, SIGNAL, RSSI −80 dBm, 10 passes, WiFi
> devboard attached (photo verified). v1.5 is built with uFBT
> (SDK 1.5.1 / API 88.2) and passed APPCHK on the VM — run it
> on your Flipper first, that is the real test for v1.5 (v1.2
> to v1.4 were never tested on hardware either).

## What's new in v1.5

- **470–520 MHz is in now.** It was missing two ways: 513–520
  was in *no* band at all, so it was never scanned, and stock
  firmware's HAL refuses 464–779 MHz, so 470–512 was refused
  at runtime too. The old 450–512 band is split into 450–470
  + 470–520 (`UHF 470`), covered by the same UHF menu toggle
  (now labelled `450-520 MHz: ON/OFF`).
- **Skipped steps are now visible.** When the firmware HAL
  refuses steps, the scan screen's bottom line shows
  `ALL SKIP n` instead of the threshold/UHF line. On **stock**
  firmware an ALL sweep shows `SKIP 376` and a 470–520 sweep
  shows all 251 steps skipped — they are never actually
  scanned. On Unleashed / wider HAL they scan. The band is
  in the app; the firmware is the limit.

## What's new in v1.4

- **Beep: ON / OFF in the menu.** The beep could already be
  silenced with Long OK, but there was no obvious way to turn
  it off. Menu → **Beep: ON** toggles it to **Beep: OFF** — the
  menu item and Long OK flip the *same* setting, so they can
  never disagree. Beep OFF silences every beep in Scan mode
  and Tune mode, on any signal level, including auto-hold.
  **Vibration on HOT and above still works** — only the beep
  is silenced. Default is Beep ON. While the beep is off, the
  scan and tune screens show `MUTE` in the top-right corner
  instead of `INT` / `EXT`, and the menu label always shows
  the current state.

## What's new in v1.3

- **Tune mode (menu → Tune Frequency).** Park on ANY frequency
  in 300–928 MHz — not just the sweep's band steps. Starts on
  the last swept/held frequency, or 433.92 MHz if there isn't
  one. Up/Down steps by the step size (hold the key to keep
  stepping), Left/Right cycles the step size through 10 kHz /
  100 kHz / 1 MHz / 10 MHz, OK locks the tuned frequency
  (tuning keys do nothing while locked; OK again unlocks).
  Same RSSI / proximity bar / EST range / beep / vibrate /
  hit-logging as holding a frequency in the sweep.
- **INVALID handling.** If the firmware's `is_frequency_valid`
  refuses a frequency (stock HAL gaps, e.g. 348–387 MHz and
  464–779 MHz), Tune shows `INVALID <freq> skipped` and parks
  on the nearest valid step in the direction you were stepping
  — the radio is never parked on a refused frequency, and the
  app never crashes. At 300 / 928 MHz it stops — it never
  wraps around.
- **Peak in Tune mode** is per tuned frequency (strongest RSSI
  on the frequency currently parked on), reset when the
  frequency changes.

## What's new in v1.2

- **Estimated range on the proximity bar.** The scan screen
  now shows `EST 0.6-3mi INT` (or `EXT`) on the status line,
  right under the bar next to the RSSI — feet for close
  ranges, miles for far ones, never metres on screen. The
  reference is a strong 5 W handheld on the gov bands; see
  the "Estimated range" section for the full tables,
  including the weak-transmitter numbers and the warning
  that RSSI is not distance.
- **Antenna toggle (menu → Antenna: INT / EXT).** Picks the
  range scale. INT = internal PCB antenna, EXT = external
  CC1101 + real antenna (~3x the range, about +10 dB). If an
  external CC1101 is detected when a scan starts, EXT is
  picked automatically — until you change it in the menu,
  then your choice wins. The scan screen's top-right corner
  shows which scale is active (INT / EXT).
- **Peak display fixed.** v1.1's Pk read −120 dBm in the live
  photo because the peak was reset on every step. Pk is now
  per-pass / per-hold (strongest RSSI seen this pass, or on
  the held frequency), reset only on scan start, group/UHF/
  mode change, or a new pass.
- The scan screen's bottom line now shows band group +
  threshold + UHF state (`FED thr -90 UHF ON`) instead of
  the key hints (those live in About & Limits).

## What's new in v1.1

- **RADIO BUSY fixed.** v1.0 said "RADIO BUSY / Another app holds
  the Sub-GHz radio" on the very first scan, with no other app
  running. Root cause: `subghz_devices_begin()` *always* returns
  false for the internal CC1101, because its interconnect has
  `.begin = NULL` (stock 1.5.1:
  `lib/subghz/devices/cc1101_int/cc1101_int_interconnect.c`) and
  `devices.c` only calls `begin` when it is non-NULL. v1.0 treated
  that false as "radio busy". It was never busy — the check was
  wrong. The stock SubGHz app only calls `begin()` on the external
  path, and the stock TxRx worker calls it and ignores the return.
  v1.1 does the same. Start order now follows the stock worker
  (reset, idle, load preset, then per step idle → set frequency →
  flush RX → enter RX) and stop order is idle, sleep, end.
- **Second bug found while tracing the first:** v1.0's menu
  navigation callback returned `true`, and the dispatcher only
  stops when it returns `false` — so Back from the menu never
  exited the app at all. It now returns `false`, and the menu has
  an explicit **Exit** item. Both paths run the same free path,
  which stops the timer and releases the radio.
- **450–512 MHz UHF band added**, menu-toggleable (default ON).
- **Hop mode added**: menu toggle Sweep / Hop. Hop shuffles the
  step list (Fisher-Yates) and reshuffles every pass.
- **Error screens are honest now:** NO RADIO (no CC1101 found),
  RADIO BUSY (genuinely held), and NO FREQUENCIES (region/HAL
  refused every step) are three different screens. OK retries
  the start from any of them.

## Passive only

Receive / RSSI only. This app **never transmits**: there is no TX
call anywhere in it. No jamming, no decryption, no P25 decode, no
demodulation of any content. It cannot tell you **who** is
transmitting or **what** they are saying — only that energy is
present on a frequency, and roughly how strong it is.

## Bands scanned

| Frequency | Label | What lives there |
|---|---|---|
| 315 MHz (spot) | 315MHz | Generic sub-GHz activity (key fobs, sensors) |
| 380–400 MHz | DoD P25 | DoD / federal P25 trunking |
| 406.1–420 MHz | Federal | Federal band |
| 433.92 MHz (spot) | 433MHz | Generic sub-GHz activity |
| **450–470 MHz** | UHF 450 | **UHF public safety / federal** |
| **470–520 MHz** | UHF 470 | **UHF T-band public safety / GMRS** |
| 764–776 MHz | 700 PS | 700 MHz public safety |
| 794–806 MHz | 700 PS | 700 MHz public safety |
| 851–869 MHz | 800 Trk | 800 MHz public safety trunking |
| 902–928 MHz | ISM 900 | ISM / sub-GHz activity |

### 450–512 MHz toggle

Menu → **450-520 MHz: ON/OFF**. Default ON. When OFF, the UHF
steps are excluded from the ALL and PUBSAFE sweeps; when ON,
they're included. No rebuild needed — the menu label always shows
the current state, and the scan screen's bottom line shows
`UHF ON` / `UHF OFF`. The band is in the PUBSAFE group as well as
ALL, so Left/Right to PUBSAFE still includes it while it's on.

### Pass times (30 ms/step, 200 kHz steps)

| Sweep | Steps | Time per pass |
|---|---|---|
| ALL, UHF on (default) | 868 | ~26 s |
| ALL, UHF off | 517 | ~15 s |
| PUBSAFE, UHF on | 564 | ~17 s |
| PUBSAFE, UHF off | 213 | ~6 s |
| FED 380–420 | 171 | ~5 s |
| ISM 315/433/900 | 133 | ~4 s |

### Hop mode

Menu → **Scan: SWEEP / HOP**. Default SWEEP.

- **Sweep** walks the steps in ascending frequency order.
- **Hop** visits the *same* steps in a shuffled order
  (Fisher-Yates, seeded from the RTC clock + tick counter) and
  reshuffles on every full pass and whenever the band group or
  UHF toggle changes. Same 30 ms/step, same RSSI / hold / beep
  logic — only the visit order changes. A frequency-hopping
  transmitter that a sequential sweep steps past can be caught
  by a hop landing on it mid-burst. The scan screen shows `HOP`
  or `SWEEP` (or `HOLD`) on the status line.

## Tune mode — hold any frequency in 300–928 MHz

Menu → **Tune Frequency**. This is separate from the sweep:
the sweep walks its band steps, Tune parks on exactly the
frequency you pick and stays there, sampling RSSI
continuously — the same listening you get from holding a
frequency in the sweep, but starting anywhere you want.

- **Range:** any frequency from 300 MHz to 928 MHz, the
  CC1101's whole range. Not limited to the band table — gaps
  between bands (e.g. 600 MHz) are tunable too, if the
  firmware allows them (see INVALID below).
- **Starting frequency:** the last swept/held frequency if
  there is one (e.g. you held 413.099 MHz in the sweep, Tune
  opens on 413.099 MHz), otherwise 433.92 MHz.
- **Step sizes (Left/Right cycles):** 10 kHz (fine) /
  100 kHz (default) / 1 MHz / 10 MHz (coarse). The current
  step is shown on the bottom line (`STEP 100 kHz`).
- **Up/Down:** frequency ± one step. Hold the key to keep
  stepping (key repeat). At 300 MHz stepping down stays at
  300 MHz; at 928 MHz stepping up stays at 928 MHz — it
  never wraps around.
- **OK: LOCK.** Locks the tuned frequency — Up/Down and
  Left/Right do nothing while locked, so you can't bump it
  by accident. The status line reads `LOCK` instead of
  `TUNE`. OK again unlocks. Long OK mutes, locked or not.
- **Same metering as the sweep:** proximity level + bar,
  `EST` range bracket (feet/miles, INT/EXT scale), beep rate
  that speeds up with signal strength, vibration on HOT and
  VERY CLOSE, hit logging to SD above the threshold.
- **Back** returns to the menu and releases the radio cleanly,
  same as leaving the scan view.

### INVALID — when the firmware refuses a frequency

The stock firmware's HAL only accepts 300–348, 387–464, and
779–928 MHz, so on stock firmware the gaps (348–387 MHz and
464–779 MHz) are refused — Unleashed may accept more. Tune
asks the radio about every frequency (`is_frequency_valid`),
so whatever your firmware allows is what you can park on.

- If the frequency you step to is refused, the screen shows
  `INVALID <freq> skipped` on the bottom line and the radio
  parks on the **nearest valid step in the direction you were
  stepping** instead. Example: stepping up from 340 MHz at
  100 kHz on stock firmware skips the 348–387 MHz gap and
  parks on 387 MHz, showing `INVALID 348.000 MHz skipped`
  (the first refused step). The radio is never parked on a
  refused frequency.
- If no valid frequency exists in that direction up to the
  band edge, the radio stays parked where it was and the
  screen keeps showing `INVALID`.
- Stepping again continues from the refused target, so
  repeated presses keep walking in the same direction
  instead of re-trying the same refused step.

## Proximity meter (RSSI → distance feel)

| RSSI | Level | Beep | Vibration |
|---|---|---|---|
| < −90 dBm | FAR / COLD | silent | — |
| −90 to −75 dBm | SIGNAL | every 1000 ms | — |
| −75 to −60 dBm | WARM | every 500 ms | — |
| −60 to −45 dBm | HOT | every 250 ms | on entering HOT |
| > −45 dBm | VERY CLOSE | every 120 ms | on entering + every 1 s while there |

Auto-hold: at −60 dBm (HOT) and above the sweep locks onto that
frequency and keeps sampling it. Any key resumes the sweep.

## Estimated range — with and without an antenna

The scan screen's `EST` readout is a **rough bracket, not a
measurement**. It assumes a **strong 5 W handheld** on the gov
bands, outdoors, with a clear-ish path. The transmitter's power
is unknown to the Flipper, so the same RSSI could be a weak
transmitter close by or a strong one far away — a −80 dBm
SIGNAL on a 5 W radio can be 0.6–3 miles away in town, while
the same −80 dBm from a 10 mW key fob would be a few hundred
feet at most. Walls, terrain, and antennas move every number.
Treat each bracket as "getting warmer / colder", never as an
exact distance.

### Strong transmitter — 5 W handheld / mobile / base (on-screen reference)

This is what `EST` on the scan screen shows. EXT is ~3x INT
(about +10 dB from an external CC1101 + real antenna).

| RSSI | Level | Internal PCB antenna (INT) | External CC1101 (EXT) |
|---|---|---|---|
| > −45 dBm | VERY CLOSE | <100 ft | <300 ft |
| −60 to −45 dBm | HOT | 100–500 ft | 300 ft–0.3 mi |
| −75 to −60 dBm | WARM | 500 ft–0.6 mi | 0.3–2 mi |
| −90 to −75 dBm | SIGNAL | 0.6–3 mi | 2–6 mi |
| < −90 dBm | FAR / COLD | 3+ mi * | 6+ mi * |

\* FAR / COLD means either a strong transmitter 3+ (INT) / 6+
(EXT) miles away, or a weak transmitter already out of range.
A 5 W base station can be heard even farther than this with
line of sight — miles farther, limited by terrain, not by
the Flipper's sensitivity.

### Weak transmitter — ~10 mW key fob / sensor (README only, not on screen)

Same radio, far shorter reach — this is why the on-screen
number must never be read as distance on its own.

| Antenna | Indoors | Outdoors |
|---|---|---|
| Internal PCB antenna | 65–160 ft | 160–330 ft |
| External CC1101 | 160–330 ft | 650 ft–0.3 mi |
| External + directional antenna | — | 0.3–0.6+ mi |

An external CC1101 with an LNA is roughly 10–15 dB better than
the internal radio, and turns about 16–33 ft of onboard range
into 230–500 ft external for a low-power transmitter — a 10–20x
range improvement on 868/915 MHz, where the internal match is
at its worst.

### Assumptions behind the numbers

- Free-space-ish falloff (~6 dB per doubling of distance) from
  the reference power, outdoors, 400–900 MHz.
- INT = Flipper's stock PCB-trace antenna, held upright.
  Orientation matters — rotate the Flipper if a signal reads
  weak. EXT = external CC1101 module with a real antenna.
- Indoor numbers assume walls in the way; outdoor numbers
  assume a mostly clear path. A hill, a building, or a metal
  roof can cut any of these by a lot, and a base station on a
  tower can stretch the strong-transmitter numbers far past
  the table.

## What it can and cannot detect — read this first

- **RSSI is NOT distance.** A weak nearby transmitter and a strong
  distant one read the same. Walls, terrain, antennas, and transmit
  power all move the numbers. The meter is a "getting warmer /
  colder" feel, not a rangefinder.
- **RSSI is NOT identity, NOT direction, NOT content.** A hit at
  385 MHz means energy on 385 MHz. It does not say it is police,
  federal, or a garage door — only the band label tells you what
  *usually* lives there.
- **VHF government band (138–174 MHz) is NOT scanned.** The stock
  CC1101 only covers ~300–928 MHz. This app cannot see VHF, and
  does not pretend to.
- **No 2.4 GHz.** That needs the WiFi devboard, which this app does
  not use.
- **Stock HAL path ranges filter some steps at runtime.** The
  stock firmware's `is_frequency_valid` only accepts 300–348,
  387–464, and 779–928 MHz, so on stock firmware only 450–464 of
  the UHF band is scannable, the whole 470–520 band and the
  whole 764–776 band are skipped, and 380–386.9 MHz is dropped
  (the app asks the radio per step, so whatever your firmware
  allows is what gets scanned — Unleashed may allow more).
  That is why 470–520 looked missing: on stock, all 251 of
  its steps are refused. The scan screen shows `SKIP n` so
  the missingness is visible, not silent.
- **200 kHz steps can miss a narrowband signal** sitting between
  steps. That is the speed/coverage trade-off, stated, not hidden.
  Hop mode helps with hoppers, not with narrowband signals
  sitting between steps.
- **External CC1101:** BlueScan scans with the *internal* radio.
  On entering a scan it probes for an external CC1101 the stock
  way (OTG rail on, check, OTG restored). If one answers, the
  Antenna scale defaults to EXT (menu → Antenna can override
  it), the scan screen's top-right corner shows `EXT`, and the
  `EST` readout uses the EXT brackets (~3x INT). An attached
  HotSwap / expansion board does not block the internal radio.
  For a first test, remove external modules anyway to rule
  them out.

## Controls

### Main menu

| Item | Action |
|---|---|
| Start Scan | Enter the scan view |
| Tune Frequency | Enter Tune mode — park on any frequency in 300–928 MHz |
| 450-520 MHz: ON/OFF | Toggle the UHF band (450-470 + 470-520) in/out of ALL + PUBSAFE |
| Scan: SWEEP / HOP | Toggle sequential vs shuffled visit order |
| Antenna: INT / EXT | Range-estimate scale: INT = internal PCB antenna, EXT = external CC1101 (~3x the range). Auto-picked from the probe on scan start until you change it |
| Beep: ON / OFF | Turn the beep off (or back on). Same setting as Long OK mute — silences all Scan/Tune beeps, vibration still works. Default ON |
| Recent Hits | Last 10 hits |
| About & Limits | Bands, modes, limits, troubleshooting |
| Exit | Clean exit — stops the timer, releases the radio |
| Back (from menu) | Same as Exit |

### Scan screen

| Key | Action |
|---|---|
| OK | Hold on current frequency / resume sweep |
| OK (on an error screen) | Retry starting the radio |
| Long OK | Mute / unmute beeps (same setting as menu → Beep: ON/OFF) |
| Left / Right | Cycle band group (ALL → FED → PUBSAFE → ISM) |
| Up / Down | Threshold ±5 dB (−95 to −55 dBm, default −85) |
| Back | Back to menu |

### Tune screen

| Key | Action |
|---|---|
| OK | Lock / unlock the tuned frequency (tuning keys do nothing while locked) |
| OK (on an error screen) | Retry starting the radio |
| Long OK | Mute / unmute beeps (same setting as menu → Beep: ON/OFF) |
| Left / Right | Cycle step size (10 kHz → 100 kHz → 1 MHz → 10 MHz → 10 kHz) |
| Up / Down | Frequency ± one step (hold to keep stepping) |
| Back | Back to menu (radio released cleanly) |

### Scan screen layout

```
413.099 MHz Federal        INT
SIGNAL
[##########--------------------]
RSSI -80 dBm   Pk -72 dBm
SWEEP EST 0.6-3mi INT
FED thr -90  UHF ON
```

- Line 1: frequency + band, with the antenna scale (INT/EXT)
  top-right (MUTE replaces it while muted).
- Line 2 + bar: proximity level and RSSI bar.
- Line 3: live RSSI and Pk — the strongest RSSI seen this
  pass (or on the held frequency while holding).
- Line 4: visit order (SWEEP / HOP / HOLD) + `EST` range
  bracket + antenna scale. This is the v1.2 range readout.
- Line 5: band group, threshold, UHF on/off (or "Any key
  resumes sweep" while holding).

### Tune screen layout

```
413.099 MHz Federal        INT
SIGNAL
[##########--------------------]
RSSI -80 dBm   Pk -72 dBm
TUNE EST 0.6-3mi INT
STEP 100 kHz  U/D tune
```

- Line 1: parked frequency + band (or `TUNE` if the frequency
  is in a gap between bands), with the antenna scale (INT/EXT)
  top-right (MUTE replaces it while muted).
- Line 2 + bar: proximity level and RSSI bar.
- Line 3: live RSSI and Pk — the strongest RSSI on the tuned
  frequency (reset when the frequency changes).
- Line 4: `TUNE` (or `LOCK` while locked) + `EST` range
  bracket + antenna scale.
- Line 5: step size + hint (`STEP 100 kHz  U/D tune`), or
  `LOCKED - OK to unlock` while locked, or
  `INVALID 600.000 MHz skipped` when the last step skipped a
  refused frequency.

## Troubleshooting

### It still says RADIO BUSY / NO RADIO / NO FREQUENCIES

v1.0's RADIO BUSY was a bug in the app (see "What's new in
v1.1") and should be gone. If v1.1 still shows an error:

1. **Read which screen it is.** NO RADIO = no CC1101 found at
   all. RADIO BUSY = genuinely held by another app. NO
   FREQUENCIES = every step in the selected group was refused —
   try another band group, or turn UHF on.
2. **Close any other radio app first** — SubGHz, Frequency
   Analyzer, any app that uses the radio — then press OK on the
   error screen to retry. The app retries once by itself on
   entering the scan, and OK retries again.
3. **Remove external modules** (HotSwap board / CC1101 expansion
   board) for the first test, then re-add them one at a time.
4. **Reboot the Flipper.** A previous app that crashed or never
   released the radio leaves the lock stuck until reboot.
5. **Exit cleanly** — use menu → Exit, or Back from the menu.
   That path stops the timer and releases the radio
   (idle → sleep → end, then registry deinit), so the next launch
   starts clean.

### What to send back if it still fails

- The exact error screen title (NO RADIO / RADIO BUSY /
  NO FREQUENCIES).
- Firmware name + version (Settings → System → About, e.g.
  Unleashed + version number).
- Whether an external CC1101 / HotSwap board was attached
  (the scan screen shows `EXT` if one was detected).
- Which band group was selected, and whether UHF was ON or OFF.
- Whether a reboot fixed it, and whether OK-retry fixed it.

## Hits log

Detections are kept in a last-10 list (menu → Recent Hits) and
appended to the SD card:

```
/ext/apps_data/blue_scan/hits.log
```

One line per detection event: timestamp, frequency, band, peak
RSSI. A missing SD card never breaks the scan — logging is
best-effort.

## Build

Requires uFBT with the Flipper 1.5.1 SDK (same setup as Volt Probe):

```sh
cd gov-scanner
PYTHONPATH=$HOME/.local/lib/python3.12/site-packages python3.12 -m ufbt build
```

Output: `dist/blue_scan.fap` (24,708 bytes, APPCHK passed, API 88.2,
Target 7). Copy the fresh build into `dist/` — uFBT leaves it in
`~/.ufbt/build/blue_scan.fap`.

Host tests for the pure logic (band table, levels, beep rates,
step list, UHF toggle, hop permutation, tune stepping / step-size
cycling / clamping, formatting) — no SDK needed:

```sh
gcc -Wall -Wextra -I. -o /tmp/blue_scan_logic_test tests/host_test.c blue_scan_logic.c
/tmp/blue_scan_logic_test
# All BlueScan logic tests passed.
```

Lint (clang-format) is clean: `ufbt lint` (run `ufbt format`
first if it complains).

## Install (qFlipper)

1. Connect the Flipper over USB and open qFlipper.
2. Copy `dist/blue_scan.fap` to the Flipper SD card at
   `/ext/apps/Sub-GHz/blue_scan.fap` (create the folder if needed).
   If an old `blue_scan.fap` is already there, overwrite it —
   v1.0's file is 13,892 bytes, v1.1's is 17,692 bytes, v1.2's
   is 18,876 bytes, v1.3's is 23,808 bytes, v1.4's is 24,268 bytes,
   v1.5's is 24,708 bytes.
3. On the Flipper: Apps → Sub-GHz → BlueScan.
4. Menu → Start Scan. Hold the Flipper upright; the stock antenna
   is the PCB trace, so orientation matters — rotate it if a
   signal reads weak.
5. First test: UHF ON, Sweep, ALL group, no external module
   attached. Then try Hop, and re-attach the external module to
   confirm the `EXT` tag shows.

## Files

| File | What it is |
|---|---|
| `blue_scan.c` | App: UI, sweep + tune views, timer, radio, beeps, vibration, SD log |
| `blue_scan_logic.h` / `.c` | Pure logic: band table, levels, bar, formatting, step list, hop shuffle, tune stepping |
| `tests/host_test.c` | Host tests for the logic (gcc, no SDK) |
| `application.fam` | uFBT manifest (appid `blue_scan`, v1.4) |
| `LICENSE` | MIT license |
| `.gitignore` | Keeps build artefacts (dist/, *.fap) out of git — the .fap goes on the Release |
| `blue_scan_10px.png` | App icon |
| `dist/blue_scan.fap` | Built app, APPCHK passed — NOT committed, upload as a Release asset |
