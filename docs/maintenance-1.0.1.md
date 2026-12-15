# FelisRadioInfo 1.0.1 maintenance (2026-12-15)

Baseline: v1.0.0, 36a9e149. Candidate branch: maintenance/1.0.1.
This is not a release approval. Native build, RPM and device regression must pass before publishing.

| ID | Evidence / action | Remaining verification |
| --- | --- | --- |
| RINFO-01 | README documents Sailjail blocking local tools. ConnMan can supply basic connection state but not all driver diagnostics (NSS, PHY rates, current channel width, cached BSS). Version 1.0.0 ran in a test sandbox with all previously available fields except DNS. Candidate enables normal Sailjail launch with Internet and an application-owned diagnostic permission (iw, ip, wpa_cli); DNS uses ConnMan first. No privileged service or global profile edits. | Verify actual device permissions and compare every field. |
| RINFO-02 | Removed PATH lookup; fixed system paths and tool allowlist; interface-name validation; process deadline 5s, stdout cap 2 MiB, stderr cap 16 KiB, explicit exit-status validation; shared refresh state released with callbacks. | Host Qt tests, SDK build, Wi-Fi disconnected/connected, optional tools missing. Qt's internal pipe buffers are transient and are not a strict whole-process memory cap. |
| RINFO-03 | Modem generation and cell revision checks; signal object-path guards; unsubscribe removed cells; clear old serving cell metrics. | Repeated SIM switching, cell change, no SIM, modem unavailable, live updates. |
| RINFO-04 | Explicit plain-text labels for operator/SSID and cover/status; neutralize control/format chars in names. | Check appearance, SIM menu, markup-like SSID displayed literally. |
| RINFO-05 | Host tests and device checklist prepared. | Final host QtTest: 10 passed, 0 failed on Qt 5.15.19; final SDK build, clean install, rollback and upgrade passed. See evidence and limitations below. |

## Candidate build evidence
The 965ca6f candidate built for aarch64; PIE, Full RELRO, NOW and NX verified. The SDK appended a weaker stack-protector flag after the project flag, so the release flags have been adjusted and must be checked again. FORTIFY_SOURCE=2 was present in SDK flags; actual fortified calls are not confirmed. RPM unsigned. Required iw and iproute packages identified on device; optional tools remain optional. Baseline screenshots captured locally; do not commit network identifiers.

## Host tests
Run `sh tests/run_maintenance_host.sh` with Qt 5 development headers, QtTest, qmake and make. The tests exercise the actual process wrapper, interface validation, and external-text normalization. They do not simulate the modem or Silica.

## Device checklist
1. Save original RPM and note installed version; record all mobile and Wi-Fi fields in 1.0.0 before update (avoid publishing identifiers).
2. Build cleanly with `sfdk -c target=SailfishOS-5.1.0.11-aarch64 -c no-fix-version build`; verify RPM version, contents, dependencies, license, checksum and PIE/RELRO/NOW/NX/stack protector. Preserve original package for rollback.
3. Install candidate; verify refresh completes, both tabs/scrolling, About/version, cover, CZ/EN.
4. Switch SIMs repeatedly (where two available); wait for refresh and compare operator, MCC/MNC, LTE/NR/anchor, signal values, IMS, mobile addresses. Verify cell handover updates and no data from the previous SIM.
5. Wi-Fi: connected, disconnected, reconnect; compare SSID/BSSID, band, frequency, channel and width, RSSI, RX/TX rates, NSS, addresses, gateways, DNS. No invented values.
6. Verify no hang after optional commands fail or Wi-Fi is disabled. Compare app behavior after reopening. Check local process paths and installed dependencies; no root or privileged service.
7. Rollback by reinstalling the verified original RPM if any regression. Do not merge main or publish before approval.

## Sailjail candidate validation
The experimental 1.0.0 Firejail process and D-Bus proxy were observed; only Wi-Fi DNS regressed. The resolver executable was not available inside the test sandbox. ConnMan GetServices returned the same DNS as the host resolver for the connected Wi-Fi interface (no personal identifiers recorded here). The candidate uses the read-only GetServices call with a 5s timeout and filters by type, active state and interface; ambiguous services are rejected. Test the final RPM with no temporary desktop override or test permission, verify the package owns its permission and normal icon launch works, inspect Firejail process, and check DNS, About links, reconnect and rollback. Internet permits more than strictly local diagnostics; narrowing it requires separate device evidence. Do not copy test grants or use privileged installation scripts.

## Final QA evidence (2026-12-15)

Tested source revision: `e22c432b6e1c13bd3fe9e98b6a5b9ed1c31680b3`.
Target: SailfishOS-5.1.0.11-aarch64. Artifact: `harbour-felisradioinfo-1.0.1-1.aarch64.rpm`.
SHA-256: `4b3f65749377657378908d204ddfdceaaf50745799ebb76bd52106a14dd76f84`.

- Host tests: 10 passed, 0 failed, 0 skipped, 0 blacklisted, 5218 ms; Qt 5.15.19. DNS selection, external text, interface names, normal/error exits, timeout and output limits covered. Existing Qt split deprecation warning retained for compatibility.
- SDK build and RPM digest check passed. Required dependencies include iw, iproute, sailjail, sailjail-permissions and Qt5Network.
- Final ELF: DYN/PIE, GNU_RELRO plus BIND_NOW, non-executable GNU_STACK (RW), and imported __stack_chk_fail. C++ flags include -fstack-protector-strong without a later weaker flag. FORTIFY_SOURCE=2 enabled at compile time; fortified calls not demonstrated. Absolute RPATH under /usr/share/harbour-felisradioinfo/lib. RPM signature not independently checked for final candidate.
- Device: clean installation and normal launcher startup, LTE/IMS and mobile addresses, Wi-Fi diagnostics including ConnMan DNS, disconnected state clearing DNS, rollback and subsequent upgrade reported successful. Before/after screenshots showed no loss of previously available diagnostic values. Actual Firejail listing after upgrade contained Internet, FelisRadioInfoDiagnostics and Base profiles; package ownership of the diagnostic permission verified. Rollback removed the permission and temporary override was absent; original desktop setting restored.
- Baseline rollback RPM SHA-256: `d23b694cefa3c983e2954b70bb544decaefecc92d4d34e0ef404f2769847b9f2`.

### Limitations and release gate
Dual-SIM switching, 5G SA/NSA, modem restart/handover, a malicious SSID fixture, and optional-tool absence were not independently demonstrated on the final device build. No exhaustive dependency CVE clearance is claimed. Internet permission is broader than required for strictly local diagnostics; no resolver-specific grant or global profile edits shipped. Custom Sailjail permissions may affect Harbour eligibility. The tested artifact is ready for maintainer release review with these limitations; do not merge main, tag or publish without explicit approval. This QA documentation does not modify the tested source or artifact.
