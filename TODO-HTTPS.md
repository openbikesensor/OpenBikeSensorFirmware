# Native HTTPS migration with PlatformIO

Keep PlatformIO for builds, uploads, tests and releases. Use ESP-IDF for new HTTP and TLS code. Keep Arduino where drivers need it. Support Classic and Pro, including **ESP32-D0WDQ6 revision 1 without PSRAM**. Preserve the existing HTML until transport and access tests pass.

## Scope and commit order

Keep the TLS migration in [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398). Use separate, buildable commits for credential handling, SPIFFS persistence, server integration and route migration. Include tests with each change. Keep the HTML redesign and unrelated driver changes outside this PR.

## Verified milestones

| Area | Evidence |
| --- | --- |
| Flash compatibility | [Four builds share the released layout](TESTING-HTTPS.md#verify-the-obs-flash-layout). Revision 1 passed application-only boot, restoration and updates via flashApp. |
| Classic baseline | [208 checks across three networks](TESTING-HTTPS.md#verified-classic-baseline), including certificate pinning and settings restore. |
| Pro baseline | [208 checks across three networks](TESTING-HTTPS.md#verified-pro-baseline), with 60 fresh TLS connections on the installed production SDK. |
| ESP-IDF 6.0.1 | [Native TLS handshakes](TESTING-HTTPS.md#revision-1-native-handshake-results) passed with generated P-256 and imported RSA identities held in RAM. |
| Production SDK | [Arduino ESP32 2.0.17](TESTING-HTTPS.md#production-arduino-sdk-probe) served both P-256 and legacy RSA on Classic revision 1. Use the existing SDK for the initial integration and remeasure heap in the full firmware. |
| Shared credentials | [Both SDKs on Classic revision 1](TESTING-HTTPS.md#shared-credential-backend-on-classic) generated and reloaded a P-256 identity, rejected invalid imports and served the original legacy RSA fixture. |

## Next steps

- [x] Verify the [shared credential backend](src/utils/httpsCredentials.c) on both SDKs with the [RAM probes](TESTING-HTTPS.md#shared-credential-backend-on-classic). Both PlatformIO probe builds and the Classic and Pro firmware builds pass.
- [ ] Agree on memory and latency limits for Classic and Pro before replacing the server. Repeat the [160 MHz comparison](TESTING-HTTPS.md#shared-credential-backend-on-classic) with the full configuration server workload.

## Credential management

- [x] Add a shared SDK crypto backend with caller-owned DER buffers, explicit errors and key zeroization. The [backend](src/utils/httpsCredentials.c) is used by both probes. Fixture uploads are implemented in the probe.
- [ ] Move credential policy and SPIFFS storage out of [utils/https.cpp](src/utils/https.cpp) and connect them to the shared backend. Keep Arduino, HTTP handlers, display and watchdog logic outside the credential code.
- [ ] Generate a unique P-256 key after Wi-Fi starts. Use [PSA Crypto on IDF 6.x](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/migration-guides/release-6.x/6.0/security.html) and Mbed TLS X.509. Verify serialization and reload on the selected backend.
- [ ] Self-sign with SHA-256, a random positive serial, CA=false, digital signature usage and server authentication. Include DNS SAN `obs.local`, the configured AP IP as an IP SAN and only advertised names.
- [ ] Define UTC validity, clock skew, missing-time fallback, expiry and renewal. Test later clock correction. Remove the 2030 cutoff and date in the distinguished name.
- [ ] Support explicit regeneration, public certificate export and OLED fingerprint comparison. Clear temporary key buffers and exclude private keys from diagnostics.
- [ ] Measure generation on revision 1 to decide whether to retain a worker task. Display failures and never silently enable HTTP on TLS failure.

## SPIFFS persistence and rollback

Use the existing SPIFFS partition for certificates and private keys. The legacy server calls `SSL_CTX_use_RSAPrivateKey_ASN1` for `/key.der`. Reserve `/key.der` and `/cert.der` for legacy RSA. Store new P-256 pairs as DER in separate files. Keep the [partition layout](src/sd-partition-table.csv) unchanged.

- [ ] On upgrade, reuse a valid legacy pair byte for byte. Generate EC on first provision or explicit regeneration. Prefer a committed EC pair on subsequent boots, including after a downgrade created an RSA pair.
- [ ] Bound reads and verify that each key matches its certificate. Distinguish absent credentials from incomplete, invalid or unreadable data. Review `SPIFFS.begin(true)` in [startup](src/OpenBikeSensorFirmware.cpp) so a transient mount failure cannot erase credentials or settings.
- [ ] Stage and reload both files before committing a generation. Recover the previous complete pair after interruption. Never mix generations or silently replace a valid identity on I/O failure.
- [ ] Update existence, deletion, regeneration and export together. Ensure a retired key cannot become active again after a reset or downgrade. Document fingerprint changes and run the [rollback tests](TESTING-HTTPS.md#spiffs-persistence-tests).

## Connection tests

- [ ] Keep credential buffers alive until server shutdown. Verify the served leaf survives reboot and matches `/cert`.
- [ ] Exercise two clients, idle connections, reconnects and repeated start/stop. Tune stacks, sockets, timeouts and heap use on revision 1 before porting handlers.
- [ ] Add the [host and device tests](TESTING-HTTPS.md#every-pull-request) alongside each change.

## Integrate with the existing firmware

- [ ] Integrate native HTTPS into the PlatformIO `obs` and `obspro` environments using the framework configuration verified on hardware. Reproduce board defines, build number, embedded trust bundle, filesystem and [partition table](src/sd-partition-table.csv). Verify the existing updater and flashApp still work.
- [ ] Introduce thin request and response adapters for query parameters, forms, headers, authentication, streaming and error handling. Size the URI handler table for all routes.
- [ ] Register shared handlers on native HTTP and HTTPS according to the baseline access rules. Give each listener a distinct control port. Apply authentication before protected operations.
- [ ] Replace polling with native server tasks. Define ownership and synchronization for configuration, display, SD access and updates. Ensure slow clients cannot block unrelated device work.
- [ ] Port read-only pages first, then settings, SD operations, uploads and firmware updates. Preserve HTML and test each group against the baseline.
- [ ] Run the [hardware release checklist](TESTING-HTTPS.md#hardware-release-checklist). Remove the fork, obsolete build flags, old certificate task and server loop calls once parity is confirmed.
- [ ] Before merging PR #398, verify CI and CodeQL on its latest commit and record remaining hardware limitations.

## Later work outside PR #398

- [ ] Inventory remaining Arduino includes, libraries and runtime initialization. Track each dependency for Classic and Pro separately.
- [ ] Move Wi-Fi, AP mode, mDNS, timing, storage and update handling behind native interfaces one subsystem at a time. Test after each change.
- [ ] Isolate sensor, GPS, button and display drivers. Replace Arduino-specific drivers or provide native bus adapters. Verify measurements and timing on both boards.
- [ ] Once drivers are independent of Arduino, optionally move startup and task ownership to `app_main`. Disable Arduino autostart, remove remaining Arduino dependencies and build both variants without the component.
- [ ] Verify clean installation and upgrade from a released image on revision 1. Update PlatformIO release and CodeQL configurations only after artifact and recovery tests pass.

Track the HTML redesign separately after transport and access behavior are stable.
