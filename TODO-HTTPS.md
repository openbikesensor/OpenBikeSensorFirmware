# Native HTTPS migration with PlatformIO

Keep PlatformIO for builds, uploads, tests and releases. Use ESP-IDF for new HTTP and TLS code. Keep Arduino where drivers need it. Support Classic and Pro, including **ESP32-D0WDQ6 revision 1 without PSRAM**. Preserve the existing HTML until transport and access tests pass.

Keep the TLS migration in [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398). Use buildable commits with tests for each step. Start with the existing Arduino SDK and retain the ESP-IDF 6 probe for compatibility testing.

## Verified baseline

- [Flash layout and recovery](TESTING-HTTPS.md#revision-1-application-only-test-run) passed on Classic. The legacy server passed 208 checks each on [Classic](TESTING-HTTPS.md#verified-classic-baseline) and [Pro](TESTING-HTTPS.md#verified-pro-baseline).
- Both [Classic RAM probes](TESTING-HTTPS.md#shared-credential-backend-on-classic) use the [shared backend](src/utils/httpsCredentials.c) for P-256 generation, self-signing, DER reload and RSA pair checks. The production server still uses [the legacy implementation](src/utils/https.cpp). Persistence and renewal remain open.

## Next commit — SPIFFS storage and recovery

Use the existing SPIFFS partition for certificates and private keys. The legacy server calls `SSL_CTX_use_RSAPrivateKey_ASN1` for `/key.der`. Reserve `/key.der` and `/cert.der` for legacy RSA. Store new P-256 pairs as DER in separate files. Keep the [partition layout](src/sd-partition-table.csv) unchanged.

- [x] Separate file access and identity selection from crypto. Use the [shared API](src/utils/httpsCredentials.h) with caller-owned buffers and explicit errors. Add [host tests with fake storage](TESTING-HTTPS.md#spiffs-persistence-tests) before connecting the server.
- [x] Implement the [SPIFFS adapter](src/utils/httpsSpiffsStorage.cpp) with bounded reads, checked writes and close, and a single active-generation value in existing NVS. Build the [serial persistence probe](TESTING-HTTPS.md#spiffs-persistence-tests) with the production SDK.
- [ ] Run the persistence probe on Classic and Pro. Verify bounded reads, write completion and reset recovery across SPIFFS writes and NVS activation before wiring in the native server.
- [ ] On upgrade, reuse a valid legacy pair byte for byte. Generate EC on first provision or explicit regeneration. Prefer a committed EC pair on subsequent boots, including after a downgrade created an RSA pair.
- [x] Bound reads and verify that each key matches its certificate in the storage-independent layer. Distinguish absent credentials from incomplete, oversized, invalid or unreadable data.
- [ ] Verify on Classic and Pro that [startup](src/OpenBikeSensorFirmware.cpp) formats an erased partition for first boot and preserves data on other mount errors. Startup now checks every byte of the SPIFFS partition before formatting.
- [x] Stage and reload both files in the inactive slot before committing a generation. Host tests cover interruptions and retry.
- [ ] Update existence, deletion, regeneration and export together. Check the Arduino startup path that can erase NVS. Coordinate factory reset with NVS activation state and removal of the legacy RSA files. Ensure a retired key cannot become active again after a reset or downgrade. Document fingerprint changes and run the [rollback tests](TESTING-HTTPS.md#spiffs-persistence-tests).

## Certificate policy and device controls

- [ ] Define UTC validity, clock skew, first boot without trusted time, later clock correction, expiry and renewal. Keep probe dates out of production. Remove the legacy fixed 2030 cutoff and timestamp in the subject.
- [ ] Call the backend after Wi-Fi starts with the actual AP address and calculated dates. Check validity separately from key matching. Keep test fixture uploads exclusive to the probes.
- [ ] Provide explicit regeneration, public-only export and OLED fingerprint comparison. Clear temporary key buffers, show failures and never silently enable HTTP on TLS failure. Measure generation time before deciding whether to keep a worker task.

## Parallel checks

- [x] Reproduce the [Pro OTA sequence zero](TESTING-HTTPS.md#pro-upload-preflight) from the backup and verify the bootloader's selection rule. Cover the observed records and ambiguous selections offline.
- [x] Verify on Pro that the narrowed upload guard accepts the observed records and preserves protected regions. Restore OBS before the Pro persistence tests.
- [ ] Agree on memory and latency limits for both boards. Repeat the [160 MHz comparison](TESTING-HTTPS.md#shared-credential-backend-on-classic) with the full server workload and investigate the slower Arduino handshakes.

## Connection tests

- [ ] Keep credential buffers alive until server shutdown. Verify the served leaf survives reboot and matches `/cert`.
- [ ] Exercise two clients, idle connections, reconnects and repeated start/stop. Tune stacks, sockets, timeouts and heap use on revision 1 before porting handlers.
- [ ] Automate the [remaining host and device checks](TESTING-HTTPS.md#every-pull-request), including hostname verification and interrupted transfers.

## Integrate with the existing firmware

- [ ] Integrate native HTTPS into the PlatformIO `obs` and `obspro` environments using the framework configuration verified on hardware. Reproduce board defines, build number, embedded trust bundle, filesystem and [partition table](src/sd-partition-table.csv). Verify the existing updater and flashApp still work.
- [ ] Introduce thin request and response adapters for query parameters, forms, headers, authentication, streaming and error handling. Size the URI handler table for all routes.
- [ ] Register shared handlers on native HTTP and HTTPS according to the baseline access rules. Give each listener a distinct control port. Apply authentication before protected operations.
- [ ] Replace polling with native server tasks. Define ownership and synchronization for configuration, display, SD access and updates. Ensure slow clients cannot block unrelated device work.
- [ ] Port read-only pages first, then settings, SD operations, uploads and firmware updates. Preserve HTML and test each group against the baseline.
- [ ] Run the [hardware release checklist](TESTING-HTTPS.md#hardware-release-checklist). Remove the fork, obsolete build flags, old certificate task and server loop calls once parity is confirmed.
- [ ] Before merging PR #398, verify CI and CodeQL on the latest commit and record remaining hardware limitations.

## Later work outside PR #398

- [ ] Inventory remaining Arduino includes, libraries and runtime initialization. Track each dependency for Classic and Pro separately.
- [ ] Move Wi-Fi, AP mode, mDNS, timing, storage and update handling behind native interfaces one subsystem at a time. Test after each change.
- [ ] Isolate sensor, GPS, button and display drivers. Replace Arduino-specific drivers or provide native bus adapters. Verify measurements and timing on both boards.
- [ ] Once drivers are independent of Arduino, optionally move startup and task ownership to `app_main`. Disable Arduino autostart, remove remaining Arduino dependencies and build both variants without the component.
- [ ] Verify clean installation and upgrade from a released image on revision 1. Update PlatformIO release and CodeQL configurations only after artifact and recovery tests pass.

Track the HTML redesign separately after transport and access behavior are stable.
