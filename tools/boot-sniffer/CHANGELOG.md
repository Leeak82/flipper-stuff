# Changelog

## 1.0.1 — 2026-11-29

Accuracy fixes, found by Reddit user u/rockyoudottxt and verified
against the IEEE/hostapd AKM tables and the WPS spec.

- **AKM 6 misclassified as enterprise (fixed):** RSN AKM 6 is
  PSK-SHA256, not 802.1X. An AKM-6-only AP was labeled `WPA2-ENT`
  and SAE + AKM 6 was labeled `WPA3-ENT`; they are now `WPA2` and
  `WPA2-WPA3`. The other AKM types are now mapped to their families
  per IEEE 802.11-2020 Table 9-151 (hostapd): 11–17, 22, 23
  enterprise; 2, 4, 6, 19, 20 PSK; 8, 9, 24, 25 SAE; 18 OWE.
  TDLS (7), AP-PEER-KEY (10) and PASN (21) stay unclassified.
- **WPS over-reported as exploitable (fixed):** any WPS IE in a
  beacon used to mean "WPS enabled" (exploitable). The firmware now
  parses the WPS State (0x1044) and AP Setup Locked (0x1057) TLVs:
  `wps` is 1 only when WPS is Configured and not locked. An AP that
  only advertises WPS reports a new 12th AP-line field `wps_adv`
  and gets a PROTECT BETTER note ("WPS advertised but locked or
  unconfigured") instead. The app still accepts 11-field lines from
  older firmware.
- New firmware-side host test (`firmware/tests/`) runs the real
  `parse_rsn_ie` / `parse_beacon_ies` against crafted RSN and WPS
  IEs (including a truncated-TLV no-crash case). The app host test
  covers the new findings and the 11/12-field parsing.

## 1.0.0 — 2026-11-26

First release.

- ESP32-S2 firmware + Flipper app: scan 2.4 GHz beacons, read PMF flags
  (MFPC/MFPR) from the RSN IE, sort APs into EXPLOITABLE and PROTECT
  BETTER with a plain-language fix beside each finding.
- Per-AP detail view with an explicit Deauth-immune YES/NO verdict.
- Detection only — never transmits, never associates.
- Builds clean (firmware: ESP-IDF v5.3; app: uFBT, APPCHK passed).
  Not yet tested on real hardware.
