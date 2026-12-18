# Native HTTPS integration with PlatformIO

Keep [PR #398](https://github.com/openbikesensor/OpenBikeSensorFirmware/pull/398) focused on TLS and the existing configuration pages. Use the current Arduino SDK for Classic and Pro, native ESP-IDF server APIs and the existing partition layout. Keep ESP-IDF 6 as a compatibility target. Defer HTML redesign and unrelated driver changes.

Both boards passed the legacy baseline and native RAM handshakes. Pro also passed [persistent HTTPS](TESTING-HTTPS.md#persistent-https-probe). The [production server](src/configServer.cpp) still uses the legacy fork.

After successful tests, leave Classic and Pro on the [updated OBS firmware](TESTING-HTTPS.md#after-testing).

## 1. Next commit — serve About over native HTTPS

- [ ] Add a build-time switch for `obs` and `obspro`. In native mode start `esp_https_server` on port 443 instead of the legacy listener. Keep the existing default until route parity.
- [ ] Start with the existing, verified RSA pair in read-only mode. Keep the DER buffers alive until shutdown. If loading or startup fails, display the error and keep protected routes closed.
- [ ] Reuse the current PIN policy and About HTML for `GET /about` and serve the active public certificate at `GET /cert`. Keep probe-only endpoints out of production. Run the [first integration check](TESTING-HTTPS.md#first-integration-check).

## 2. Enable persistent credentials

- [ ] Fix [lost NVS activation metadata](TESTING-HTTPS.md#spiffs-persistence-tests) before enabling writes. With EC files present, never silently select legacy RSA or generate a replacement. Preserve files and report an error if activation is uncertain.
- [ ] Connect the [store](src/utils/httpsIdentityStore.cpp) to the listener. Preserve valid RSA files at `/key.der` and `/cert.der`. Use separate SPIFFS slots and NVS activation for P-256. Coordinate deletion, regeneration, factory reset and downgrade.
- [ ] Generate after Wi-Fi starts with the actual AP address. Define UTC validity, missing time, clock correction and renewal. Clear temporary keys and support OLED fingerprint comparison.

## 3. Migrate routes and finish the PR

- [ ] Port remaining read-only pages, settings, SD operations, uploads and firmware updates in buildable commits. Preserve [access rules](TESTING-HTTPS.md#legacy-route-baseline), redirects and streaming. Give HTTP and HTTPS distinct control ports and synchronize shared device state.
- [ ] Switch defaults after parity. Remove the fork, polling, obsolete flags and old certificate task. Verify CI, CodeQL and the [release checklist](TESTING-HTTPS.md#hardware-release-checklist).
