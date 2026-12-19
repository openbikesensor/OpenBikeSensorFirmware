# Native HTTPS acceptance

[PR roadmap](TODO-HTTPS.md) · 2026-12-19 · Classic ESP32-D0WDQ6 rev 1 without PSRAM and Pro rev 1.1

## Hardware release checklist

Use one recoverable device with disposable settings and a verified private full flash backup plus copies of affected SD files. Record the board, firmware commit, result and any failure here. Keep PINs, keys and backups private. Follow [After testing](#after-testing) when finished.

- [x] **URL update.** Classic rev 1 with P-256 passed both redirects, the SD image comparison, captured helper and app boot, flash verification of both images, and post-reboot settings and TLS checks. See [the refactoring run](#https-refactoring) for the initial transfer failure.
- [x] **Browser access.** Desktop Firefox passed on station Wi-Fi after certificate replacement. Chrome and Firefox on Android displayed About after the initial warning. The Android trust check and iOS Safari remain open. See [browser compatibility](#browser-compatibility).
- [x] **Physical controls.** Read the PIN and fingerprint on the OLED and check the short tap. On a disposable invalid store only, verify the recovery prompt and deliberate six-second hold. **Recovery erases all TLS keys.** Restore matching SPIFFS and NVS backups afterward.

## Integrated server

The native firmware ran at 240 MHz with Espressif32 6.9.0, Arduino 2.0.17 and ESP-IDF 4.4.7. Results below span successive builds. The Classic RSA run preceded the final SD staging and instrumentation changes.

| Completed | Evidence and implications |
| --- | --- |
| Access and identity | Each board passed 154 RSA baseline checks and 171 P-256 checks across AP, untrusted and trusted Wi-Fi. Both retained the leaf across reboot. The earlier Pro station timeout did not recur. |
| Provisioning and recovery | Both passed provisioning, renewal, deletion and format. Invalid RSA left both ports closed. Classic preserved corrupt SPIFFS and recovered its EC identity after downgrade and re-upgrade. See [storage findings](#spiffs-persistence-tests). |
| Display and trust | All four lines sent to the OLED matched the TLS peer, About and PEM on both boards. This verifies the content only. |
| Transfers | Both rejected incomplete and invalid SD uploads and cleaned up staging. Classic retried an interrupted download with matching hashes. Both installed helpers fit the 256 KiB slot. |
| Performance | P-256 median TCP + TLS took 2.03–2.21 s across modes. Cold generation and storage took 1.76 s on Classic and 1.55 s on Pro in single runs with different initial conditions. |

### Two-client regression

Two simultaneous TLS sessions exhausted memory. The server now queues the second connection and reserves two 16 KiB [record buffers](src/utils/httpsRecordBuffers.c) on Arduino 2.0.17. Both boards completed three request pairs before and three after browser and SD activity without resets or allocation errors. One Classic follow-up took 12 s and succeeded.

### Listener shutdown measurements

Across three diagnostic restarts, free heap after shutdown fell by 1,592 bytes on Classic and 1,968 on Pro. The largest block stayed constant and waiting five seconds made no difference. These samples cannot establish a leak. Production renewal reboots the device.

## Classic update follow-up

Both multipart requests succeeded. The original log ended before reboot. On reconnection the running `app` matched the local build and `/sdflash/app.bin`, flashApp v0.3.111 verified, and six HTTPS checks passed with the expected RSA fingerprint. Normal boot loaded settings. The original host backup was lost, so exact settings and NVS comparison was unavailable. The earlier image remains at `/ob7da30.tmp`. This run provides no evidence for URL updates.

## Browser compatibility

Firefox 162 on Ubuntu rejected the self-signed leaf on first use as expected. With the verified certificate imported into a temporary NSS profile, authenticated About loaded on both APs with validation enabled for both validity policies. The TLS client rejected wrong names and unrelated trust anchors.

On the Classic P-256 AP, Firefox and Chrome on Android both showed a certificate warning and then loaded About. The reported fingerprint matched. The test confirmed browser access after the warning. A subsequent connection with saved trust and full validation is still unverified.

For the remaining browsers, record OS, version, URL and warnings. Use the actual AP address or `https://obs.local/about` on station Wi-Fi. A numeric station IP is outside the SANs. Compare the OLED fingerprint before trusting a leaf. Where supported, enable trust and retry with validation enabled. Bypassing a warning does not demonstrate trust. After renewal, confirm the old pin fails and the new fingerprint matches About and `/cert` after reboot.

## Local CI and CodeQL

On 2026-12-19 the host suites, the four PlatformIO probes, revision and partition checks, both isolated production builds and twelve offline upload tests passed. CodeQL 2.27.7 reported no results in the default C++ or Actions code scanning suites after workflow permissions were narrowed. The build jobs have read access. Only the draft-release job on a push to main can write repository contents. Local actionlint and a six-file release staging check passed. The hosted workflows, SonarCloud and release publication were outside the local run.

### HTTPS refactoring

Commit `0693f9d` passed the three UBSan host suites and twelve offline app-only upload tests. Clean PlatformIO builds and partition checks passed for Classic and Pro. Compared with `5c16d2f`, static RAM stayed at 70,844 bytes (Classic) and 70,356 bytes (Pro). Flash usage fell by 20 and 8 bytes respectively. The Classic compiler emitted the same stack frame sizes for request dispatch and multipart upload. Local CodeQL 2.27.7 reported zero results with the default C++ code scanning suite.

On Classic rev 1, the app-only upload verified a private 4 MiB backup and all 524,288 bytes outside the app partition. The candidate then served the existing RSA leaf and matching PEM, challenged unauthenticated HTTPS, served the HTTP landing page, resolved an About URL with a query string, and returned 404 for POST to About. The existing SD application was backed up before testing the URL updater.

The Security form renewed the RSA certificate to P-256. After reboot on station Wi-Fi, authenticated About and the certificate download agreed with the serial fingerprint, and the previous certificate pin rejected the connection. Returning to the AP preserved the new fingerprint. Firefox 162.0.1 on Ubuntu returned `insecure certificate` at `https://obs.local/about` when the verified leaf was imported into a temporary NSS profile with SSL peer trust (`P,,`). In the same profile, SSL trust-anchor import (`C,,`) allowed authenticated About with WebDriver certificate verification enabled.

With the RSA leaf active, the helper request reached the local HTTPS fixture but redirected to `/about` after the transfer ended early. With P-256 active and the fixture serving HTTP/1.1 in 2 KiB writes, `/updateFlashUrl` redirected to `/updatesd` and `/updateSdUrl` redirected to `/reboot`. The latter wrote an SD image identical to the Classic build. The certificate and fixture changed between runs, so the first failure has no isolated cause. The captured reboot ran `flashApp`, found the SD image, then booted `app`. The configuration JSON, authenticated About and P-256 fingerprint matched after reboot.

On the hosted `5c16d2f` revision, the build, native HTTPS and CodeQL checks passed. The [SonarCloud quality gate](https://sonarcloud.io/dashboard?id=openbikesensor_OpenBikeSensorFirmware&pullRequest=398) reported two `cpp:S5332` findings on the literal HTTP Referer comparisons in `handleHttpAction`. They implement the documented opt-in from the HTTP landing page. Both findings remain open for review.

## Regression reference

Use the relevant section below only when investigating a failure or changing that component. Earlier probe logs and detailed measurements are in Git at `7d518b5:TESTING-HTTPS.md` and `362f34c:tests/https/baseline`. The legacy server passed 208 checks per board. Both boards also passed RSA and P-256 probes on Arduino and ESP-IDF 6.

### After testing

Leave Classic and Pro on the updated OBS firmware after a successful test. If a standalone probe was used, install the updated OBS build for that board. Remove disposable fixtures and restore any settings or credentials temporarily replaced for testing. Verify normal boot, settings and the expected TLS fingerprint. Keep backups private. Use the previous firmware only for recovery or an explicit downgrade test.

## Run the configuration server baseline

Use disposable settings on isolated Wi-Fi. Enter configuration mode by sending `I` over USB serial at 115200 baud during startup after serial initialization. Use the printed IP. Save the verified public certificate as `obs.crt` and reuse it across reboots. The client pins the leaf before sending the PIN over TLS and compares it with `/cert`.

```sh
python3 tools/https_baseline.py 172.20.0.1 --network ap --cert obs.crt \
  --firmware "$(git rev-parse --short HEAD)" --board 'Classic ESP32-D0WDQ6 rev 1' \
  --native-checks --samples 3 --http-opt-in > baseline-ap.json
```

Use the installed commit and actual board. Repeat with the station IP and separate output files for `--network untrusted` and `--network trusted` (Private off/on). Use `--http-opt-in` only for AP and untrusted runs, then reboot. Trusted and opted-in HTTP send the disposable PIN in cleartext.

- Add `--restore-backup` to reproduce the settings upload measurements. This writes the downloaded configuration back and compares JSON. Add `--sd-fixture /baseline.txt ./baseline.txt` after copying the file onto SD.
- On firmware with the HTTPS certificate section, the client checks the About fingerprint against the pinned leaf and records the public key type, size and UTC validity. Compare the fingerprint before and after reboot or regeneration. Older firmware can omit this section.

For concurrency changes add `--parallel-rounds 3`.

## Legacy route baseline

These expectations describe the previous implementation at `2f89221`. Compare the [native route table](src/configServer.cpp) against them. The runner samples the access policy on read-only pages, a denied settings POST, an unknown path and a wrong method. Run operations that reboot the device, modify storage or contact the portal separately on a disposable setup.

| Listener and network state | Request | Expected result |
| --- | --- | --- |
| HTTPS on any network, or HTTP on trusted Wi-Fi or after opt-in | Any request without the correct PIN | 401 and an OBS Basic challenge, including `/cert`, unknown paths and wrong methods |
| Same listeners with the correct PIN | `GET /cert` | 200 with a PEM attachment named `obs.crt` |
| Same listeners with the correct PIN | Unknown path or wrong method | 404 |
| HTTP on untrusted Wi-Fi or AP before opt-in | `GET /cert` | 200 with a PEM attachment and public access |
| HTTP on untrusted Wi-Fi or AP before opt-in | `POST /http` | 302 to `/`. The request from the HTTP landing page enables the full HTTP routes. A request without a Referer leaves the listener in its initial state. |
| HTTP on untrusted Wi-Fi or AP before opt-in | Other paths and methods | 200 with the HTTPS landing page and the opt-in form |

| Authenticated route group | Registered methods and responses |
| --- | --- |
| Navigation and settings pages | GET `/`, `/about`, `/settings/backup`, `/settings/wifi`, `/settings/general`, `/settings/privacy`, `/settings/security` return 200. GET `/settings/backup.json` returns JSON. GET `/gps` returns plain text. |
| Settings actions | POST `/settings/restore` returns 200 on success or 500 for invalid data. POST `/settings/wifi/action` redirects to `/settings/wifi` or `/`, GET `/settings/wifi/delete` redirects to `/settings/wifi`, POST `/settings/general/action` redirects to `/settings/general`, POST `/settings/security` redirects to `/settings/security`, and POST `/privacy_action` and GET `/privacy_delete` redirect to `/settings/privacy` or `/` as applicable. Redirects use 302. |
| SD and portal | GET `/sd` returns directory HTML or a file attachment, or returns 404 for a missing path. GET `/delete` renders the delete form. POST `/delete` redirects to `/`. POST `/deleteFiles` renders the selected file operations. GET `/upload` sends tracks to the portal and can return 500 on SD failure. |
| Device operations | GET `/reboot` and `/cold` render HTML and trigger a reboot or GPS cold start. |
| Updates | GET `/updateFlash` and `/updatesd` render forms. POST `/updateFlash` and `/updatesd` accept multipart firmware and can return 500 on failure. POST `/updateFlashUrl` redirects to `/updatesd` on success or `/about` on failure. POST `/updateSdUrl` redirects to `/` on failure or `/reboot` on success. |

## P-256 validity

[The policy](src/utils/httpsValidity.cpp) uses UTC calendar seconds. With a set clock, issue from the current second through the same time 824 days later. The end second is inclusive. Reject malformed dates. Calendar addition avoids overflowing a 32-bit Unix timestamp when the end falls beyond January 2038. It does not extend the range of the device clock itself.

For first provisioning without a clock, both OBS and the persistence probe use January 1 at 00:00 UTC of the year before the firmware build through January 1 at 00:00 UTC nine years after the build year. This ten-year window follows the build instead of ending in 2030. An old build can still issue an expired leaf.

The native `/about` page uses the device clock only to report P-256 validity. When the clock is unset, it shows `Clock not set`. After a correction, refresh the page to evaluate the same leaf again. The warning starts exactly 30 days before expiry. Check the clock first if the certificate is expired or not yet valid. Plan explicit renewal with a set clock when the warning appears or the corrected time lies outside the interval. Verify the new fingerprint and update saved trust after replacement. Clock changes, reboots and warning thresholds never rotate keys or change the selected slot. To renew, select the P-256 checkbox in Security and save. This restarts OBS.

Run [the validity tests](tests/https/test_validity.cpp) on the host. They cover unknown time, clock jumps in both directions, leap years, the inclusive endpoints and the renewal threshold.

```sh
c++ -std=c++11 -Wall -Wextra -Werror -pedantic -fsanitize=undefined -fno-sanitize-recover=undefined -Isrc/utils \
  tests/https/test_validity.cpp src/utils/httpsValidity.cpp -o /tmp/obs-https-validity
/tmp/obs-https-validity
```

## SPIFFS persistence tests

For targeted hardware checks, build the serial-only persistence probe or the persistence probe with HTTPS.

```sh
pio run -d tests/https/arduino -e https-persistence
pio run -d tests/https/arduino -e https-persistent-server
```

The [store](src/utils/httpsIdentityStore.cpp) selects a verified EC slot via a positive NVS `obs_tls/generation`. Without a marker, any EC file blocks RSA fallback and provisioning. All eight missing-marker cases passed on Classic firmware and the Pro serial probe. Restoring matching NVS and SPIFFS recovered the original fingerprint. Never guess the active slot from files alone.

### Identity retirement

Deletion and format commit generation zero before removing RSA and both EC pairs. This blocks ordinary provisioning even if a downgrade recreates RSA. Explicit recovery requires cleanup before activating a new pair. Both boards passed all 14 retirement snapshots. Host tests inject failures around storage operations assuming atomic NVS commits. Snapshots simulate reset boundaries, not physical power cuts.

Run the storage-independent tests from the repository root. CI runs the same cases with an undefined-behavior sanitizer.

```sh
c++ -std=c++11 -Wall -Wextra -Werror -pedantic -Isrc/utils \
  tests/https/test_identity_store.cpp src/utils/httpsIdentityStore.cpp -o /tmp/obs-identity-store
/tmp/obs-identity-store
```

## Verify the OBS flash layout

Run from the repository root with [ESP-IDF 6.0.1](https://github.com/espressif/esp-idf/releases/tag/v6.0.1) activated, PlatformIO 6.2.0, esptool 5.3.0 and intelhex 2.3.0. Save local edits to generated sdkconfig files before cleaning. Both native builds use the [production CSV](src/sd-partition-table.csv).

```sh
pio run -d tests/https -e https-idf -t clean
rm -f tests/https/sdkconfig tests/https/sdkconfig.https-idf
pio run -d tests/https -e https-idf
(cd tests/https && idf.py set-target esp32 && idf.py build)
pio run -e obs -e obspro

partition_tools="$IDF_PATH/components/partition_table"
pio_image=tests/https/.pio/build/https-idf
idf_image=tests/https/build
python3 tools/check_obs_partitions.py "$partition_tools/gen_esp32part.py" \
  "$pio_image/partitions.bin" "$pio_image/bootloader.bin" "$pio_image/firmware.bin" \
  --sdkconfig tests/https/sdkconfig.https-idf --factory-csv "$partition_tools/partitions_singleapp.csv" \
  --negative-tests
python3 tools/check_obs_partitions.py "$partition_tools/gen_esp32part.py" \
  "$idf_image/partition_table/partition-table.bin" "$idf_image/bootloader/bootloader.bin" \
  "$idf_image/obs_https_test.bin" --sdkconfig tests/https/sdkconfig
for variant in obs obspro; do
  image_dir=".pio/build/$variant"
  python3 tools/check_obs_partitions.py "$partition_tools/gen_esp32part.py" \
    "$image_dir/partitions.bin" "$image_dir/bootloader.bin" "$image_dir/firmware.bin"
done
for image in "$pio_image/bootloader.bin" "$pio_image/firmware.bin" \
             "$idf_image/bootloader/bootloader.bin" "$idf_image/obs_https_test.bin"; do
  python -m esptool --chip esp32 image-info "$image"
done
```

All four tables matched byte for byte at `0x8000` (3,072 bytes, SHA-256 `de21d7594719a129d527a16d37e4747f63d48b24590e265a6c4f1d758b243ac9`). The [checker](tools/check_obs_partitions.py) independently rejected the factory layout, missing flashApp, moved NVS or OTA metadata, resized SPIFFS, changed encryption flag and oversized app and bootloader.

| Label | Type | Subtype | Offset | Size | Flags |
| --- | --- | --- | ---: | ---: | --- |
| `nvs` | data | nvs | `0x9000` | `0x5000` | none |
| `otadata` | data | ota | `0xE000` | `0x2000` | none |
| `app` | app | ota_0 | `0x10000` | `0x380000` | none |
| `flashApp` | app | ota_1 | `0x390000` | `0x40000` | none |
| `spiffs` | data | spiffs | `0x3D0000` | `0x30000` | none |

**Full uploads overwrite OTA data.** Check `pio run -d tests/https -e https-idf -t envdump` against `tests/https/build/{flash_args,app-flash_args}`. Both full uploads write the bootloader at `0x1000`, table at `0x8000`, OTA initialization at `0xE000` and app at `0x10000`.

### Application-only hardware acceptance

Use a recoverable, unencrypted ESP32-D0WDQ6 revision 1 without PSRAM that is already running OBS with disposable settings and a legacy certificate. Confirm the installed bootloader is a known compatible OBS bootloader. Record the authenticated `/about` page showing `Current Partition` as `app`. Confirm the bootloader selects `ota_0` from the boot log or, for a quiet bootloader, by checking the boot selection in `otadata`. Save the settings and the public certificate fingerprint for comparison. Stop if the layout or active slot differs or if you cannot confirm the boot selection.

Locate the CP2102 via `/dev/serial/by-id/` if the port changes. Use `pio device monitor --port /dev/ttyUSB0 --baud 115200` for serial capture and close it before esptool.

#### PlatformIO application-only upload

Close the serial monitor. Set `OBS_APP_ONLY_BOOTLOADER` to an absolute path for the known installed OBS bootloader. Use Python with esptool 5.3.0. If PlatformIO uses a different interpreter, set `OBS_APP_ONLY_PYTHON` to the Python that has esptool 5.3.0.

```sh
OBS_APP_ONLY_BOOTLOADER=/absolute/path/to/known/bootloader.bin \
  pio run -e obs -t upload-app-only --upload-port /dev/ttyUSB0
```

Use `-e obspro` for Pro. Select one environment explicitly. The upload verifies the built and installed partition tables, the installed bootloader, the ESP32 revision, flash size and security state, and the boot selection. It reads and verifies a full 4 MiB backup before writing to `0x10000`. It checks the written image and compares every byte outside `ota_0` with the backup before resetting.

The target prints the private backup directory, which contains `before.bin` and, after preflight passes, `original-app.bin`. It creates this directory under the system temporary directory or under the existing directory set by `OBS_APP_ONLY_BACKUP_DIR`. Save it for recovery. On a write or verification error, the target leaves the chip in the loader. Use the restore steps below with this backup directory after inspecting the error.

#### Pro upload preflight

The [uploader](tools/upload_app_only.py) accepts the observed Pro OTA sequences 1 and 0 only for the known bootloader and validated metadata selecting `ota_0`. Keep the preflight enabled.

#### Offline upload checks

Build both probes and run the checks with esptool 5.3.0 installed. The `native-https` CI job runs the same command.

```sh
python tests/https/test_upload_app_only.py \
  tests/https/arduino/.pio/build/https-arduino tests/https/.pio/build/https-idf
```

The tests use real firmware and partition files with simulated serial flash. They check rejection before writing for changed partition tables, invalid or ambiguous OTA metadata and `ota_1`. A successful upload must write only at `0x10000`, verify the image and compare both protected regions before resetting. A changed protected region prevents reset.

#### Manual upload and restore

With esptool 5.3.0 and the serial monitor closed, save and verify the full backup in a private directory. Use the actual serial port in place of `/dev/ttyUSB0`. Run the remaining commands in the same Bash session. `--after no-reset` keeps the device in the loader during the backup and flash operations.

```bash
set -eo pipefail
umask 077
backup=$(mktemp -d)
image_dir=tests/https/.pio/build/https-idf
esp=(python -m esptool --chip esp32 --port /dev/ttyUSB0 --after no-reset)
"${esp[@]}" flash-id
"${esp[@]}" read-flash 0x0 0x400000 "$backup/before.bin"
test "$(wc -c < "$backup/before.bin")" -eq "$((0x400000))"
"${esp[@]}" verify-flash 0x0 "$backup/before.bin"
dd if="$backup/before.bin" of="$backup/partitions.bin" bs=1 skip=$((0x8000)) count=3072 status=none
cmp "$backup/partitions.bin" "$image_dir/partitions.bin"
dd if="$backup/before.bin" of="$backup/original-app.bin" bs=4096 skip=16 count=896 status=none

for region in 'nvs 9 5' 'otadata 14 2' 'flashApp 912 64' 'spiffs 976 48'; do
  read -r label skip count <<< "$region"
  dd if="$backup/before.bin" bs=4096 skip="$skip" count="$count" status=none | sha256sum | sed "s/-$/$label/"
done
```

Confirm `flash-id` detects 4 MiB, the backup verification and layout comparison pass, and the candidate passes the artifact checks above. Then write only the PlatformIO application at `0x10000`. Full upload targets, full erase and OTA slot changes overwrite or alter protected regions and are excluded from this run.

```bash
"${esp[@]}" write-flash 0x10000 "$image_dir/firmware.bin"
"${esp[@]}" verify-flash 0x10000 "$image_dir/firmware.bin"
```

Reset and capture serial at 115200 baud. Require revision 1, PSRAM disabled and both running and configured slots reporting `app` (subtype `0x10`, address `0x10000`). Run the selected test and close the monitor. For the [RAM handshake probe](#run-the-native-https-handshake-probe), compare everything outside the application slot as shown below. For persistence tests, check the [expected data changes](#spiffs-persistence-tests). Investigate unexpected differences.

```bash
"${esp[@]}" read-flash 0x0 0x400000 "$backup/candidate.bin"
test "$(wc -c < "$backup/candidate.bin")" -eq "$((0x400000))"
cmp -n "$((0x10000))" "$backup/before.bin" "$backup/candidate.bin"
cmp -i "$((0x390000))" "$backup/before.bin" "$backup/candidate.bin"
```

Follow [After testing](#after-testing) for a successful run. **Recovery or explicit downgrade only** — use the following commands to restore the saved app from the same board.

```bash
"${esp[@]}" write-flash 0x10000 "$backup/original-app.bin"
"${esp[@]}" verify-flash 0x10000 "$backup/original-app.bin"
```

Reset into OBS. Check normal boot, settings and the original TLS fingerprint. Repeat after a known-good OBS update via `flashApp`. Keep backups, settings and unredacted logs private.

## Generate a legacy upgrade fixture

On revision 1 the 1,191-byte PKCS#1 DER RSA-2048 key matched the 903-byte self-signed X.509 v3 certificate. Legacy fields include SHA-256, serial 1, CA=true, path length 0, DNS SAN and CN `obs.local`, O=openbikesensor.org, device ID in OU, timestamp in L and C=DE. Validity is 824 days with a fixed 2021–2030 fallback when time is unknown.

With Python 3 and `cryptography` installed, run the [fixture generator](tools/generate_legacy_https_fixture.py) with a new output directory.

```sh
fixture_parent=$(mktemp -d)
python3 tools/generate_legacy_https_fixture.py "$fixture_parent/legacy"
```

Use a test clock within 2026-12-17 17:22:04 to 2029-03-20 17:22:04 UTC for time validation. For upgrade tests, copy the synthetic pair to disposable SPIFFS as `/key.der` and `/cert.der` and compare bytes after upgrade. Keep private keys out of Git and CI artifacts.

## Run the native HTTPS handshake probe

Build the standalone probe with `pio run -d tests/https -e https-idf` or the production SDK probe with `pio run -d tests/https/arduino -e https-arduino`. Follow the [application-only procedure](#application-only-hardware-acceptance) through candidate boot using the selected image directory. For the Arduino probe select `tests/https/arduino/.pio/build/https-arduino` and confirm `PSRAM heap: 0 bytes`. Use an isolated test board and a disposable [legacy fixture](#generate-a-legacy-upgrade-fixture). Both probe builds keep the Wi-Fi configuration, PHY calibration results and identities in RAM.

After serial reports `P-256 ready on port 443`, connect the client to the test AP `OBS-native-HTTPS-test` with passphrase `OBS-disposable-test`. Run the following from the repository root with Python and `cryptography` installed.

```sh
python3 tools/check_native_https.py "$fixture_parent/legacy"
```

The client checks key type, self-signature, SHA-256 and dates. For P-256 it also checks the positive serial, CA flag, digital signature usage, server authentication and the DNS and AP IP SANs. With certificate and hostname verification enabled, it connects using both `obs.local` and the AP IP, and requires rejection of a wrong name and an unrelated trust anchor. The client pins the initial leaf, requires HTTP 400 for truncated, trailing or mismatched fixture data, then uploads the valid disposable pair. The app verifies the pair and replaces the listener with RSA on port 443. Save JSON and serial output. Compare both leaves with `/cert` and RSA with the supplied fixture. Check the protected regions and follow [After testing](#after-testing).
