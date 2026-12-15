# Changelog

## 1.0.1 (maintenance candidate)

- Restrict local diagnostic commands to fixed system paths and bound their runtime and output.
- Reject obsolete CellInfo replies and remove stale cell subscriptions.
- Treat network names as plain text and neutralize control characters.
- Explicit native executable hardening.
- Enable Sailjail with an application diagnostic permission and use ConnMan for Wi-Fi DNS.

## 1.0.0

- Add a new Felis-style icon in four Sailfish launcher sizes.
- Add a localized About page with version, credits, project links and license.
- Add horizontal swipe navigation between the mobile and Wi-Fi tabs.
- Derive the application version from the RPM version and release.
- Include license and documentation in the RPM.
- Remove unused language manager code; retain system-language selection.
- Rename the package, executable and application resources to `harbour-felisradioinfo`; add RPM migration metadata for `harbour-radioinfo`.
- Keep diagnostic backend and existing Sailjail configuration unchanged.

## 0.1.8

Previous public release: see https://github.com/MiPal666/RadioInfo/releases/tag/v0.1.8.
