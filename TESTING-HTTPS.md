# Native HTTPS test guide

See the [roadmap](TODO-HTTPS.md) for priorities. Follow [After testing](#after-testing) after every hardware run.

## Results as of 2026-12-19

| Scope | Classic | Pro |
| --- | --- | --- |
| Legacy server across three networks | [208 passed](#verified-classic-baseline) | [208 passed](#verified-pro-baseline) |
| RAM probes, Arduino and ESP-IDF 6 | [RSA and P-256 passed](#shared-credential-backend) | [RSA and P-256 passed](#shared-credential-backend) |
| [Persistent HTTPS probe](#persistent-https-probe) | RSA reuse and P-256 provisioning passed | RSA reuse and P-256 provisioning passed |
| [Missing NVS activation](#spiffs-persistence-tests) | 8 firmware cases passed, matching backup recovered | 8 serial probe cases passed, matching backup recovered |
| [Integrated server](#integrated-server) | RSA and P-256 AP reboot checks passed | RSA and P-256 AP reboot checks passed |

The probe results cover isolated components. Use the [release checklist](#hardware-release-checklist) for the complete server.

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

## Standalone ESP-IDF build

[Espressif32 7.0.1](tests/https/platformio.ini), ESP-IDF 6.0.1 and Xtensa GCC 15.2.0 produced 4 MiB ESP32 images. Verify hashes and minimum v1.0 in both headers. The [revision script](tests/https/image_revision.py) also sets the legacy minimum. [Defaults](tests/https/sdkconfig.defaults) disable PSRAM and enable HTTPS, X.509 and key parsing/writing, P-256, SHA-256 and RSA.

### After testing

Leave Classic and Pro on the updated OBS firmware after a successful test. If a standalone probe was used, install the updated OBS build for that board. Remove disposable fixtures and restore any settings or credentials temporarily replaced for testing. Verify normal boot, settings and the expected TLS fingerprint. Keep backups private. Use the previous firmware only for recovery or an explicit downgrade test.

### Application-only hardware acceptance

Use a recoverable, unencrypted ESP32-D0WDQ6 revision 1 without PSRAM that is already running OBS with disposable settings and a legacy certificate. Confirm the installed bootloader is a known compatible OBS bootloader. Record the authenticated `/about` page showing `Current Partition` as `app`. Confirm the bootloader selects `ota_0` from the boot log or, for a quiet bootloader, by checking the boot selection in `otadata`. Save the settings and the public certificate fingerprint for comparison. Stop if the layout or active slot differs or if you cannot confirm the boot selection.

Locate the CP2102 via `/dev/serial/by-id/` if the port changes. Use `pio device monitor --port /dev/ttyUSB0 --baud 115200` for serial capture and close it before esptool.

#### PlatformIO application-only upload

Close the serial monitor. Set `OBS_APP_ONLY_BOOTLOADER` to an absolute path for the known installed OBS bootloader. Use Python with esptool 5.3.0. If PlatformIO uses a different interpreter, set `OBS_APP_ONLY_PYTHON` to the Python that has esptool 5.3.0.

```sh
OBS_APP_ONLY_BOOTLOADER=/absolute/path/to/known/bootloader.bin \
  pio run -d tests/https/arduino -e https-arduino -t upload-app-only --upload-port /dev/ttyUSB0
```

The target is also available for `https-idf` in `tests/https` and for `obs` and `obspro` at the repository root. Select one environment explicitly. The upload verifies the built and installed partition tables, the installed bootloader, the ESP32 revision, flash size and security state, and the boot selection. It reads and verifies a full 4 MiB backup before writing to `0x10000`. It checks the written image and compares every byte outside `ota_0` with the backup before resetting.

The target prints the private backup directory, which contains `before.bin` and, after preflight passes, `original-app.bin`. It creates this directory under the system temporary directory or under the existing directory set by `OBS_APP_ONLY_BACKUP_DIR`. Save it for recovery. On a write or verification error, the target leaves the chip in the loader. Use the restore steps below with this backup directory after inspecting the error.

#### Pro upload preflight

In the initial 2026-12-18 run, the Pro passed backup, partition and bootloader checks. The [uploader](tools/upload_app_only.py) stopped before writing because one OTA record had sequence zero.

The saved Pro bootloader matches the Arduino ESP32 2.0.17 DIO/40 MHz build byte for byte. Its SHA-256 is `3d234a7471f67b013686dabd4dee7c1fa915c9928463616a94bc9297acf1abf8`. The two OTA records have sequences 1 and 0, both with state `0xffffffff` and valid CRCs. The SDK selects the highest valid sequence, then computes the slot from the unsigned sequence minus one. For these records, sequence 1 selects `ota_0`. Under this two-slot layout, a winning sequence zero would select `ota_1`. [ESP-IDF v4.4.7 record selection](https://github.com/espressif/esp-idf/blob/v4.4.7/components/bootloader_support/src/bootloader_common_loader.c), [ESP-IDF v4.4.7 slot calculation](https://github.com/espressif/esp-idf/blob/v4.4.7/components/bootloader_support/src/bootloader_utility.c)

The uploader accepts a CRC-valid sequence zero with state `0xffffffff` for that exact bootloader when a higher record establishes a stable `ota_0` selection. The [offline tests](tests/https/test_upload_app_only.py) reproduce both Pro records with the labels zeroed, and cover a different bootloader, a winning zero, corrupt CRC, an unexpected zero-record state, newer `ota_1` and ties.

In the follow-up run on 2026-12-18, the guard verified the full backup and accepted sequence 1. The 802,544-byte Arduino RAM probe booted on the Pro's ESP32 revision 1.1 with zero PSRAM heap. Serial reported `app` as both the running and configured slot, then reported the P-256 listener ready on port 443. All 524,288 bytes outside `ota_0` matched the backup before and after the probe boot. After restoring OBS, the complete 4 MiB flash matched the verified backup before reset. Serial confirmed the original OBS firmware started. See the [subsequent Pro network tests](#shared-credential-backend) and [persistence results](#pro-device-persistence).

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

### Revision 1 application-only test run

| Check | Classic result |
| --- | --- |
| Preflight and boot | Factory layout rejected before writing. On the OBS layout the existing bootloader selected the PlatformIO app in `ota_0`. |
| Application-only upload | On 2026-12-18, `upload-app-only` verified a 4 MiB backup and wrote the 802,112-byte Arduino probe to `ota_0`. All 524,288 bytes outside the slot matched before reset and after boot. Restoring the app recovered the full flash byte for byte, settings and TLS identity. |
| Updater | Authenticated `POST /updateSdUrl` followed by `GET /reboot`, and multipart `POST /updatesd` (field `upload`) passed via [flashApp v0.3.111](https://github.com/openbikesensor/OpenBikeSensorFlash/releases/tag/v0.3.111). Verified both images, settings and TLS identity after reboot. |
| Multipart updater replacement | On 2026-12-18, authenticated `POST /updateFlash` (field `upload`) returned HTTP 200 after reinstalling the 256,912-byte v0.3.111 image. The flashed bytes matched the source, OBS booted normally, and a subsequent `/updateSdUrl` update ran through `flashApp`. The reboot interrupted the host response body read. Serial confirmed completion and return to OBS, and separate checks verified both images, settings and TLS identity. |

Short SD writes persisted with a spare card and cleared after rewiring. The multipart handlers exhausted the 8 KiB loop stack with an 8 KiB buffer. Commit `760a797` moved it to the heap and returns 503 on allocation failure.

## Run the configuration server baseline

Use disposable settings on isolated Wi-Fi. Enter configuration mode by sending `I` over USB serial at 115200 baud during startup after serial initialization. Use the printed IP. Save the verified public certificate as `obs.crt` and reuse it across reboots. The client pins the leaf before sending the PIN over TLS and compares it with `/cert`.

```sh
python3 tools/https_baseline.py 172.20.0.1 --network ap --cert obs.crt \
  --firmware "$(git rev-parse --short HEAD)" --board 'Classic ESP32-D0WDQ6 rev 1' \
  --samples 20 --http-opt-in > baseline-ap.json
```

Use the installed commit and actual board. Repeat with the station IP and separate output files for `--network untrusted` and `--network trusted` (Private off/on). Use `--http-opt-in` only for AP and untrusted runs, then reboot. Trusted and opted-in HTTP send the disposable PIN in cleartext.

- Add `--restore-backup` to reproduce the settings upload measurements. This writes the downloaded configuration back and compares JSON. Add `--sd-fixture /baseline.txt ./baseline.txt` after copying the file onto SD.
- On firmware with the HTTPS certificate section, the client checks the About fingerprint against the pinned leaf and records the public key type, size and UTC validity. Compare the fingerprint before and after reboot or regeneration. Older firmware can omit this section.
- Save JSON, exit status, network and clock state. Redact PINs in serial logs. Measure reset release to first TLS success and cold generation from `No certificate found in SPIFFS` to `Created new cert.`. Use identical boundaries and sample counts for the candidate.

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

The legacy client uses `Connection: keep-alive` to receive header-only redirects. Run state-changing and portal operations separately on a disposable setup.

## Legacy build baseline

`pio run -e obs -e obspro` passed at firmware commit `6b2494a1f328ca6cb5b4d7f0814839a2c46b75e4` using cached dependencies. Both variants resolved Espressif32 6.9.0, Arduino ESP32 2.0.17 (PlatformIO package `3.20017.241212+sha.dcc1105b`), Xtensa GCC `8.4.0+2021r2-patch5` and HTTPS fork commit `f5595bf8190a98b4340aa3b24e7522ef58635a15`. The generated application image metadata reports ESP-IDF `v4.4.7-dirty`.

| Environment | Application bytes | Bootloader bytes | Partition image bytes | Free bytes in ota_0 |
| --- | ---: | ---: | ---: | ---: |
| `obs` | 2,494,928 | 17,536 | 3,072 | 1,175,088 |
| `obspro` | 2,492,864 | 17,536 | 3,072 | 1,177,152 |

Legacy headers specified v0.0. The separately built updater must fit `ota_1` (262,144 bytes). The tested v0.3.111 image was 256,912 bytes.

## Revision 1 hardware baseline

Earlier `OBS/v0.23-dev` measurements had no verified commit. Three warm boots preserved the leaf and reached TLS in 15.680–17.684 s. Twenty trusted connections had a 1.866 s median and minimum free heap was 59 KiB. Two 101,704-byte SD downloads matched (688 and 580 ms after TLS). Cold runs used temporary SPIFFS images without credentials.

| Cold boot | RSA generation between firmware log markers | Server start message after boot | Reset release to first TLS probe |
| --- | ---: | ---: | ---: |
| 1 | 16.817 s | 30.989 s | 34.613 s |
| 2 | 10.154 s | 27.414 s | 30.822 s |

### Verified Classic baseline

Verified `760a797` source (base `6b2494a` plus stack fix), 2,494,992-byte image, SHA-256 `f00775a186e838a20368e133bb18b0d5172b5c0dd83ed948af95b5268ab5ca3b`. A 40 MHz quad PSRAM probe detected zero bytes. All **208 checks** passed with the same RSA leaf and TLS 1.2 `ECDHE-RSA-AES256-GCM-SHA384`. Each run used 20 fresh connections and a settings restore. AP used channel 1 and GPS time, station runs used 2.4 GHz hotspots and NTP.

| Network | Checks | TCP + TLS min / median / max | Settings upload | Total / free / minimum free heap |
| --- | ---: | --- | ---: | --- |
| [AP](tests/https/baseline/classic-ap.json) | 73 passed | 1.830 / 1.992 / 2.013 s | 204 ms, 496 bytes | 257 / 73 / 62 KiB |
| [Untrusted Wi-Fi](tests/https/baseline/classic-untrusted.json) | 73 passed | 1.715 / 1.725 / 1.755 s | 177 ms, 716 bytes | 257 / 77 / 65 KiB |
| [Trusted Wi-Fi](tests/https/baseline/classic-trusted.json) | 62 passed | 1.708 / 1.726 / 1.756 s | 172 ms, 716 bytes | 257 / 74 / 62 KiB |

### Verified Pro baseline

On 2026-12-18, the Pro with an ESP32-D0WDQ6 revision 1 passed **208 checks** on its installed `v0.22-dev` firmware with Arduino 2.0.17 and ESP-IDF `v4.4.7-dirty`. The running slot was `app` and its ELF SHA-256 prefix was `d49c2ef5e099ea6c69e97cfc`. Each run used 20 fresh connections, the same pinned RSA leaf, TLS 1.2 with `ECDHE-RSA-AES256-GCM-SHA384`, and a settings restore.

| Network | Checks | TCP + TLS min / median / max | Settings upload | Total / free / minimum free heap |
| --- | ---: | ---: | ---: | ---: |
| [AP](tests/https/baseline/pro-ap.json) | 73 passed | 1.895 / 1.958 / 2.015 s | 203 ms, 718 bytes | 258 / 73 / 61 KiB |
| [Untrusted Wi-Fi](tests/https/baseline/pro-untrusted.json) | 73 passed | 1.726 / 1.739 / 1.755 s | 190 ms, 719 bytes | 258 / 79 / 67 KiB |
| [Trusted Wi-Fi](tests/https/baseline/pro-trusted.json) | 62 passed | 1.723 / 1.741 / 1.780 s | 174 ms, 718 bytes | 258 / 79 / 66 KiB |

Both station runs used the same temporary 2.4 GHz WPA2 hotspot on channel 6. The OBS AP used channel 1. The first successful pinned TLS probe followed reset by 32.229 s on untrusted Wi-Fi, 34.121 s on trusted Wi-Fi and 17.445 s on AP. The AP time includes host association. The runs reused the installed certificate and did not record cold key generation or clock source. The original settings and TLS identity matched after restore and reboot.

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

### SDK differences

The Arduino ESP32 2.0.17 probe uses the [production SDK](#legacy-build-baseline), Mbed TLS 2.28.7 and `cacert_pem` / `cacert_len` for the listener leaf. Its `app_main` skips NVS initialization to keep PHY calibration in RAM. ESP-IDF 6.0.1 uses PSA Crypto and `servercert` / `servercert_len`.

### Shared credential backend

Classic ESP32-D0WDQ6 v1.0 and Pro revision 1.1 ran the [shared backend](src/utils/httpsCredentials.c) at 160 MHz on AP channel 1. Both SDKs served the original disposable RSA certificate, matched TLS leaves to `/cert`, rejected three invalid RSA uploads and passed P-256 checks. All 524,288 bytes outside `ota_0` matched the backup after each probe boot. Classic also passed full flash verification after restoration.

Median TCP + TLS time in ms over five fresh connections per identity on each board follows. Pro ran without PSRAM.

| Report | Arduino 2.0.17 P-256 / RSA | ESP-IDF 6.0.1 P-256 / RSA |
| --- | ---: | ---: |
| [Classic](tests/https/baseline/classic-shared-credentials.json) | 2,448 / 2,823 | 1,007 / 1,581 |
| [Pro](tests/https/baseline/pro-shared-credentials.json) | 2,593 / 2,857 | 997 / 1,578 |

Arduino handshakes took longer on both boards. Measure the integrated server before setting latency and heap limits.

### Earlier probe measurements

These runs predate the shared backend. Retain them for comparison with future memory measurements. The heap and stack columns give the lowest observed values across both identities.

| Earlier run | P-256 key generation | Free internal heap | HTTPS task stack headroom |
| --- | ---: | ---: | ---: |
| [Arduino](tests/https/baseline/arduino-rev1.json) | 642 ms | 54,844 bytes | 6,504 bytes |
| [ESP-IDF 6](tests/https/baseline/native-rev1.json) | 1.686 ms | 158,240 bytes | 6,956 bytes |

Measure key generation separately from the full DER round-trip. In the earlier ESP-IDF 6 run, serialization, signing, parsing and verification took an additional 1.11 s.

## P-256 validity

[The policy](src/utils/httpsValidity.cpp) uses UTC calendar seconds. With a set clock, issue from the current second through the same time 824 days later. The end second is inclusive. Reject malformed dates. Calendar addition avoids overflowing a 32-bit Unix timestamp when the end falls beyond January 2038. It does not extend the range of the device clock itself.

For first provisioning without a clock, both OBS and the persistence probe use January 1 at 00:00 UTC of the year before the firmware build through January 1 at 00:00 UTC nine years after the build year. This ten-year window follows the build instead of ending in 2030. An old build can still issue an expired leaf. Test this longer window separately on target browsers before release. The RAM handshake benchmark keeps fixed dates for reproducibility.

The native `/about` page uses the device clock only to report P-256 validity. When the clock is unset, it shows `Clock not set`. After a correction, refresh the page to evaluate the same leaf again. The warning starts exactly 30 days before expiry. Check the clock first if the certificate is expired or not yet valid. Plan explicit renewal with a set clock when the warning appears or the corrected time lies outside the interval. Verify the new fingerprint and update saved trust after replacement. Clock changes, reboots and warning thresholds never rotate keys or change the selected slot. To renew, select the P-256 checkbox in Security and save. This restarts OBS.

**2026-12-18 AP check.** Classic and Pro passed all 48 authenticated and unauthenticated route checks with disposable P-256 and existing RSA certificates across reboots. Classic showed the 30-day warning for a short-lived EC leaf and then `Clock not set` for the same leaf after reboot. Pro showed the unset clock on both boots. RSA had no extra status row. SPIFFS remained byte-identical in each case. Both boards booted normally after NVS and SPIFFS restoration. These fixtures test the display separately from issuance.

Run [the validity tests](tests/https/test_validity.cpp) on the host. They cover unknown time, clock jumps in both directions, leap years, the inclusive endpoints and the renewal threshold.

```sh
c++ -std=c++11 -Wall -Wextra -Werror -pedantic -fsanitize=undefined -fno-sanitize-recover=undefined -Isrc/utils \
  tests/https/test_validity.cpp src/utils/httpsValidity.cpp -o /tmp/obs-https-validity
/tmp/obs-https-validity
```

## Identity retirement

The [store](src/utils/httpsIdentityStore.cpp) distinguishes an absent marker, a positive generation selecting one EC slot and generation zero (`Retired`). Zero persists across reboots. Both loading and ordinary provisioning stop at this marker, even if a downgrade recreated a valid RSA pair. The Delete page offers separate actions to delete the TLS keys or format SPIFFS. Both actions provision a fresh identity and restart OBS.

1. For a confirmed identity deletion or factory reset, stop the listener, clear its key buffers and serialize storage access. Call `retireHttpsIdentity` before resetting settings or formatting SPIFFS. This deliberately discards rollback credentials. Normal migration and rotation preserve them.
2. Commit zero before removing any file. Delete the RSA key and certificate first, then both EC pairs. Missing paths are harmless. On error, report failure and inspect the marker. If the commit did not take effect, the previous selection remains. With zero committed, retry cleanup even if all files appear absent. An ordinary boot never resumes destructive cleanup.
3. For factory reset, preserve `obs_tls/generation=0` while resetting the remaining data. Formatting SPIFFS alone leaves NVS intact. Do not erase NVS first. Deleting files is logical retirement and does not guarantee physical flash erasure.
4. For explicit recovery, provide a fresh P-256 pair to `recoverRetiredHttpsIdentity`. It requires zero and all six paths absent. The store verifies the staged pair before committing generation 1. If activation reports an error, reload before deciding whether to retry. A positive marker may already select the new pair. With zero and leftover files, repeat confirmed cleanup before recovery. Never select a pair by guessing from files.

The [host tests](tests/https/test_identity_store.cpp) inject errors before and after the marker commit, every removal and replacement activation, including short writes. They check both active slots, RSA-only devices, missing activation, I/O errors, retained settings, simulated formatting and downgrade. The model assumes atomic NVS commits. A simultaneous loss of NVS and restoration of old SPIFFS data lies outside this guarantee.

**Pro check, 2026-12-18.** A temporary serial probe required a disposable fixture marker before changing credentials. The fixture held two different P-256 pairs with generation 2 active, placeholder files at the RSA paths and a settings file. Two consecutive retirements succeeded. After cleanup only the fixture marker and settings remained. After reset the probe confirmed ordinary provisioning was blocked, explicitly recovered with a newly generated pair and rebooted again. The new key matched its certificate and differed from both original public keys. Extracted files matched across the last reset. After restoration, all 4 MiB matched the original backup before reset and OBS booted normally. This run exercised the store directly and did not simulate a physical power cut.

### Retirement snapshots

[Generate test images](tools/generate_https_recovery_fixtures.py) separately for each board. The generator works offline and creates private keys. Use a private temporary directory outside the repository. Install `cryptography` in the Python environment. The ESP-IDF 6 wrapper also needs `esp-idf-nvs-partition-gen` (tested with 0.4.0). Adjust the package paths for the installed SDK.

```sh
packages="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages"
work=$(mktemp -d)
python3 tools/generate_https_recovery_fixtures.py "$work/cases" \
  --mkspiffs "$packages/tool-mkspiffs/mkspiffs_espressif32_arduino" \
  --nvs-generator "$packages/framework-espidf/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
```

Use the serial `https-persistence` probe with a verified [full backup](#application-only-hardware-acceptance). On disposable data, follow `cases.json` in order. Each entry names the NVS and SPIFFS images and expected serial output. Use the verified OBS layout (NVS at `0x9000`, SPIFFS at `0x3d0000`). Change only partitions whose images differ. Boot once per case, then compare both partitions with the input images before advancing. Restore the original app, NVS and SPIFFS together and verify the full backup before resetting.

| State at boot | Expected result |
| --- | --- |
| Two EC pairs and RSA, generation 2 | Slot 1 fingerprint |
| Same files with generation zero, then each of six successive removals | Retired at all seven boundaries |
| Empty formatted SPIFFS, then a valid RSA pair reintroduced by a simulated downgrade | Retired in both cases |
| Truncated replacement key, complete key alone, complete unpublished pair | Retired in all three cases |
| Same staged files with generation 1 | New slot 0 fingerprint |

**Classic and Pro, 2026-12-18.** Both passed all 14 snapshots with the ESP-IDF 5.1.2 NVS generator. Both partitions remained byte-identical to their inputs after each boot. All 12 retired states per device reported `identity retired, explicit recovery required` without provisioning or selecting a certificate. The two positive controls returned their expected distinct fingerprints. Both full flash backups matched after restoration and both devices booted normally. These snapshots simulate completed storage operations at reset boundaries. Physical power cuts during flash writes remain a separate check.

## SPIFFS persistence tests

When NVS lacks `obs_tls/generation`, [the store](src/utils/httpsIdentityStore.cpp) checks both EC slots before loading RSA or staging a new identity. Any EC file, even empty or oversized, yields `MissingGeneration`. The serial probe reports `EC files present without obs_tls/generation`. Preserve the files and recover from a matching SPIFFS and NVS backup. A complete unpublished pair alone cannot establish which generation was active.

The [host suite](tests/https/test_identity_store.cpp) checks that neither loading nor retrying a commit mutates this state. If a valid marker survives an interrupted rotation, the previous identity remains available and rotation can be retried.

**Classic integrated firmware, 2026-12-19.** With the generation missing, both EC slots were tested individually with a complete P-256 pair or just ten bytes of its private key, each with and without legacy RSA. All eight boots stopped before starting listeners and reported the missing marker. SPIFFS matched each fixture byte for byte. Restoring the matching NVS and SPIFFS images recovered the same fingerprint. The ESP32 Wi-Fi stack also uses NVS, so the integrated run compared SPIFFS and checked activation by its behavior. The serial probe below checks byte identity of both partitions.

**Pro serial probe, 2026-12-18.** After verifying the original RSA fingerprint, the probe provisioned a P-256 pair on disposable data. We saved the matching SPIFFS and NVS images. With an NVS image lacking the marker, we tested each slot with either that complete pair or the first 10 bytes of its key alone, each with and without the original RSA files. All eight boots reported the missing generation. Flash verification after each boot confirmed unchanged SPIFFS and NVS bytes. Restoring the matching images recovered the P-256 fingerprint. The partial files simulated interrupted writes. Physical power cuts remain untested. After restoration, all 4 MiB matched the original backup before reset and the normal OBS boot banner appeared.

Run the storage-independent tests from the repository root. CI runs the same cases with an undefined-behavior sanitizer.

```sh
c++ -std=c++11 -Wall -Wextra -Werror -pedantic -Isrc/utils \
  tests/https/test_identity_store.cpp src/utils/httpsIdentityStore.cpp -o /tmp/obs-identity-store
/tmp/obs-identity-store
```

The fake storage exercises legacy byte preservation, same-algorithm mismatches, bounded reads, partial files, short writes, retry and interruptions before and after each storage mutation. It models matching identities with test bytes. The SDK probes exercise actual DER and key matching.

SPIFFS holds two EC slots. After reopening and validating both staged files, the adapter activates the slot by committing `obs_tls/generation` in NVS. Fake storage treats this commit as atomic. Back up and restore both partitions together. See [SPIFFS](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/storage/spiffs.html) and [NVS](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/storage/nvs_flash.html#security-tampering-and-robustness).

Build the serial probe with `pio run -d tests/https/arduino -e https-persistence`. Use the [application-only upload procedure](#application-only-hardware-acceptance) through candidate boot with a verified full backup. This probe mounts an existing SPIFFS image without formatting. Use a disposable board with either a formatted filesystem and no credentials, or the legacy RSA fixture. At 115200 baud, record the SHA-256 certificate fingerprint printed by the probe. Require matching fingerprints across resets and compare the RSA fingerprint to the original fixture when testing an upgrade. Provisioning writes both SPIFFS and NVS. After boot, compare the affected files and namespaces rather than expecting byte-identical partitions. If the test replaced the device’s data, restore SPIFFS and NVS together from the matching backup. Follow [After testing](#after-testing).

Run the following cases first with fake storage, then on a disposable board with a verified backup. The RAM probe’s unchanged-SPIFFS check applies only to that probe. For persistence tests verify the intended credential changes while preserving all unrelated files. Compare fingerprints, public downloads and settings after each boot. Keep private keys and flash images off Git and CI artifacts.

| Scenario | Expected result |
| --- | --- |
| Upgrade with [legacy RSA files](#generate-a-legacy-upgrade-fixture) | Existing RSA files preserve the fingerprint. After intentional migration, verify the new P-256 fingerprint across reboots. Keep RSA files unchanged for rollback. |
| First boot without credentials | New P-256 pair in SPIFFS, separate from the RSA paths. Reboot preserves the leaf. A second device has a different key. |
| NVS generation lost after EC activation | Remove the marker in a copy. Test each slot with and without old RSA files. Require an explicit error, no RSA fallback and no writes to either store. |
| First EC write interrupted before activation | Repeat with a partial slot and a complete unpublished pair. Require the same error and unchanged data. Test explicit recovery separately from factory reset. |
| Explicit regeneration or deletion | Regeneration changes the fingerprint. Deletion invalidates all saved generations. No retired identity returns after reboot. |
| Short write or reset after each staging, verification, activation and cleanup step | Recover one complete pair or report an error if none exists. Never combine generations. |
| Mount failure, missing half of a pair, short read, oversized or corrupt DER, mismatched keys, full filesystem or failed generation | Report the failure without formatting SPIFFS or overwriting a valid pair. Verify settings survive. |
| Downgrade and upgrade again | Test RSA-only and EC-provisioned devices. Legacy firmware must never read EC bytes as RSA. If it generates RSA, record the temporary fingerprint change. The new firmware must resume the committed EC identity unless explicitly retired. |

### Pro device persistence

On 2026-12-18 the Pro serial probe passed these checks on revision 1.1. The original 4 MiB backup matched after restoration and OBS booted normally.

| Case | Observed result |
| --- | --- |
| RSA reuse and EC provisioning | RSA matched the installed leaf on two boots. Removing the legacy pair from a disposable copy provisioned P-256 once. Its fingerprint survived two resets and unrelated files were unchanged. |
| Interrupted or invalid data | With NVS intact, a partial inactive slot was ignored. Missing, oversized or malformed active keys, mismatched RSA and an unmountable image failed without writes. A full filesystem preserved existing files and NVS. |
| Production startup | `obspro` preserved all 192 KiB of a corrupt, non-erased SPIFFS image. On erased flash it formatted the partition and wrote a readable `/cfg.obs`. |
| Downgrade and re-upgrade | Legacy OBS generated matching RSA files and preserved the EC files. The reinstalled probe resumed the original EC fingerprint with the NVS generation intact. |

The migration test scope excludes physical power cuts. Use the host failure cases and partition snapshots for interrupted writes.

### Persistent HTTPS probe

Build the combined SPIFFS and HTTPS probe with `pio run -d tests/https/arduino -e https-persistent-server`. Use a disposable SPIFFS image and the backup and data checks in [SPIFFS persistence tests](#spiffs-persistence-tests). The persistent probe uses the RAM probe’s SSID and password on the OBS subnet. The RAM probe still defaults to `192.168.4.1`. The persistent probe starts Wi-Fi before initializing NVS, configures `172.20.0.1` and reads the active interface address. Confirm the serial AP address precedes provisioning. With empty storage the probe generates P-256 using this address, Wi-Fi entropy and the [offline UTC window](#p-256-validity). Existing credentials take precedence. It unmounts SPIFFS and deinitializes NVS before starting the listener. It keeps both DER buffers until the final listener shutdown.

Connect to the test AP and run the client before and after a board reset. Use `--persisted RSA` for a disposable legacy RSA pair. Override the expected IPv4 address with `--host` if the test subnet changes. For P-256, require the exact IP and `obs.local` SANs, successful name validation for both, and rejection of an incorrect name. The client connects by IP, so this does not exercise DNS resolution. Compare the reported UTC dates to the firmware build year on first provisioning.

```sh
python3 tools/check_native_https.py --persisted P-256
```

Save each JSON report separately. The client pins the first leaf of each run independently. Compare both SHA-256 values with each other, the serial output and the original certificate DER. The client matches the peer to `/cert`, opens a second connection while the first is idle, checks that the first connection still works, and verifies three listener restarts. Confirm the restart count in the serial log. Follow [After testing](#after-testing).

**OBS subnet, 2026-12-18.** With the 838,960-byte probe, Classic and Pro each reused the installed RSA pair twice. On disposable SPIFFS with only a settings fixture, both reported the active AP address before generating P-256. The public keys differed between devices. The UTC validity window ran from January 1, 2025 through January 1, 2035 at midnight UTC. Both devices passed name verification for `obs.local` and `172.20.0.1` and rejected `other.invalid`. The P-256 leaf matched the key in SPIFFS, serial fingerprint, TLS peer and download across reboots. Settings were preserved. Reusing either identity left SPIFFS and NVS byte-identical. All eight runs passed the two-client checks and three listener restarts per run. Both complete flash images matched their backups after restoration and both devices booted normally.

**Earlier SDK subnet check.** On the Pro ESP32 revision 1.1, the 837,504-byte production SDK probe provisioned P-256 on the first boot and presented the same TLS leaf after a board reset. The leaf matched the SPIFFS certificate and `/cert`. The two RSA boots presented the disposable input certificate byte-for-byte, and SPIFFS and NVS matched their pre-boot images. On all four boots, a TLS client remained connected while a second client opened a connection and fetched `/cert`. The idle client then completed its request on the original socket. Serial confirmed all twelve listener restarts, with the same leaf after each restart.

The minimum free internal heap was 18,636 bytes in the P-256 runs and 10,052 bytes in the RSA runs. Between the first and third listener stops on each boot, free internal heap immediately after shutdown fell by 440–460 bytes. Three cycles cannot establish a leak. After restoration, the complete 4 MiB flash matched the original backup and serial confirmed the original firmware boot.

## First integration check

Build the configuration server for Classic and Pro.

```sh
pio run -e obs -e obspro
```

Select one board for the [application-only upload](#application-only-hardware-acceptance). Enter configuration mode over USB serial and wait for `Native HTTPS ready on port 443`. This build serves `/about` and `/cert` over HTTPS. Open `https://<device-ip>/about` directly.

1. Without a PIN or with an incorrect PIN, both HTTPS routes must return 401 with the OBS challenge.
2. Pin the saved pre-upgrade public certificate before sending the PIN. With the correct PIN, verify that `/about` renders and its SHA-256 fingerprint matches the TLS peer and the downloaded `/cert`.
3. Reboot and repeat the two route checks. Compare both DER files with the pre-upload backup.

Repeat on disposable copies of SPIFFS and NVS with the following fixtures. Preserve the RSA pair during EC tests. Use a distinct test key per board. Compare SPIFFS after each case and restore the original SPIFFS and NVS images together.

| SPIFFS fixture | NVS activation | Expected result |
| --- | --- | --- |
| RSA only | Absent | Six requests pass with the original certificate before and after reboot. |
| RSA and valid P-256 in slot 0 | `obs_tls/generation` set to 1 | Same requests pass with the EC certificate before and after reboot. |
| Same files | Absent | Serial reports missing generation. OLED shows `TLS marker lost`. |
| No identity files | Absent | Generate P-256 after Wi-Fi starts. Reboot with the committed pair. |
| RSA key and malformed certificate | Absent | OLED shows `TLS load failed`. |

The original read-only build also rejected an empty store. For every error case on the current build, connect to the device AP and require TCP connection refusal on both ports 80 and 443. A connection timeout is inconclusive.

**Read-only listener, 2026-12-18.** Classic and Pro each passed 24 HTTPS checks on temporary AP configurations (six requests per boot, two boots per algorithm). Each board served its own disposable P-256 certificate with the marker set. The same SPIFFS image without activation triggered the missing-generation error. All three failure cases on each board produced the expected serial errors and refused TCP connections on both ports. SPIFFS matched the fixture byte for byte after each case. We restored and verified the original NVS and SPIFFS images and confirmed normal startup with the updated application on both boards.

## Integrated server

Build both standard environments. Use the [application-only procedure](#application-only-hardware-acceptance) and a private, verified backup. Keep the NVS and SPIFFS images together. Restore both after each test series.

1. In configuration mode, compare all four 16-character rows of the OLED SHA-256 value with the TLS peer before entering the PIN. A short press switches between the fingerprint and the network details. Network details return after ten seconds. An authentication challenge displays the PIN.
2. On AP or untrusted Wi-Fi, download the public certificate from `http://<device-ip>/cert` and check its fingerprint with `openssl x509 -in obs.crt -noout -fingerprint -sha256`. Compare with the OLED independently. The HTTP copy alone cannot establish trust. On trusted Wi-Fi use a known backup or inspect the TLS peer before authentication.
3. Run the [baseline](#run-the-configuration-server-baseline) with `--native-checks --restore-backup --parallel-rounds 3` on a disposable AP configuration. The extra checks include SD and updater pages, denied POSTs, a malformed form and an interrupted restore. They compare the configuration before and after the rejected writes. The parallel test opens two fresh connections per round, verifies both complete About responses and samples again after five idle seconds. Each result includes internal memory and the stack low-water mark in bytes. Repeat the baseline on trusted and untrusted Wi-Fi.
4. Save Security with certificate renewal selected. Verify a different P-256 leaf and unchanged RSA files. Remove old saved trust and compare the new fingerprint before trusting the replacement. P-256 covers `obs.local` and the AP address. A changing station IP is intentionally outside the SANs.
5. On test copies only, try Delete TLS keys and Format flash separately. Require a new leaf and removal of the old credentials. Format also resets settings. If a pair cannot be selected, both listeners stay closed. Prefer restoring matching NVS and SPIFFS backups. When the display offers recovery, release the button and hold it again for six seconds to **erase all TLS keys** and provision a new pair.

The native listeners use independent control ports. HTTPS accepts one TLS session at a time and queues concurrent connections in the TCP backlog. It closes the session after the final response chunk, so clients need a fresh handshake per request. A shared lock serializes handlers and the Arduino configuration loop. Multipart requests stream into a bounded parser. Configuration backups are limited to 16 KiB, URL-encoded forms to 8 KiB and 128 fields. Both SD update paths validate a staged image before replacing `/sdflash/app.bin`. A pre-existing `obsnew.tmp` blocks staging. Inspect leftover files before retrying.

### Two-client regression

The first parallel test caused a Pro restart in Arduino `String::move` during template expansion. In-place replacement reduced the peak allocation. A second simultaneous TLS session still exhausted memory during `mbedtls_ssl_setup` on Classic and on a warmed-up Pro. The production SDK allocates two 16 KiB TLS record buffers per session. Queueing the second connection alone still left Classic vulnerable to fragmentation after an interrupted SD download. The Arduino 2.0.17 build now reserves the two [Mbed TLS record buffers](src/utils/httpsRecordBuffers.c) before opening the listeners. They are cleared on return and released after shutdown. The allocator forwards all other sizes and concurrent requests for busy buffers to the normal SDK allocator. Other SDKs keep their own memory management.

Test both a fresh server and a server that has just handled settings, Firefox and SD transfers. Require complete pages, matching certificate fingerprints and no TLS allocation errors or resets in the serial log.

**2026-12-19.** Both boards completed three pairs of parallel requests on a fresh server and three more after 70 AP checks, Firefox and SD operations. Every client received the matching fingerprint. No resets or TLS allocation errors occurred. The range for TCP + TLS over the paired requests was 2.084–5.574 s on Classic and 2.119–5.583 s on Pro, including queueing. Each series ended with one additional request after five idle seconds. The table shows those requests, with memory sampled inside About while TLS was active.

| Device and series | TCP + TLS | Free internal bytes | Largest block in bytes | Minimum free stack in bytes |
| --- | ---: | ---: | ---: | ---: |
| Classic, first | 12.016 s | 52,348 | 47,092 | 6,392 |
| Classic, second | 2.205 s | 51,836 | 45,044 | 5,976 |
| Pro, first | 2.218 s | 60,716 | 57,332 | 6,356 |
| Pro, second | 2.204 s | 58,196 | 51,188 | 5,968 |

The 12-second Classic connection succeeded. Its delay remains unexplained. These two samples per board cannot establish long-term memory stability or quantify free memory after shutdown. The Classic SD test interrupted a download, then compared SHA-256 on two complete 105,100-byte downloads of `/current_14d.alp`. The hashes matched. Pro lacked that fixture. Both boards rejected incomplete and invalid SD uploads and removed the staged file.

### Listener shutdown measurements

A temporary diagnostic build replaced the renewal and reboot step with a stop, a five-second pause and a restart using the same P-256 identity. Each of three AP cycles included two concurrent About requests and a follow-up request. The table gives free internal 8-bit heap in bytes. The two shutdown samples matched in every cycle.

| Board | Cycle | Before stop | Stopped and five seconds later | Restarted | Largest block while stopped |
| --- | ---: | ---: | ---: | ---: | ---: |
| Classic | 1 | 56,344 | 128,448 | 64,996 | 61,428 |
| Classic | 2 | 55,644 | 127,776 | 64,320 | 61,428 |
| Classic | 3 | 54,732 | 126,856 | 63,380 | 61,428 |
| Pro | 1 | 61,780 | 133,916 | 70,440 | 65,524 |
| Pro | 2 | 60,872 | 133,008 | 69,532 | 65,524 |
| Pro | 3 | 59,812 | 131,948 | 68,472 | 65,524 |

Between cycles 1 and 3, free memory after shutdown fell by 1,592 bytes on Classic and 1,968 on Pro. The largest free block stayed constant. Three cycles cannot distinguish transient network allocations from persistent growth. Minimum HTTPS task stack headroom across the paired requests was 6,368 and 6,472 bytes respectively. Both boards served the same certificate after the third restart. Production firmware reboots after renewal.

### Hardware run on 2026-12-19

Classic ESP32-D0WDQ6 revision 1 without PSRAM and Pro revision 1.1 used PlatformIO Espressif32 6.9.0, Arduino 2.0.17 and ESP-IDF 4.4.7 at 240 MHz. USB resets kept power connected. The isolated WPA2 station tests used a temporary 2.4 GHz hotspot on channel 6. Tests used disposable PINs and Wi-Fi settings.

Each device passed 154 RSA baseline checks (55 AP, 55 untrusted and 44 trusted, with two handshake samples per mode). Including the additional routes and form checks, the respective totals were 68, 62 and 51 per device. The Pro station timeout observed on the earlier read-only server did not recur. Its two trusted station TCP + TLS samples were 1.984 and 2.003 seconds. All six authentication, About and PEM checks passed again after reboot. These samples are too few to rule out intermittent timeouts.

Both devices passed RSA reuse, P-256 first provisioning and reboot, renewal, deletion and format on disposable images. The four fingerprint lines sent to the OLED matched the TLS certificate, About and PEM download. The serial comparison cannot establish physical legibility. Malformed RSA left SPIFFS byte-identical and refused TCP connections on both ports. Renewal preserved both RSA files byte for byte. Deletion and format each produced a new P-256 pair without RSA files.

With P-256, each device passed 171 baseline checks, including three fresh handshake samples per mode. The same leaf survived the change from AP to both station networks. In station mode `obs.local` resolved to the device and validated. The numeric station IP failed name verification as expected. Renewal on trusted Wi-Fi shut down the servers, wrote a different certificate to slot 1 and preserved the original slot 0 certificate on both devices.

| Board | Network | Checks | Median TCP + TLS | Free / minimum heap |
| --- | --- | ---: | ---: | ---: |
| Classic | AP | 70 | 2.209 s | 62 / 47 KiB |
| Classic | Untrusted | 56 | 2.028 s | 68 / 54 KiB |
| Classic | Trusted | 45 | 2.054 s | 68 / 53 KiB |
| Pro | AP | 70 | 2.178 s | 66 / 52 KiB |
| Pro | Untrusted | 56 | 2.119 s | 73 / 58 KiB |
| Pro | Trusted | 45 | 2.117 s | 74 / 59 KiB |

The builds with queued TLS connections measured 2,279,280 bytes on Classic (SHA-256 prefix `53dba479f82d2f`) and 2,276,912 on Pro (`b0387dd44d4dc1`). The 256,912-byte Classic flashApp v0.3.111 and 215,488-byte Pro flashApp v0.2.82 fit the 262,144-byte helper slot. The Classic RSA route run preceded the final SD staging and instrumentation changes. Both application-only uploads verified the 524,288 bytes outside the application slot before boot.

| Cold AP boot | P-256 generation and storage | Listener ready after reset |
| --- | ---: | ---: |
| Classic, erased SPIFFS | 1.759 s | 12.366 s |
| Pro, settings only | 1.553 s | 6.796 s |

These are single observations from the firmware log. The starting storage and GPS state differ.

On Classic, a non-erased corrupt SPIFFS partition stayed byte-identical. An erased partition received readable settings and a P-256 pair. Downgrading the application alone to the legacy default at `2f89221` generated a separate RSA pair. Reinstalling the native application selected the original P-256 fingerprint. The settings and both EC files were unchanged.

## Local CI and CodeQL

On 2026-12-19 the host suites, the four PlatformIO probes, revision and partition checks, both isolated production builds and twelve offline upload tests passed. CodeQL 2.27.7 reported no results in the default C++ or Actions code scanning suites after workflow permissions were narrowed. The build jobs have read access. Only the draft-release job on a push to main can write repository contents. Local actionlint and a six-file release staging check passed. The hosted workflows, SonarCloud and release publication were outside the local run.

## Checks during migration

[CI](.github/workflows/ci.yml) builds both variants and the probes and runs host and [upload checks](#offline-upload-checks). Keep `platformio ci` independent of the checkout’s `tools/` directory via [the extra configuration](tools/upload-app-only.ini).

- With storage changes, keep the missing-generation, retirement and UTC boundary tests passing.
- With each handler group, check the relevant [route matrix](#legacy-route-baseline) entries. Denied requests must leave settings unchanged and disclose no protected content.

## Browser compatibility

**Firefox 162.0 on Ubuntu 26.04.1 LTS, 2026-12-19.** On each device, headless WebDriver reported `insecure certificate` on first use of `https://172.20.0.1/about`. In a separate temporary profile with the verified test certificate imported into NSS, authenticated About loaded with certificate verification enabled. This covered both clock-based and build-year P-256 validity. The profiles were removed. The TLS client separately verified `obs.local`, the AP IP, wrong-name rejection and unrelated trust rejection.

Test the integrated P-256 server in Safari on iOS, Chrome on Android and Firefox on desktop. Record browser and OS versions, URL and exact warnings.

- Try the actual AP IP and the advertised Wi-Fi hostname. Verify each supported address appears in the appropriate IP or DNS SAN. Check name resolution separately. Record what happens when opening the station IP directly.
- Record first use without configured trust. A self-signed leaf can trigger a trust warning. Where supported, configure trust after verifying the OLED fingerprint and retry with full validation. Require correct names and dates. A warning bypass does not count as successful validation.
- After intentional RSA replacement, verify that the old pin fails and the new fingerprint matches the TLS peer, OLED, About and `/cert`. Repeat after reboot.

## Classic update follow-up

Both multipart uploads returned success on 2026-12-19. The test log was interrupted before the reboot check. On reconnection, a fresh 4 MiB flash backup verified against the device. OTA metadata selected `ota_0` and About reported the running partition as `app`. The 2,279,280-byte application matched the local build byte for byte. The 256,912-byte flashApp identified itself as v0.3.111. Both embedded SHA-256 digests verified.

The saved configuration contained no temporary station network. The RSA certificate in SPIFFS matched the serial OLED output, TLS peer, About and PEM download. Six HTTPS checks passed, including denial of missing and incorrect credentials on About and the certificate route. The earlier host backup was lost, so the original settings and NVS could not be compared byte for byte.

Both SD images were downloaded and saved privately. The active update file `/sdflash/app.bin` matched the running build. The earlier 2,494,992-byte image remained at `/ob7da30.tmp` with SHA-256 `f00775a186e838a20368e133bb18b0d5172b5c0dd83ed948af95b5268ab5ca3b`. Neither staging file (`obsnew.tmp`, `obsold.tmp`) was present. The follow-up used the installed firmware and left both SD files in place.

The final normal boot loaded the configuration and set the clock from GPS. No restart or configuration server startup occurred during 35 seconds of observation. GPS logged three ACK overruns and a failed send of `0x2406`. This check did not verify a position fix or a recorded ride.

## Hardware release checklist

Run these checks on the integrated firmware before release. Include Classic **ESP32-D0WDQ6 revision 1 without PSRAM** and Pro. Record the commit, toolchain, board, CPU frequency, clock and network conditions.

- [x] Run the [baseline](#run-the-configuration-server-baseline) for RSA and P-256 in all three network modes. Check certificate names, wrong-name and unrelated-trust rejection. Compare the OLED input, TLS peer, About and PEM fingerprints.
- [x] Exercise [persistence](#spiffs-persistence-tests) with host failure injection, [retirement snapshots](#retirement-snapshots), Classic erased and corrupt storage, downgrade, re-upgrade and identity recovery. Physical power cuts are excluded.
- [x] Measure cold generation, boot time and TLS latency. Repeat simultaneous requests before and after SD operations and sample memory after a fixed delay.
- [x] Interrupt and retry the Classic SD transfer, compare hashes and check partial upload cleanup on both devices. Verify both installed helpers fit `ota_1`.
- [x] Compare [memory](#listener-shutdown-measurements) immediately after listener shutdown and five seconds later across repeated starts.
- [x] Check [multipart responses and subsequent Classic operation](#classic-update-follow-up).
- [ ] Verify successful helper and application updates by URL on a recoverable device, including reboot and configuration checks.
- [ ] Inspect the OLED physically, including PIN, fingerprint and recovery prompt. Verify the short tap and the deliberate six-second hold with a disposable invalid store.
- [ ] Complete [browser tests](#browser-compatibility) on iOS Safari and Android Chrome. Check desktop Firefox over station Wi-Fi and after certificate replacement.
