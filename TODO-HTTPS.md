# Native HTTPS — finish PR #398

**Implementation complete as of 2026-12-19.** Classic and Pro use native Espressif HTTP and HTTPS with all 30 [configuration routes](src/configServer.cpp). The legacy fork and certificate task are gone. The Arduino SDK and flash layout are unchanged. ESP-IDF 6 remains a compatibility target.

An empty store gets a device-specific P-256/SHA-256 certificate. Existing RSA devices can switch via Security → Generate a new P-256 certificate. Renewal keeps the RSA files for rollback. Verify the new OLED fingerprint before updating saved trust.

## Next step

Complete the open browser and physical control checks in the [hardware release checklist](TESTING-HTTPS.md#hardware-release-checklist). The P-256 URL update and reboot passed on Classic. Reopen completed checks only for a relevant code change or a reproducible failure.

Review the hosted CI results for the final commit, including the [open SonarCloud findings](TESTING-HTTPS.md#https-refactoring), and finish [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398). The [hardware and local CI results](TESTING-HTTPS.md#integrated-server) already cover both boards. Further benchmarks, physical power cuts and an SDK upgrade are outside this migration.

## PlatformIO 7.1.3 smoke test

Connected boards are Classic (`/dev/ttyUSB0`) and Pro (`/dev/ttyUSB1`).

- [ ] Run CI with a clean PlatformIO cache. Check the firmware and initial-flash packages and partition layout for both boards.
- [ ] Back up both boards and update them through the normal firmware update path. After a cold boot, verify the new firmware version, retained settings, the previous TLS fingerprint and SD access. Open `/about` and compare `/cert` with the saved certificate in AP and station mode.
- [ ] If a spare board is available, flash the CI initial-flash package over USB and verify first boot and HTTPS with the newly generated certificate.
