# Native HTTPS integration with PlatformIO

Keep [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398) focused on TLS and the existing configuration pages. Use the current Arduino SDK for Classic and Pro, native ESP-IDF server APIs and the existing partition layout. Keep ESP-IDF 6 as a compatibility target. Defer HTML redesign and unrelated driver changes.

## Current scope

The legacy server remains the default. With `OBS_NATIVE_HTTPS`, Classic and Pro serve only PIN-protected `GET /about` and `GET /cert` on port 443 using [read-only identity selection](src/utils/httpsIdentityStore.cpp). A committed generation selects P-256. RSA is eligible only when both the marker and all EC files are absent. Both passed the [AP reboot check](TESTING-HTTPS.md#first-integration-check). P-256 persistence has been demonstrated on the [Pro probe](TESTING-HTTPS.md#persistent-https-probe).

## Missing NVS activation

- [x] [Host regression tests](tests/https/test_identity_store.cpp) and [store guard](src/utils/httpsIdentityStore.cpp) for missing `obs_tls/generation`. Any file in either EC slot blocks RSA fallback, provisioning and overwrite. Empty and RSA-only stores retain their previous behavior.
- [x] [Pro serial probe](TESTING-HTTPS.md#spiffs-persistence-tests) passed all eight missing-marker cases and recovered the original P-256 fingerprint from matching SPIFFS and NVS images.

## Read-only listener integration

- [x] `createNativeHttpsServer` uses `loadHttpsIdentity` for RSA and P-256. Missing activation produces a serial and OLED error before listener startup.

## Next commit — certificate validity

- [ ] Define the UTC validity and renewal policy for P-256, including unavailable time at first boot and later clock corrections. Cover boundary dates beyond 2030 in host tests. Keep the listener read-only until the recovery checks pass.

## Finish the migration

- [ ] Complete the [recovery cases](TESTING-HTTPS.md#spiffs-persistence-tests) before enabling writes. Preserve `/key.der` and `/cert.der`. Generate P-256 after Wi-Fi starts with the actual AP address. Clear temporary keys and support OLED fingerprint comparison. Verify deletion, regeneration, factory reset and downgrade.
- [ ] Port remaining read-only pages, settings, SD operations, uploads and firmware updates in buildable commits. Preserve [access rules](TESTING-HTTPS.md#legacy-route-baseline), redirects and streaming. Give HTTP and HTTPS distinct control ports and synchronize shared device state.
- [ ] Switch defaults after parity. Remove the fork, polling, obsolete flags and old certificate task. Verify CI, CodeQL and the [release checklist](TESTING-HTTPS.md#hardware-release-checklist).
