# Native HTTPS — finish PR #398

**Implementation complete as of 2026-12-19.** Classic and Pro use native Espressif HTTP and HTTPS with all 30 [configuration routes](src/configServer.cpp). The legacy fork and certificate task are gone. The Arduino SDK and flash layout are unchanged. ESP-IDF 6 remains a compatibility target.

An empty store gets a device-specific P-256/SHA-256 certificate. Existing RSA devices can switch via Security → Generate a new P-256 certificate. Renewal keeps the RSA files for rollback. Verify the new OLED fingerprint before updating saved trust.

## Next step

Run the [three remaining acceptance checks](TESTING-HTTPS.md#hardware-release-checklist) once, starting with the URL updater. Record results there. Reopen completed checks only for a relevant code change or a reproducible failure.

Then review the hosted CI results and finish [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398). The [hardware and local CI results](TESTING-HTTPS.md#integrated-server) already cover both boards. Further benchmarks, physical power cuts and an SDK upgrade are outside this migration.
