# FelisRadioInfo 1.0.1 maintenance (2026-12-15)

Baseline: v1.0.0, 36a9e149. Candidate branch: maintenance/1.0.1.
This is not a release approval. Native build, RPM and device regression must pass before publishing.

| ID | Evidence / action | Remaining verification |
| --- | --- | --- |
| RINFO-01 | README documents Sailjail blocking local tools. ConnMan can supply basic connection state but not all driver diagnostics (NSS, PHY rates, current channel width, cached BSS). Retain the existing desktop setting until an equivalent native backend and effective sandbox policy are demonstrated. No privileged service or system policy change. | Verify actual device permissions and compare every field. |
| RINFO-02 | Removed PATH lookup; fixed system paths and tool allowlist; interface-name validation; process deadline 5s, stdout cap 2 MiB, stderr cap 16 KiB, explicit exit-status validation; shared refresh state released with callbacks. | Host Qt tests, SDK build, Wi-Fi disconnected/connected, optional tools missing. Qt's internal pipe buffers are transient and are not a strict whole-process memory cap. |
| RINFO-03 | Modem generation and cell revision checks; signal object-path guards; unsubscribe removed cells; clear old serving cell metrics. | Repeated SIM switching, cell change, no SIM, modem unavailable, live updates. |
| RINFO-04 | Explicit plain-text labels for operator/SSID and cover/status; neutralize control/format chars in names. | Check appearance, SIM menu, markup-like SSID displayed literally. |
| RINFO-05 | Host tests and device checklist prepared. | Host QtTest: 9 passed, 0 failed on Qt 5.15.19; SDK candidate built. Device tests pending. |

## Candidate build evidence
The 965ca6f candidate built for aarch64; PIE, Full RELRO, NOW and NX verified. The SDK appended a weaker stack-protector flag after the project flag, so the release flags have been adjusted and must be checked again. FORTIFY_SOURCE=2 was present in SDK flags; actual fortified calls are not confirmed. RPM unsigned. Required iw and iproute packages identified on device; optional tools remain optional. Baseline screenshots captured locally; do not commit network identifiers.

## Host tests
Run `sh tests/run_maintenance_host.sh` with Qt 5 development headers, QtTest, qmake and make. The tests exercise the actual process wrapper, interface validation, and external-text normalization. They do not simulate the modem or Silica.

## Device checklist
1. Save original RPM and note installed version; record all mobile and Wi-Fi fields in 1.0.0 before update (avoid publishing identifiers).
2. Build cleanly with `sfdk -c no-fix-version build`; verify RPM version, contents, dependencies, license, checksum and PIE/RELRO/NOW/NX/stack protector. Preserve original package for rollback.
3. Install candidate; verify refresh completes, both tabs/scrolling, About/version, cover, CZ/EN.
4. Switch SIMs repeatedly (where two available); wait for refresh and compare operator, MCC/MNC, LTE/NR/anchor, signal values, IMS, mobile addresses. Verify cell handover updates and no data from the previous SIM.
5. Wi-Fi: connected, disconnected, reconnect; compare SSID/BSSID, band, frequency, channel and width, RSSI, RX/TX rates, NSS, addresses, gateways, DNS. No invented values.
6. Verify no hang after optional commands fail or Wi-Fi is disabled. Compare app behavior after reopening. Check local process paths and installed dependencies; no root or privileged service.
7. Rollback by reinstalling the verified original RPM if any regression. Do not merge main or publish before approval.
