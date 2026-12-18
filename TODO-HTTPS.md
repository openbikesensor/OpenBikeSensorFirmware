# Native HTTPS migration with PlatformIO

Keep PlatformIO for builds, uploads, tests and releases. Use ESP-IDF for new HTTP and TLS code. Keep Arduino where drivers need it. Support Classic and Pro, including **ESP32-D0WDQ6 revision 1 without PSRAM**. Preserve the existing HTML until transport and access tests pass.

Keep the TLS migration in [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398). Use buildable commits with tests for each step. Start with the existing Arduino SDK and retain the ESP-IDF 6 probe for compatibility testing.

## Verified milestones

- The legacy server passed 208 checks each on [Classic](TESTING-HTTPS.md#verified-classic-baseline) and [Pro](TESTING-HTTPS.md#verified-pro-baseline). Both boards passed RAM handshakes with both SDKs. [Pro](TESTING-HTTPS.md#shared-credential-backend-on-pro) also passed the P-256 name and trust checks.
- [Classic uploads](TESTING-HTTPS.md#revision-1-application-only-test-run) and the [Pro bootloader exception](TESTING-HTTPS.md#pro-upload-preflight) preserved protected regions. Pro passed [storage and rollback tests](TESTING-HTTPS.md#pro-device-persistence) and [persistent HTTPS](TESTING-HTTPS.md#persistent-https-probe) with RSA and P-256.
- Production still uses [legacy HTTPS](src/utils/https.cpp). The new [store](src/utils/httpsIdentityStore.cpp) uses two SPIFFS slots for P-256 DER and NVS `obs_tls/generation` for activation. Reserve `/key.der` and `/cert.der` for RSA so legacy firmware can boot.

## Next commit — handle lost activation metadata

- [ ] Add host regression tests for missing NVS metadata with EC files present, both with and without legacy RSA. Cover loss after a successful commit separately from an interrupted first write. See [recovery cases](TESTING-HTTPS.md#spiffs-persistence-tests).
- [ ] Define how to recognize a committed identity after NVS loss. If activation cannot be established, report a recovery error and preserve all files. Prevent implicit RSA fallback, automatic key replacement and activation of staged or retired pairs.
- [ ] Review Arduino startup paths that erase NVS. Coordinate factory reset, deletion, regeneration, existence checks and export across both stores. Test rollback and re-upgrade after each operation.

## Hardware checks before integration

- [ ] Repeat Pro storage, startup, downgrade and persistent HTTPS tests on Classic revision 1. Include erased and corrupt SPIFFS images. Verify fingerprints against a saved value across boots.
- [ ] Cut power during each file write and NVS activation on both boards. Check unrelated settings, recovery and retry. Simulated interrupted states alone do not cover flash recovery.
- [ ] Investigate [heap use across listener restarts](TESTING-HTTPS.md#persistent-https-probe) before adding handlers. Measure after idle periods and tune stack, socket and timeout settings. Agree on limits and compare both SDKs at 160 MHz under the full workload.

## Certificate policy and device controls

- [ ] Define UTC validity, clock skew, first boot without trusted time, later clock correction, expiry and renewal. Keep probe dates out of production. Remove the legacy fixed 2030 cutoff and timestamp in the subject.
- [ ] Call the backend after Wi-Fi starts with the actual AP address and calculated dates. Check validity separately from key matching. Keep test fixture uploads exclusive to the probes.
- [ ] Provide explicit regeneration, public-only export and OLED fingerprint comparison. Clear temporary key buffers, show failures and never silently enable HTTP on TLS failure. Measure generation time before deciding whether to keep a worker task.

## Integrate with the existing firmware

- [ ] Integrate native HTTPS into the PlatformIO `obs` and `obspro` environments using the framework configuration verified on hardware. Reproduce board defines, build number, embedded trust bundle, filesystem and [partition table](src/sd-partition-table.csv). Verify the existing updater and flashApp still work.
- [ ] Keep DER buffers alive until the listener stops. Run the [integrated device checks](TESTING-HTTPS.md#automated-device-tests) for both identities, including hostname checks, concurrent clients and interrupted transfers.
- [ ] Introduce thin request and response adapters for query parameters, forms, headers, authentication, streaming and error handling. Size the URI handler table for all routes.
- [ ] Register shared handlers on native HTTP and HTTPS according to the baseline access rules. Give each listener a distinct control port. Apply authentication before protected operations.
- [ ] Replace polling with native server tasks. Define ownership and synchronization for configuration, display, SD access and updates. Ensure slow clients cannot block unrelated device work.
- [ ] Port read-only pages first (retain the active certificate details and fingerprint on `/about`), then settings, SD operations, uploads and firmware updates. Preserve HTML and test each group against the baseline.
- [ ] Run the [hardware release checklist](TESTING-HTTPS.md#hardware-release-checklist). Remove the fork, obsolete build flags, old certificate task and server loop calls once parity is confirmed.
- [ ] Before merging PR #398, verify CI and CodeQL on the latest commit and record remaining hardware limitations.

## Later work outside PR #398

- [ ] Inventory remaining Arduino includes, libraries and runtime initialization. Track each dependency for Classic and Pro separately.
- [ ] Move Wi-Fi, AP mode, mDNS, timing, storage and update handling behind native interfaces one subsystem at a time. Test after each change.
- [ ] Isolate sensor, GPS, button and display drivers. Replace Arduino-specific drivers or provide native bus adapters. Verify measurements and timing on both boards.
- [ ] Once drivers are independent of Arduino, optionally move startup and task ownership to `app_main`. Disable Arduino autostart, remove remaining Arduino dependencies and build both variants without the component.
- [ ] Verify clean installation and upgrade from a released image on revision 1. Update PlatformIO release and CodeQL configurations only after artifact and recovery tests pass.

Track the HTML redesign separately after transport and access behavior are stable.
