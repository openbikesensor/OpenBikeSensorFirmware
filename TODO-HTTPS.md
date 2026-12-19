# Native HTTPS integration with PlatformIO

Keep [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398) focused on TLS and the existing configuration pages. Use the current Arduino SDK for Classic and Pro, native ESP-IDF server APIs and the existing partition layout. Keep ESP-IDF 6 as a compatibility target. Defer HTML redesign and unrelated driver changes.

## Current scope

Classic and Pro use the native ESP-IDF listeners by default. Build both with `pio run -e obs -e obspro`. The [test guide](TESTING-HTTPS.md#integrated-server) covers the hardware runs, remaining release checks and recovery. No physical power interruptions are part of this migration.

## Resume after the interrupted Classic update on 2026-12-19

**Check the Classic before another update.** Both multipart uploads were acknowledged at 08:12 CET. The last observed log ended before confirmation of the application reboot. The temporary host directory with the flash snapshots and logs was gone when work resumed. The Pro had already passed a full 4 MiB comparison and normal boot.

- [ ] Identify the Classic again. Four USB serial ports were present after the interruption. Preserve the current flash and SD contents in private, persistent storage before changing anything. Check the running application, helper, OTA selection and whether disposable Wi-Fi, PIN and TLS settings remain. Verify the original NVS and SPIFFS against a matching device backup if available.
- [ ] Recover the original Classic SD file. It was moved from `/sdflash/app.bin` to `/ob7da30.tmp` and verified there byte for byte before the upload. It is 2,494,992 bytes with SHA-256 `f00775a186e838a20368e133bb18b0d5172b5c0dd83ed948af95b5268ab5ca3b`. Preserve any existing target separately. Restore the verified original to its old path once the board boots from `ota_0`, then verify it again.
- [ ] Complete the [update and browser checks](TESTING-HTTPS.md#hardware-release-checklist). Keep both update paths open until boot selection, both installed images, configuration and TLS identity have been verified.

## Missing NVS activation

- [x] [Host regression tests](tests/https/test_identity_store.cpp) and [store guard](src/utils/httpsIdentityStore.cpp) for missing `obs_tls/generation`. Any file in either EC slot blocks RSA fallback, provisioning and overwrite. With no marker or EC files, a valid RSA pair is reused and an empty store gets a P-256 pair.
- [x] [Classic firmware and Pro serial probe](TESTING-HTTPS.md#spiffs-persistence-tests) passed all eight missing-marker cases and recovered the original P-256 fingerprint from matching SPIFFS and NVS images.

## Identity selection

- [x] `createNativeHttpsServer` uses `loadHttpsIdentity` for RSA and P-256. Missing activation produces a serial and OLED error before listener startup.

## Certificate compatibility

A valid legacy RSA pair stays active until explicit renewal. An empty store receives a unique P-256/SHA-256 certificate. Renewal in Security preserves the legacy files for rollback. Intentional deletion and factory reset retire every stored pair. Compare the full OLED fingerprint with the TLS peer before replacing saved trust. See [browser compatibility](TESTING-HTTPS.md#browser-compatibility).

## Certificate validity

- [x] [UTC validity and renewal policy](TESTING-HTTPS.md#p-256-validity) with host tests beyond 2030. The native About page evaluates the P-256 dates on each request. Renewal requires an explicit request.

## Identity retirement

- [x] [Retire both EC slots and RSA](TESTING-HTTPS.md#identity-retirement) before intentional deletion or factory reset. Test interrupted retirement and explicit recovery in fake storage. The store API is available without enabling configuration server writes.

## Recovery checks

- [x] [Retirement snapshots](TESTING-HTTPS.md#retirement-snapshots) passed on Classic and Pro, including recreated RSA, formatted SPIFFS and interrupted replacement. Physical power cuts are excluded from this migration.

## Provisioning probe

- [x] Generate P-256 after Wi-Fi startup using the active AP address and offline UTC policy. Classic and Pro verified both SANs, distinct keys, stable reboot fingerprints and preservation of existing credentials.

## Configuration server

- [x] Display the active SHA-256 fingerprint on startup and on a short tap. The four lines sent to the OLED matched the TLS peer, About and `/cert` for RSA and P-256 on both devices. A PIN challenge restores the login display.
- [x] Integrate the [identity store](src/utils/httpsIdentityStore.cpp), generate after Wi-Fi startup, clear temporary keys and verify renewal, deletion, factory reset and downgrade. See the [recovery matrix](TESTING-HTTPS.md#spiffs-persistence-tests).
- [x] Port all 30 configuration routes, including settings, SD, portal upload and firmware updates. Preserve [access rules](TESTING-HTTPS.md#legacy-route-baseline), redirects and streaming. Use separate control ports, serialize shared device access and stop listeners outside the state lock.
- [x] Make native HTTP and HTTPS the defaults and remove the fork, polling, obsolete flags and old certificate task.
- [x] Run the local [CI](.github/workflows/ci.yml) builds, host tests, partition checks, offline upload tests and CodeQL suites for Actions and C++. Check the integrated server with two clients before and after SD operations.
- [ ] Finish the [hardware release checks](TESTING-HTTPS.md#hardware-release-checklist) for updates, physical inspection and browsers.
