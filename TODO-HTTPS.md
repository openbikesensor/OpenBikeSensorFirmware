# Native HTTPS integration with PlatformIO

Keep [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398) focused on TLS and the existing configuration pages. Use the current Arduino SDK for Classic and Pro, native ESP-IDF server APIs and the existing partition layout. Keep ESP-IDF 6 as a compatibility target. Defer HTML redesign and unrelated driver changes.

## Current scope

The legacy server remains the default. With `OBS_NATIVE_HTTPS`, Classic and Pro serve only PIN-protected `GET /about` and `GET /cert` on port 443 using the existing RSA files read-only. Both passed the [AP reboot check](TESTING-HTTPS.md#first-integration-check). P-256 persistence has been demonstrated on the [Pro probe](TESTING-HTTPS.md#persistent-https-probe).

## Next commit — handle missing NVS activation

- [ ] Add regression cases in [test_identity_store.cpp](tests/https/test_identity_store.cpp), then fix [httpsIdentityStore.cpp](src/utils/httpsIdentityStore.cpp). If `obs_tls/generation` is missing and either EC slot contains any file, report an explicit error. Never fall back to RSA, provision or overwrite files automatically. Keep RSA-only and empty-store behavior intact.
- [ ] Run the [host tests and recovery cases](TESTING-HTTPS.md#spiffs-persistence-tests) on disposable data before enabling writes in the configuration server.

## Finish the migration

- [ ] Connect the store to the listener. Preserve `/key.der` and `/cert.der`. Generate P-256 after Wi-Fi starts with the actual AP address. Define UTC validity, missing time, clock correction and renewal. Clear temporary keys and support OLED fingerprint comparison. Verify deletion, regeneration, factory reset and downgrade.
- [ ] Port remaining read-only pages, settings, SD operations, uploads and firmware updates in buildable commits. Preserve [access rules](TESTING-HTTPS.md#legacy-route-baseline), redirects and streaming. Give HTTP and HTTPS distinct control ports and synchronize shared device state.
- [ ] Switch defaults after parity. Remove the fork, polling, obsolete flags and old certificate task. Verify CI, CodeQL and the [release checklist](TESTING-HTTPS.md#hardware-release-checklist).
