# Native HTTPS migration with PlatformIO

Keep PlatformIO for builds, uploads, tests and releases. Use ESP-IDF for new HTTP and TLS code. Keep Arduino where drivers need it. Support Classic and Pro, including **ESP32-D0WDQ6 revision 1 without PSRAM**. Preserve the existing HTML until transport and access tests pass.

## Access the Classic test board

The revision 1 Classic is connected to the host at `/dev/ttyUSB0` through a Silicon Labs CP2102 USB-to-UART bridge. Check `/dev/serial/by-id/` if the device number changes. The host grants serial access to the `dialout` group. In a sandboxed Codex session the port may be absent from `/dev`. Run serial commands in a host terminal or request host access with `sandbox_permissions: "require_escalated"`.

```sh
ls -l /dev/ttyUSB0 /dev/serial/by-id/
pio device monitor --port /dev/ttyUSB0 --baud 115200
```

Reset the board and send uppercase `I` shortly after serial starts to enter OBS configuration mode. Close the monitor before running esptool. To identify the chip and flash size, use `python -m esptool --chip esp32 --port /dev/ttyUSB0 flash-id` with esptool 5.3.0. Follow the [application-only procedure](TESTING-HTTPS.md#application-only-hardware-acceptance) before writing to flash.

## Verified milestones

| Area | Evidence |
| --- | --- |
| Flash compatibility | [Four builds share the released layout](TESTING-HTTPS.md#verify-the-obs-flash-layout). Revision 1 passed application-only boot, restoration and updates via flashApp. |
| Classic baseline | [208 checks across three networks](TESTING-HTTPS.md#verified-classic-baseline), including certificate pinning and settings restore. |
| Pro baseline | [208 checks across three networks](TESTING-HTTPS.md#verified-pro-baseline), with 60 fresh TLS connections on the installed production SDK. |
| ESP-IDF 6.0.1 | [Native TLS handshakes](TESTING-HTTPS.md#revision-1-native-handshake-results) passed with generated P-256 and imported RSA identities held in RAM. |
| Production SDK | [Arduino ESP32 2.0.17](TESTING-HTTPS.md#production-arduino-sdk-probe) served both P-256 and legacy RSA on Classic revision 1. Use the existing SDK for the initial integration and remeasure heap in the full firmware. |

## Priority 1 — Restore CI compatibility before merging the upload target

- [x] Include the Arduino autostart override and revision 1 JSON report in commit `58ebed9`.
- [x] Verify [application-only uploads](TESTING-HTTPS.md#platformio-application-only-upload) on Classic and [multipart updater replacement](TESTING-HTTPS.md#revision-1-application-only-test-run) followed by a successful update via `flashApp`.
- [x] Fix the missing SConscript in [CI](.github/workflows/ci.yml) and [CodeQL](.github/workflows/codeql-analysis.yml). The root project loads the upload target through [an extra configuration file](tools/upload-app-only.ini). The source-only project created by `platformio ci` builds independently. All four environments expose `upload-app-only` in the full checkout.
- [x] Run both workflows’ PlatformIO build commands in separate clean build directories. All four environments build without a device or upload credentials. Partition checks passed, and the four local release ZIPs contained the expected images. The packaging check used local fixtures for the two downloaded license files.
- [x] Run six [offline upload checks](TESTING-HTTPS.md#offline-upload-checks) in `native-https`. Cover rejected preflight, writes limited to `ota_0` and protected-region verification before reset.
- [x] Keep both upload scripts, the PlatformIO configurations, tests, CI changes and documentation in one commit. Verify the build from clean source trees using cached toolchains and libraries.
- [x] Verify the push to [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398). On `e089280`, [`native-https` and `build`](https://github.com/openbikesensor/OpenBikeSensorFirmware/actions/runs/50250359309), [CodeQL for C++ and Actions](https://github.com/openbikesensor/OpenBikeSensorFirmware/actions/runs/50250359739) and SonarCloud passed.

## Priority 2 — Prepare production integration

- [ ] Start with [credential management](#credential-management) on the current production Arduino SDK. Keep the ESP-IDF 6 probe as a second test target. Verify both EC generation and legacy RSA import on both SDKs.
- [x] Run the [Pro baseline](TESTING-HTTPS.md#verified-pro-baseline) on trusted Wi-Fi, untrusted Wi-Fi and AP and save the JSON reports.
- [ ] Agree on memory and latency limits before replacing the server.

## Credential management

- [ ] Extract policy, storage and SDK-specific crypto from [utils/https.cpp](src/utils/https.cpp). Own buffers and return explicit errors. Keep Arduino, HTTP handlers, display and watchdog logic outside. Restrict fixture uploads to the test app.
- [ ] Bound SPIFFS reads of `/key.der` and `/cert.der`. Parse and match both, preserving usable RSA identities byte for byte. Distinguish missing, unreadable and invalid credentials.
- [ ] Generate a unique P-256 key after Wi-Fi starts. Use [PSA Crypto on IDF 6.x](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/migration-guides/release-6.x/6.0/security.html) and Mbed TLS X.509. Verify serialization and reload on the selected backend.
- [ ] Self-sign with SHA-256, a random positive serial, CA=false, digital signature usage and server authentication. Include DNS SAN `obs.local`, the configured AP IP as an IP SAN and only advertised names.
- [ ] Define UTC validity, clock skew, missing-time fallback, expiry and renewal. Test later clock correction. Remove the 2030 cutoff and date in the distinguished name.
- [ ] Stage writes, verify lengths and reload before switching pairs. Preserve the last valid pair across resets. Test firmware rollback before changing storage layout.
- [ ] Support explicit regeneration, public certificate export and OLED fingerprint comparison. Clear temporary key buffers and exclude private keys from diagnostics.
- [ ] Measure generation on revision 1 to decide whether to retain a worker task. Display failures and never silently enable HTTP on TLS failure.

## Connection and persistence tests

- [ ] Keep credential buffers alive until server shutdown. Verify the served leaf survives reboot and matches `/cert`.
- [ ] Exercise two clients, idle connections, reconnects and repeated start/stop. Tune stacks, sockets, timeouts and heap use on revision 1 before porting handlers.
- [ ] Add the [host and device tests](TESTING-HTTPS.md#every-pull-request) alongside each change.

## Integrate with the existing firmware

- [ ] Repeat the [Classic baseline](TESTING-HTTPS.md#verified-classic-baseline) in the full firmware on revision 1 without PSRAM. Compare both identities at the same CPU clock, network conditions and sample count. Record key generation, median TCP + TLS time, minimum internal heap, largest free block and task stack headroom under load. The [160 MHz Arduino probe](TESTING-HTTPS.md#production-arduino-sdk-probe) measured 2.600 s for EC and 2.806 s for RSA over five connections each. Investigate slower handshakes before setting release limits.
- [ ] Integrate native HTTPS into the PlatformIO `obs` and `obspro` environments using the framework configuration verified on hardware. Reproduce board defines, build number, embedded trust bundle, filesystem and [partition table](src/sd-partition-table.csv). Verify the existing updater and flashApp still work.
- [ ] Introduce thin request and response adapters for query parameters, forms, headers, authentication, streaming and error handling. Size the URI handler table for all routes.
- [ ] Register shared handlers on native HTTP and HTTPS according to the baseline access rules. Give each listener a distinct control port. Apply authentication before protected operations.
- [ ] Replace polling with native server tasks. Define ownership and synchronization for configuration, display, SD access and updates. Ensure slow clients cannot block unrelated device work.
- [ ] Port read-only pages first, then settings, SD operations, uploads and firmware updates. Preserve HTML and test each group against the baseline.
- [ ] Run the [hardware release checklist](TESTING-HTTPS.md#hardware-release-checklist). Remove the fork, obsolete build flags, old certificate task and server loop calls once parity is confirmed.

## Reduce Arduino dependencies incrementally

- [ ] Inventory remaining Arduino includes, libraries and runtime initialization. Track each dependency for Classic and Pro separately.
- [ ] Move Wi-Fi, AP mode, mDNS, timing, storage and update handling behind native interfaces one subsystem at a time. Test after each change.
- [ ] Isolate sensor, GPS, button and display drivers. Replace Arduino-specific drivers or provide native bus adapters. Verify measurements and timing on both boards.
- [ ] Once drivers are independent of Arduino, optionally move startup and task ownership to `app_main`. Disable Arduino autostart, remove remaining Arduino dependencies and build both variants without the component.
- [ ] Verify clean installation and upgrade from a released image on revision 1. Update PlatformIO release and CodeQL configurations only after artifact and recovery tests pass.

Track the HTML redesign separately after transport and access behavior are stable.
