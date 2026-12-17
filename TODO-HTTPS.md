# Native HTTPS and reduced Arduino dependencies with PlatformIO

Keep PlatformIO for builds, uploads, tests and releases. Use native ESP-IDF APIs for new TLS and HTTP code. Keep Arduino where existing drivers need it. Full removal is optional.

The minimum supported chip is **ESP32-D0WDQ6 (revision 1)**. Require a working configuration server on this chip without PSRAM. Keep both OBS Classic and OBS Pro builds working. Preserve the existing HTML through the server migration.

Section 0 passed on Classic revision 1. The PlatformIO integration probe linked against the production Arduino SDK, and the ESP-IDF 6.0 test app completed both handshakes on revision 1. Continue with credential persistence, connection tests and the missing Pro baseline. Add the corresponding [automated tests](TESTING-HTTPS.md) with each change.

## Next team handoff

1. **Run CI on the current checkpoint.** Open a draft pull request from `feature/https-refresh` targeting `main`. The [workflow](.github/workflows/ci.yml) runs on PR creation and subsequent pushes to the open PR. A feature-branch push alone does not trigger it. Check both `native-https` and `build`. Hardware acceptance remains a separate test.
2. **Confirm the production build path on hardware.** The [Arduino link probe](TESTING-HTTPS.md#production-arduino-sdk-probe) passed with Espressif32 6.9.0, and both production variants rebuilt. Verify the ESP-IDF 4.4 credential path on revision 1 before selecting the firmware integration target.
3. **Test persistence and connections on revision 1.** Both in-memory identities passed independent [native HTTPS handshakes](TESTING-HTTPS.md#revision-1-native-handshake-results). Use those measurements when testing concurrent connections, repeated restarts and credential persistence.

## 0. Fix flash partition compatibility first

**Accepted for application-only tests on compatible boards.** Follow the [backup, slot verification and restore procedure](TESTING-HTTPS.md#application-only-hardware-acceptance) on each device. Full uploads still write OTA metadata at `0xE000`. The [original factory-layout smoke test](TESTING-HTTPS.md#revision-1-serial-smoke-test) is historical.

### Build and upload checks

- [x] Use [src/sd-partition-table.csv](src/sd-partition-table.csv) as the single source for the isolated [PlatformIO project](tests/https/platformio.ini) and its direct ESP-IDF build. Keep the production layout unchanged. Configure the custom table in [sdkconfig.defaults](tests/https/sdkconfig.defaults) and check that generated settings agree with PlatformIO.
- [x] Rebuild both paths from clean configurations. Decode the generated tables and compare every entry with the CSV and both production variants. Verify the table at `0x8000`, all labels, types, subtypes, offsets, sizes and flags, and the 4 MiB flash boundary.
- [x] Add a [CI check](.github/workflows/ci.yml) that fails on a missing or different partition, overlapping regions or oversized images. Check the bootloader fits before the table and the test app fits `app` / `ota_0` at `0x10000` (size `0x380000`). Include a negative test using the factory layout.
- [x] Inspect the actual flash commands and image offsets before uploading. Document an [application-only test path](TESTING-HTTPS.md#application-only-hardware-acceptance) for an existing compatible bootloader with `ota_0` selected. Exclude full erase, OTA initialization writes and writes to NVS, `flashApp` or SPIFFS. Stop if the installed layout or active slot differs.

### Hardware acceptance

- [x] On a recoverable ESP32-D0WDQ6 revision 1 without PSRAM, start from working OBS firmware with disposable settings and a legacy certificate. Save and verify a private flash backup, record the selected slot and hash the data partitions and `flashApp`.
- [x] Boot the **PlatformIO-built** test app from `ota_0` with the existing bootloader. Verify the running partition and compare protected regions before restoring OBS. Investigate any unexpected changes.
- [x] Restore the original app without restoring the data partitions. Verify settings, TLS fingerprint, normal boot and the updater via `flashApp`. Record results and exact commands in [TESTING-HTTPS.md](TESTING-HTTPS.md) before resuming on-device TLS work.
  - Hardware acceptance passed through the [firmware URL updater after the wiring change](TESTING-HTTPS.md#retry-after-the-wiring-change). The [multipart upload stack fix](TESTING-HTTPS.md#multipart-firmware-upload-stack-fix) also passed through `flashApp`.

### Follow-up checks

- [x] Add a compatibility test independent of the current production CSV in [the partition checker](tools/check_obs_partitions.py). Compare all five decoded entries against the [released OBS layout](TESTING-HTTPS.md#legacy-build-baseline), including names, types, subtypes, offsets, sizes and flags. Keep the CSV as the only build input.
- [x] Add CI cases with both the input CSV and generated binary changed together. Local runs rejected a missing `flashApp`, moved NVS or OTA metadata, resized SPIFFS, a changed encryption flag, an oversized app or bootloader and the factory layout.
- [ ] Add an explicit PlatformIO application-only upload target with the documented preflight checks. Verify that only `ota_0` is written and that an incompatible table or slot stops the operation before writing.
- [x] Resolve the [PlatformIO revision header mismatch](TESTING-HTTPS.md#standalone-esp-idf-build). Require v1.0 in both native image headers.
- [ ] Exercise the multipart `/updateFlash` route on a recoverable board with a known-good updater image. Verify normal boot and a subsequent update through `flashApp`. The successful `/updatesd` run exercised a different handler.

## 1. Establish the baseline

- [x] Build the existing firmware with `pio run -e obs -e obspro`. Record the resolved Arduino core, ESP-IDF, HTTPS fork commit, binary sizes and partition layout in the [build baseline](TESTING-HTTPS.md#legacy-build-baseline).
- [x] Record cold and warm boots, fresh TCP + TLS connections and a configuration upload on [revision 1](TESTING-HTTPS.md#revision-1-hardware-baseline).
- [x] Verify the installed firmware commit and PSRAM status before treating the measurements as release limits. The [current Classic baseline](TESTING-HTTPS.md#verified-classic-baseline) identifies the image and records the on-device PSRAM probe.
- [x] Capture the routes, methods, authentication, redirects and status codes from [configServer.cpp](src/configServer.cpp). Cover trusted and untrusted networks, AP mode, certificate download and the explicit HTTP opt-in in the [route baseline](TESTING-HTTPS.md#legacy-route-baseline).
- [ ] Run the [baseline client](TESTING-HTTPS.md#run-the-configuration-server-baseline) on both variants and retain the JSON from trusted Wi-Fi, untrusted Wi-Fi and AP mode.
  - The [verified Classic baseline](TESTING-HTTPS.md#verified-classic-baseline) passed all three modes and retained their JSON reports. OBS Pro coverage remains open.
- [x] Generate disposable legacy RSA credentials and confirm PKCS#1 DER, the matching certificate and its X.509 fields on revision 1.
- [x] Create a [reproducible upgrade fixture](TESTING-HTTPS.md#generate-a-legacy-upgrade-fixture) with the observed legacy format. The temporary device keys were discarded.
- [ ] Agree on memory and latency limits from these measurements before replacing the server. Classic results are available. Pro data and agreement on thresholds remain pending.

## 2. Test native ESP-IDF within PlatformIO

- [x] Create and build the [isolated ESP-IDF test app](TESTING-HTTPS.md#standalone-esp-idf-build) under `tests/https/` using both `pio run -d tests/https -e https-idf` and `idf.py`.
- [x] Pin Espressif32 7.0.1 and ESP-IDF v6.0.1. Select the [minimum chip revision](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32/api-reference/kconfig-reference.html#config-esp32-rev-min) in versioned sdkconfig defaults and inspect the bootloader and application headers from both build paths.
- [x] Boot the standalone app on an ESP32-D0WDQ6 revision 1 with PSRAM disabled and record the [serial smoke-test log](TESTING-HTTPS.md#revision-1-serial-smoke-test).
- [x] Verify ESP-IDF 6.0.1's HTTPS server, X.509 writer, EC P-256, SHA-256, key serialization and legacy RSA support. Record the required configuration in the repository.
- [ ] Check whether the existing PlatformIO Arduino build exposes all required native APIs and configuration. If needed, test a PlatformIO-compatible [Arduino as an ESP-IDF component](https://docs.espressif.com/projects/arduino-esp32/en/latest/esp-idf_component.html) version for the full firmware. Verify the chosen crypto API in both PlatformIO projects. Prefer one IDF version across both builds.
  - The [production Arduino SDK probe](TESTING-HTTPS.md#production-arduino-sdk-probe) compiled and linked the HTTPS server and Mbed TLS credential operations. Runtime RSA import and HTTPS verification remain open.
- [x] Add the native test build to CI alongside the existing PlatformIO jobs. Keep the current release process intact.

## 3. Replace on-device key generation first

- [ ] Extract certificate policy, storage and crypto from [utils/https.cpp](src/utils/https.cpp). Give the native component ownership of its buffers and explicit error returns. Keep Arduino, HTTP handlers, display and watchdog handling outside it.
- [ ] Load existing SPIFFS `/key.der` and `/cert.der` with bounded reads. Parse both, verify the key pair and preserve usable RSA identities byte for byte. Distinguish missing credentials from storage errors and invalid data.
- [ ] Generate a unique ECDSA P-256 key after Wi-Fi starts. Use [PSA Crypto on IDF 6.x](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/migration-guides/release-6.x/6.0/security.html) and the Mbed TLS X.509 writer. Verify that serialized keys round-trip through the selected server backend.
- [ ] Self-sign with SHA-256, a random positive nonzero serial, CA=false, digital signature usage and server authentication. Include DNS SAN `obs.local` and the configured AP IP as an IP SAN. Add other names only when the device advertises them.
- [ ] Define UTC validity, clock skew, missing-time fallback, expiry and renewal behavior. Test first boot without GPS or network time and later clock correction. Remove the fixed 2030 cutoff and date in the distinguished name.
- [ ] Stage writes, verify exact lengths and reload the pair before switching generations. Keep the last valid pair recoverable across power loss. Test rollback to the old firmware before changing the storage layout.
- [ ] Provide explicit regeneration, certificate-only export and a SHA-256 fingerprint for comparison on the OLED. Never expose private keys in diagnostics. Clear temporary key buffers after use.
- [ ] Measure generation on revision 1. Decide whether a worker task is still needed. Propagate failures to the display and never silently enable HTTP on TLS failure.

## 4. Prove native HTTPS on the device

- [x] Start [esp_https_server](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/protocols/esp_https_server.html) in the test application with the generated identity, a small GET handler and `/cert`. Keep credential buffers alive until shutdown.
- [x] Verify a real client handshake with both generated EC and imported RSA credentials. Check that each served leaf matches the download.
- [ ] Confirm the same leaf is served after reboot once persistent credentials are integrated.
- [ ] Exercise two clients, idle connections, reconnects and repeated start/stop. Tune stack, sockets, timeouts and heap use on revision 1 before porting handlers.

## 5. Integrate with the existing firmware

- [ ] Integrate native HTTPS into the PlatformIO `obs` and `obspro` environments using the framework configuration verified in step 2. Reproduce board defines, build number, embedded trust bundle, filesystem and [partition table](src/sd-partition-table.csv). Verify the existing updater and flashApp still work.
- [ ] Introduce thin request and response adapters for query parameters, forms, headers, authentication, streaming and error handling. Size the URI handler table for all routes.
- [ ] Register shared handlers on native HTTP and HTTPS according to the baseline access rules. Give each listener a distinct control port. Apply authentication before protected operations.
- [ ] Replace polling with native server tasks. Define ownership and synchronization for configuration, display, SD access and updates. Ensure slow clients cannot block unrelated device work.
- [ ] Port read-only pages first, then settings, SD operations, uploads and firmware updates. Preserve HTML and test each group against the baseline.
- [ ] Run the hardware release checklist. Remove the fork, obsolete build flags, old certificate task and server loop calls once parity is confirmed.

## 6. Reduce Arduino dependencies incrementally

- [ ] Inventory remaining Arduino includes, libraries and runtime initialization. Track each dependency for Classic and Pro separately.
- [ ] Move Wi-Fi, AP mode, mDNS, timing, storage and update handling behind native interfaces one subsystem at a time. Test after each change.
- [ ] Isolate sensor, GPS, button and display drivers. Replace Arduino-specific drivers or provide native bus adapters. Verify measurements and timing on both boards.
- [ ] Optional, if all drivers are independent of Arduino, move startup and task ownership to `app_main`. Disable Arduino autostart, remove remaining Arduino dependencies and build both variants without the component.
- [ ] Verify clean installation and upgrade from a released image on revision 1. Update PlatformIO release and CodeQL configurations only after artifact and recovery tests pass.

Track the HTML redesign separately after transport and access behavior are stable.
