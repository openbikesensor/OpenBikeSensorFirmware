# Native HTTPS — finish PR #398

**Implementation complete as of 2026-12-19.** Classic and Pro use native Espressif HTTP and HTTPS with all 30 [configuration routes](src/configServer.cpp). The legacy fork and certificate task are gone. The Arduino SDK and flash layout are unchanged. ESP-IDF 6 remains a compatibility target.

An empty store gets a device-specific P-256/SHA-256 certificate. Existing RSA devices can switch via Security → Generate a new P-256 certificate. Renewal keeps the RSA files for rollback. Verify the new OLED fingerprint before updating saved trust.

## Next step

Complete the open browser and physical control checks in the [hardware release checklist](TESTING-HTTPS.md#hardware-release-checklist). The P-256 URL update and reboot passed on Classic. Reopen completed checks only for a relevant code change or a reproducible failure.

Review the hosted CI results for the final commit, including the [open SonarCloud findings](TESTING-HTTPS.md#https-refactoring), and finish [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398). The [hardware and local CI results](TESTING-HTTPS.md#integrated-server) already cover both boards. Further benchmarks, physical power cuts and an SDK upgrade are outside this migration.

## PlatformIO 7.1.3 smoke test

Connected boards are Classic (`/dev/ttyUSB0`) and Pro (`/dev/ttyUSB1`).

- [x] Run CI with a clean PlatformIO cache. Check the firmware and initial-flash packages and partition layout for both boards.
- [x] Update both boards through the normal firmware update path. Verify the firmware version, retained settings, previous TLS fingerprint and SD access after restart. Open `/about` and compare `/cert` with the saved certificate in AP and station mode.
- [x] Verify a physical power cycle on Classic.
- [ ] Verify a physical power cycle on Pro. The first-generation test board has no physical power switch.
- [x] Flash the CI initial-flash package over USB and verify first boot and HTTPS with the newly generated certificate on Classic.

The local CI build and packaging steps passed from an empty PlatformIO cache (Core 6.2.0, Espressif32 7.1.3). The [GitHub CI run for `0112ce1`](https://github.com/openbikesensor/OpenBikeSensorFirmware/actions/runs/50510642765) also passed. All four `v0.23-RC1054` artifact ZIPs matched the SHA-256 digests published by GitHub. Both initial-flash partition tables match the released 4 MiB layout byte for byte, and each application image matches its corresponding update package.

Both boards updated to `v0.23-RC1054` through the HTTPS firmware upload. After a hardware reset over serial, their settings matched the backups and the SD firmware files matched the CI images byte for byte. Authenticated `/about` and `/cert` passed with each board's previous TLS certificate pinned in station and AP mode.

Classic was physically restarted, started `v0.23-RC1054`, loaded its saved settings and reported its previous TLS fingerprint. Its first TLS handshake timed out. The station HTTPS, settings and SD checks passed after a serial reset into configuration mode. Pro logged `POWERON_RESET` during serial capture and passed the station HTTPS, settings and SD checks after restart. Full removal of power from Pro has yet to be verified.

Classic booted from the CI initial-flash package on an erased chip and entered configuration mode automatically. The new P-256 certificate from `/cert` matched both the serial fingerprint and the HTTPS leaf. The pinned HTTPS connection to `/about` returned the expected authentication challenge. After the test, Classic was restored to `v0.23-RC1054` with its previous settings and TLS identity. Station HTTPS and SD access passed again.
