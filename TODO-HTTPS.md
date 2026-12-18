# Native HTTPS integration with PlatformIO

Keep [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398) focused on TLS and the existing configuration pages. Use the current Arduino SDK for Classic and Pro, native ESP-IDF server APIs and the existing partition layout. Keep ESP-IDF 6 as a compatibility target. Defer HTML redesign and unrelated driver changes.

## Current scope

The legacy server remains the default. With `OBS_NATIVE_HTTPS`, Classic and Pro serve only PIN-protected `GET /about` and `GET /cert` on port 443 using [read-only identity selection](src/utils/httpsIdentityStore.cpp). A positive generation selects P-256. Zero blocks identity selection after retirement. RSA is eligible only when both the marker and all EC files are absent. Both passed the [AP reboot check](TESTING-HTTPS.md#first-integration-check). The [persistent probe](TESTING-HTTPS.md#persistent-https-probe) passed on both devices.

## Missing NVS activation

- [x] [Host regression tests](tests/https/test_identity_store.cpp) and [store guard](src/utils/httpsIdentityStore.cpp) for missing `obs_tls/generation`. Any file in either EC slot blocks RSA fallback, provisioning and overwrite. Empty and RSA-only stores retain their previous behavior.
- [x] [Pro serial probe](TESTING-HTTPS.md#spiffs-persistence-tests) passed all eight missing-marker cases and recovered the original P-256 fingerprint from matching SPIFFS and NVS images.

## Read-only listener integration

- [x] `createNativeHttpsServer` uses `loadHttpsIdentity` for RSA and P-256. Missing activation produces a serial and OLED error before listener startup.

## Certificate compatibility

Prioritize [browser compatibility](TESTING-HTTPS.md#browser-compatibility) over retaining the legacy fingerprint. Once writes are enabled, an upgrade may activate a new per-device P-256/SHA-256 certificate. Preserve legacy files for rollback. Show the new fingerprint for verification and explain how to update saved trust. Keep the new identity stable across normal reboots and network changes.

## Certificate validity

- [x] [UTC validity and renewal policy](TESTING-HTTPS.md#p-256-validity) with host tests beyond 2030. The native About page evaluates the P-256 dates on each request. The listener remains read-only.

## Identity retirement

- [x] [Retire both EC slots and RSA](TESTING-HTTPS.md#identity-retirement) before intentional deletion or factory reset. Test interrupted retirement and explicit recovery in fake storage. The store API is available without enabling configuration server writes.

## Recovery checks

- [x] [Retirement snapshots](TESTING-HTTPS.md#retirement-snapshots) passed on Classic and Pro, including recreated RSA, formatted SPIFFS and interrupted replacement. Physical power cuts are excluded from this migration.

## Provisioning probe

- [x] Generate P-256 after Wi-Fi startup using the active AP address and offline UTC policy. Classic and Pro verified both SANs, distinct keys, stable reboot fingerprints and preservation of existing credentials.

## Next commit — fingerprint comparison

- [ ] Show the active certificate SHA-256 fingerprint on the OLED before users establish trust. Preserve access to the PIN and network details. Compare the display with the TLS peer, About and `/cert` for RSA and P-256 on both devices.

## Finish the migration

- [ ] Complete the [recovery cases](TESTING-HTTPS.md#spiffs-persistence-tests) before enabling writes. Preserve `/key.der` and `/cert.der`. Generate P-256 after Wi-Fi starts with the actual AP address. Clear temporary keys and support OLED fingerprint comparison. Verify deletion, regeneration, factory reset and downgrade.
- [ ] Port remaining read-only pages, settings, SD operations, uploads and firmware updates in buildable commits. Preserve [access rules](TESTING-HTTPS.md#legacy-route-baseline), redirects and streaming. Give HTTP and HTTPS distinct control ports and synchronize shared device state.
- [ ] Switch defaults after parity. Remove the fork, polling, obsolete flags and old certificate task. Verify CI, CodeQL and the [release checklist](TESTING-HTTPS.md#hardware-release-checklist).
