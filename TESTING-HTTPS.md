# Automated tests for the native HTTPS migration

The [migration checklist](TODO-HTTPS.md) starts with the configuration server in the existing firmware. Run the same baseline client against the replacement where behavior should match.

## Verify the OBS flash layout

Both native build paths use the production [partition CSV](src/sd-partition-table.csv). To regenerate clean configurations, run the commands below from the repository root with ESP-IDF v6.0.1 activated. Save any local edits to the generated `sdkconfig` files before removing them.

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
```

Clean native builds produced byte-identical 3,072-byte partition tables matching the CSV and both rebuilt production variants. Both generated ESP-IDF configurations select a custom table at `0x8000` and 4 MiB flash. The table SHA-256 is `de21d7594719a129d527a16d37e4747f63d48b24590e265a6c4f1d758b243ac9`. The check decoded every entry, validated flash bounds, and rejected the ESP-IDF factory layout. The [CI checks](.github/workflows/ci.yml) repeat the checks on the PlatformIO artifacts.

The checker also compares each decoded entry with the released layout independently of the CSV. The negative tests generate matching CSV and binary pairs with `flashApp` removed, NVS or OTA metadata moved, SPIFFS resized, or the NVS encryption flag set. They also check that the application and bootloader each fail at one byte beyond their reserved space.

| Label | Type | Subtype | Offset | Size | Flags |
| --- | --- | --- | ---: | ---: | --- |
| `nvs` | data | nvs | `0x9000` | `0x5000` | none |
| `otadata` | data | ota | `0xE000` | `0x2000` | none |
| `app` | app | ota_0 | `0x10000` | `0x380000` | none |
| `flashApp` | app | ota_1 | `0x390000` | `0x40000` | none |
| `spiffs` | data | spiffs | `0x3D0000` | `0x30000` | none |

Inspect PlatformIO's actual uploader inputs with `pio run -d tests/https -e https-idf -t envdump`, and inspect `tests/https/build/flash_args` and `tests/https/build/app-flash_args` for direct ESP-IDF. The resolved PlatformIO `UPLOADCMD` uses esptool `write_flash`, and its `UPLOADERFLAGS` and `ESP32_APP_OFFSET` give the same four offsets as the direct build's full `write-flash` command.

| Offset | PlatformIO full upload | Direct ESP-IDF full flash |
| ---: | --- | --- |
| `0x1000` | `bootloader.bin` | `bootloader/bootloader.bin` |
| `0x8000` | `partitions.bin` | `partition_table/partition-table.bin` |
| `0xE000` | `ota_data_initial.bin` | `ota_data_initial.bin` |
| `0x10000` | `firmware.bin` | `obs_https_test.bin` |

### Application-only hardware acceptance

Use a recoverable, unencrypted ESP32-D0WDQ6 revision 1 without PSRAM that is already running OBS with disposable settings and a legacy certificate. Confirm the installed bootloader is a known compatible OBS bootloader. Record the authenticated `/about` page showing `Current Partition` as `app`. Confirm the bootloader selects `ota_0` from the boot log or, for a quiet bootloader, by checking the boot selection in `otadata`. Save the settings and the public certificate fingerprint for comparison. Stop if the layout or active slot differs or if you cannot confirm the boot selection.

With esptool 5.3.0 and the serial monitor closed, save and verify the full backup in a private directory. Use the actual serial port in place of `/dev/ttyUSB0`. Run the remaining commands in the same Bash session. `--after no-reset` keeps the device in the loader during the backup and flash operations.

```bash
set -e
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

Reset and capture serial at 115200 baud. Require revision v1.0, PSRAM disabled, and both `Running partition` and `Configured boot partition` reporting `app`, subtype `0x10`, at `0x010000`. Close the monitor and read back 4 MiB. Compare the bytes before and after the application slot, including the bootloader, table, NVS, OTA metadata, `flashApp` and SPIFFS. Investigate any difference before continuing the test.

```bash
"${esp[@]}" read-flash 0x0 0x400000 "$backup/candidate.bin"
test "$(wc -c < "$backup/candidate.bin")" -eq "$((0x400000))"
cmp -n "$((0x10000))" "$backup/before.bin" "$backup/candidate.bin"
cmp -i "$((0x390000))" "$backup/before.bin" "$backup/candidate.bin"
"${esp[@]}" write-flash 0x10000 "$backup/original-app.bin"
"${esp[@]}" verify-flash 0x10000 "$backup/original-app.bin"
```

Reset into OBS and confirm normal boot, settings and the original TLS fingerprint. Exercise an update through the existing `flashApp` with a known-good OBS image, then confirm normal OBS boot and the fingerprint again. Record results here before resuming on-device TLS work. Keep the flash backup, settings and unredacted logs private.

### Revision 1 application-only test run

The first preflight on `/dev/ttyUSB0` identified the ESP32-D0WDQ6 revision v1.0 and 4 MiB flash. The table at `0x8000` contained ESP-IDF's `nvs`, `phy_init` and `factory` entries. The byte comparison against the OBS table failed, so that attempt stopped before any flash write.

After the owner confirmed the board was disposable, a full read at 460800 baud and `verify-flash 0x0` saved and verified the factory configuration in a private directory. The explicit provisioning command below erased the disposable board once and installed the Classic build from commit `6b2494a` with Arduino's `boot_app0.bin` and the [official flashApp v0.3.111](https://github.com/openbikesensor/OpenBikeSensorFlash/releases/tag/v0.3.111). Esptool confirmed the 256,912-byte `flash.bin` was a valid ESP32 image for project `OpenBikeSensorFlash`. Its SHA-256 was `bd7536e68e225aadf0607b51c47ccd9dd42b40a84fde42bee5ca34c8a35cd351`.

```bash
esp=(python -m esptool --chip esp32 --port /dev/ttyUSB0 --baud 460800 --after no-reset)
obs=.pio/build/obs
ota="$HOME/.platformio/packages/framework-arduinoespressif32@3.20017.241212+sha.dcc1105b/tools/partitions/boot_app0.bin"
images=(0x1000 "$obs/bootloader.bin" 0x8000 "$obs/partitions.bin" 0xe000 "$ota"
        0x10000 "$obs/firmware.bin" 0x390000 "$backup/flash.bin")
"${esp[@]}" write-flash --erase-all --flash-size 4MB "${images[@]}"
"${esp[@]}" verify-flash --flash-size 4MB "${images[@]}"
```

The initial OBS boot generated a new RSA-2048 legacy certificate and started the configuration server in AP mode. On the following boot, authenticated `/about` reported `app`, `flashApp` v0.3.111 and an SD card. The TLS leaf and authenticated `/cert` matched. The test recorded `/settings/backup.json` privately and pinned TLS fingerprint `1eb256f3d07532705d3c96429b6a06f938dcbb8a2719ed4707cbe1d179afbf57`.

A second 4 MiB `read-flash 0x0 0x400000` backup captured the provisioned OBS installation. `verify-flash 0x0` matched its digest. The backup matched the expected bootloader, partition table, OBS application and `flashApp` binaries. The CRC-checked OTA record selected `ota_0` with sequence 1 and legacy state `0xffffffff`.

| Protected partition | SHA-256 before the application-only swap |
| --- | --- |
| `nvs` | `94c13948b459a0dbea3fb2d515bfd7e2d8acb1537a53732e17f94a1d482fbfac` |
| `otadata` | `f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0` |
| `flashApp` | `59c7ad9398f93b369b2c63b8a2e7e40f6c6a9e7010f59d9d0285838bb9b6ba88` |
| `spiffs` | `2fd717893291191ae4df3034a181ea5ff8d14d2da55bcb9e3e4bdc048256db8f` |

`write-flash 0x10000 tests/https/.pio/build/https-idf/firmware.bin` and `verify-flash` targeted only the application. The original OBS bootloader launched the PlatformIO app. The boot log listed internal DRAM, D/IRAM and IRAM regions.

```text
I (186) obs_https_test: ESP-IDF 6.0.1, ESP32 revision v1.0, PSRAM disabled
I (186) obs_https_test: Running partition: app (subtype 0x10 at 0x010000)
I (186) obs_https_test: Configured boot partition: app (subtype 0x10 at 0x010000)
I (196) main_task: Returned from app_main()
```

After the candidate boot, the run read only the regions outside the app slot. Both comparisons matched byte for byte, covering the bootloader, table, NVS, OTA metadata, `flashApp` and SPIFFS.

```bash
"${esp[@]}" read-flash 0x0 0x10000 "$backup/candidate-prefix.bin"
"${esp[@]}" read-flash 0x390000 0x70000 "$backup/candidate-suffix.bin"
dd if="$backup/obs-before.bin" of="$backup/obs-prefix.bin" bs=4096 count=16 status=none
dd if="$backup/obs-before.bin" of="$backup/obs-suffix.bin" bs=4096 skip=912 count=112 status=none
cmp "$backup/obs-prefix.bin" "$backup/candidate-prefix.bin"
cmp "$backup/obs-suffix.bin" "$backup/candidate-suffix.bin"
```

Restoring `0x380000` bytes from the original backup to `0x10000` passed `verify-flash`. Only the application slot was restored. OBS booted into configuration mode, authenticated `/about` reported `app`, the settings JSON matched, and the original TLS leaf matched both the peer certificate and the authenticated `/cert` download.

The initial legacy updater attempts failed. An authenticated HTTPS `POST /updatesd` with multipart field `upload` triggered a `loopTask` stack overflow and OBS rebooted before selecting `flashApp`. An authenticated form `POST /updateSdUrl` with `downloadUrl` pointing to an isolated local HTTPS server and `unsafe=1` reached the download path. The first transfer hit a short SD write. With the source paced at 4,096 bytes per 35 ms, OBS reported receiving all 2,494,928 bytes, then rejected the checksum and redirected to `/`. Authenticated `GET /sd?path=/sdflash/app.bin` read back only the first 1,015,808 bytes of the source image. `flashApp` was present and verified in flash, but neither staging attempt selected it. The restored OBS settings and TLS fingerprint still matched after these attempts.

The test removed the partial `app.bin` through `/deleteFiles` and confirmed it was absent from both `/sdflash` and `/trash`. Final `verify-flash` checks at `0xE000`, `0x10000` and `0x390000` matched the pre-swap OTA metadata and both application slots. The board was reset into normal OBS boot mode.

#### Retry with a spare SD card

The owner inserted a known-good spare SD card. The ESP32 and SD interface still used the same breadboard and loose jumper wires. The retry used the same 2,494,928-byte Classic image and authenticated `POST /updateSdUrl` against the isolated HTTPS source. The stage file was absent before the first attempt.

| Source pacing | OBS result | SD readback |
| --- | --- | --- |
| 4,096 bytes every 35 ms | Short SD write, then checksum rejection | 142,336 bytes matching the start of the image |
| 4,096 bytes every 150 ms | OBS reported the full transfer, then rejected the checksum | 2,330,624 bytes matching the start of the image |
| 4,096 bytes every 275 ms, planned | OBS printed its startup banner but did not reach configuration-server startup within 60 seconds. No upload ran. | No file staged |

The settings and TLS fingerprint still matched after the URL attempts. The test removed the verified partial staging file before the third boot. `flashApp` was never selected. Final `verify-flash` checks at `0xE000`, `0x10000` and `0x390000` matched the pre-swap OTA metadata and both application slots. The ESP32 was then reset. The breadboard wiring may have contributed to the failures, but the cause remains unverified.

A repeat boot with the same wiring again printed the OBS startup banner and stopped producing serial output before the configuration server started. The updater test timed out after 60 seconds. No upload or flash write ran on this repeat.

#### Retry after the wiring change

OBS reached configuration mode and reported an SDHC card. The same 2,494,928-byte Classic image was served over isolated HTTPS at 4,096 bytes every 275 ms. The authenticated `POST /updateSdUrl` validated the staged file and returned `302` to `/reboot`. The authenticated `GET /reboot` started `flashApp` v0.3.111 from `ota_1`. `flashApp` mounted the SD card, verified `/sdflash/app.bin` and flashed it to the existing `0x380000`-byte `ota_0` partition. Serial then showed a normal boot into `OBS/v0.23-dev`.

```text
I (289) flash-sd: Running partition: flashApp
I (3919) flash-sd: File check valid.
I (3979) flash-sd: Will flash from SD card.
I (21299) flash-sd: Flash from SD card done.
```

The host timed out reading the `/reboot` response body after OBS restarted. Serial captured the full updater run, and a separate authenticated HTTPS check after reboot confirmed `Current Partition` was `app` and that the settings JSON, TLS peer fingerprint and `/cert` all matched the pre-update baseline. A final esptool `read-flash 0xE000 0x2000` confirmed `ota_0` was selected with OTA sequence 3. `verify-flash` matched the production table at `0x8000`, the uploaded Classic image at `0x10000` and the original `flashApp` slot at `0x390000`. The board was reset into normal OBS boot mode.

The hardware acceptance check passed through the firmware URL updater.

#### Multipart firmware upload stack fix

Both multipart handlers allocated an 8 KiB transfer buffer on the Arduino `loopTask` stack, which is itself 8 KiB on this build. The handlers now allocate the buffer on the heap for the request and return HTTP 503 if allocation fails. The SD uploader releases the buffer before checking the staged image's checksum. `pio run -e obs -e obspro` passed. Xtensa disassembly of the Classic build showed 336-byte and 288-byte local stack frames for `/updatesd` and `/updateFlash` respectively.

The retest used the rewired ESP32-D0WDQ6 revision 1 on `/dev/ttyUSB0` and the SDHC card from the successful URL update. Esptool first verified the existing partition table, OTA data and both app slots. Installing the fix used `write-flash 0x10000 .pio/build/obs/firmware.bin` followed by `verify-flash` at the same address. The fixed Classic image was 2,494,992 bytes with SHA-256 `f00775a186e838a20368e133bb18b0d5172b5c0dd83ed948af95b5268ab5ca3b`.

Over the OBS access point, a client pinned the existing TLS leaf and sent an authenticated `POST /updatesd` with a `multipart/form-data` file field named `upload` and a `Content-Length` covering the full form. The client paced the file at 4,096 bytes every 200 ms. OBS returned HTTP 200 with `Upload ok, will reboot!`. The upload completed with no `loopTask` stack overflow. The serial log showed the updater validating the staged file and writing the application.

```text
I (290) flash-sd: Running partition: flashApp
I (4000) flash-sd: File check valid.
I (21470) flash-sd: Flash from SD card done.
```

OBS rebooted normally. Authenticated `/about` reported `app`, the settings JSON matched the baseline, and `/cert` and the TLS peer certificate matched the original fingerprint. `read-flash 0xE000 0x2000` confirmed `ota_0` with OTA sequence 5. Final `verify-flash` checks matched the production table at `0x8000`, the uploaded image at `0x10000` and the original updater slot at `0x390000`. The board was reset into normal OBS boot mode. The device retest covered `/updatesd`. Build and disassembly checks covered `/updateFlash`.

## Run the configuration server baseline

Use Python 3, a dedicated OBS with disposable settings, and a client on an isolated Wi-Fi network. Boot the OBS into configuration mode. Save its public certificate as `obs.crt` from the device's download page on the isolated setup, or use a previously verified copy. Reuse that copy across warm reboots. The runner compares the TLS leaf to this file before sending the PIN, then compares the leaf with the certificate the firmware serves from `/cert`.

The current firmware can also enter configuration mode over USB serial at 115200 baud. Reset the ESP32 and send the single byte `I` during startup, after the application has initialized serial and before it checks for configuration mode. The confirmation is `IMPROV char detected on serial, will start in server mode.` Use the IP printed when Wi-Fi connects or when the access point starts.

```sh
python3 tools/https_baseline.py 172.20.0.1 --network ap --cert obs.crt \
  --firmware "$(git rev-parse --short HEAD)" --board 'Classic ESP32-D0WDQ6 rev 1' \
  --samples 20 --http-opt-in > baseline-ap.json
```

Repeat with `--network untrusted` and `--network trusted` on Wi-Fi networks configured with the corresponding Private setting. Enter the disposable device PIN at the prompt. The trusted and opted-in cases send the PIN over HTTP on the isolated network. Use `--http-opt-in` in the AP and untrusted cases to check the full transition. Reboot after each opt-in run to restore the initial listener state.

- Use `--sd-fixture /baseline.txt ./baseline.txt` after copying a known file to the SD card. The runner verifies the downloaded bytes.
- Use `--restore-backup` on a disposable device to time a multipart configuration upload. The runner downloads the current configuration into memory, restores it over HTTPS and compares the resulting configuration. This writes settings to the device.
- Retain the JSON and exit status. The report includes expected and actual statuses, request durations, TCP-plus-TLS connection samples, the negotiated protocol and cipher, and the chip and heap fields exposed by `/about`. It includes the public leaf fingerprint and omits the PIN and response bodies. Record network conditions and clock state alongside it.
- Collect a timestamped serial log on cold and warm runs. Measure from reset to the first successful HTTPS connection, and on cold boot measure between `No certificate found in SPIFFS` and `Created new cert.`. Retain the same timing boundaries and sample counts for the candidate. The existing `/about` values provide aggregate heap readings. Record largest free internal block and stack high-water marks separately when instrumentation is available. Redact serial logs before sharing because the legacy firmware logs the PIN.

## Legacy route baseline

These expectations come from [configServer.cpp](src/configServer.cpp) and the resolved HTTPS fork. The runner samples the access policy on read-only pages, a denied settings POST, an unknown path and a wrong method. Run operations that reboot the device, modify storage or contact the portal separately on a disposable setup.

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
| Updates | GET `/updateFlash` and `/updatesd` render forms. POST `/updateFlash` and `/updatesd` accept multipart firmware and can return 500 on failure. POST `/updateFlashUrl` redirects to `/updatesd` on failure or `/about` on success. POST `/updateSdUrl` redirects to `/` on failure or `/reboot` on success. |

The legacy source writes an Mbed TLS RSA-2048 private key as DER to `/key.der` and a self-signed X.509 v3 certificate as DER to `/cert.der`. The fork sets SHA-256, serial 1, CA=true with path length 0, and DNS SAN `obs.local`. The subject and issuer contain `CN=obs.local`, `O=openbikesensor.org`, the device ID in OU, a timestamp in L and `C=DE`. The known-clock validity is 824 days, with a fixed 2021–2030 fallback. The [revision 1 measurements](#revision-1-hardware-baseline) confirm the PKCS#1 key encoding and certificate profile for upgrade fixtures.

## Generate a legacy upgrade fixture

With Python 3 and `cryptography` installed, run the [fixture generator](tools/generate_legacy_https_fixture.py) with a new output directory.

```sh
fixture_parent=$(mktemp -d)
python3 tools/generate_legacy_https_fixture.py "$fixture_parent/legacy"
```

The generator writes a fresh RSA-2048 PKCS#1 `key.der` and matching self-signed `cert.der` with the observed legacy profile. It uses a synthetic device ID and fixes the validity window to the dates observed on revision 1. Use a test clock within that window for time-validated handshakes. For upgrade tests, provision the files as `/key.der` and `/cert.der` in disposable SPIFFS storage and compare the stored bytes before and after the upgrade. Keep the generated private key out of the repository and CI artifacts.

## Run the native HTTPS handshake probe

Build `pio run -d tests/https -e https-idf` and follow the [application-only acceptance procedure](#application-only-hardware-acceptance). Use an isolated test board and a disposable [legacy fixture](#generate-a-legacy-upgrade-fixture). The native app keeps the Wi-Fi configuration, PHY calibration results and both identities in RAM.

After serial reports `P-256 ready on port 443`, connect the client to the test AP `OBS-native-HTTPS-test` with passphrase `OBS-disposable-test`. Run the following from the repository root with Python and `cryptography` installed.

```sh
python3 tools/check_native_https.py "$fixture_parent/legacy"
```

The client validates the certificate key type, self-signature, SHA-256 signature algorithm and validity dates. It pins the P-256 leaf from the initial connection and compares the served certificate with `/cert`. It uploads the disposable DER pair through that pinned HTTPS connection. The app parses and checks the pair, stops the EC listener and serves the RSA fixture on the same port. The client trusts the supplied RSA fixture and requires the downloaded certificate and TLS peer leaf to match it byte for byte. It measures five fresh TCP plus TLS 1.2 connections for each identity. Capture the serial log alongside the JSON report for generation time, minimum internal heap and HTTPS task stack headroom.

Restore the original app and confirm its settings, public TLS fingerprint and updater before closing the test.

### Revision 1 native handshake results

On 2026-12-17, the 861,616-byte PlatformIO image booted on an ESP32-D0WDQ6 v1.0 with PSRAM disabled. Esptool confirmed 4 MiB flash, the full backup digest and the known OBS bootloader and updater. An authenticated `/about` and the CRC-checked OTA record confirmed `ota_0` with sequence 5 and state `0xffffffff`. Esptool wrote and verified the test image at `0x10000`. The app reported both running and configured slots as `app` at that address.

The first attempt generated an EC key but rejected the reloaded key because the capability check required the randomized ECDSA signing policy. The retry checked the PSA key type and public/private match and passed. PSA key generation took 1.686 ms. Key serialization, certificate signing, parsing and verification completed about 1.11 seconds later.

| Identity | TLS 1.2 cipher | Median TCP + TLS over five connections | Lowest observed internal heap | Lowest observed HTTPS task stack headroom |
| --- | --- | ---: | ---: | ---: |
| P-256 | `ECDHE-ECDSA-AES128-GCM-SHA256` | 1,642 ms | 164,512 bytes | 6,956 bytes |
| Legacy RSA-2048 | `ECDHE-RSA-AES128-GCM-SHA256` | 1,688 ms | 158,240 bytes | 7,284 bytes |

Both TLS leaves matched `/cert`. The RSA handshake also matched the original fixture byte for byte. Main task stack headroom after the EC round-trip was 3,676 bytes. The RSA import handler had 6,732 bytes of stack headroom. The [JSON report](tests/https/baseline/native-rev1.json) retains the samples and public certificate fingerprints.

After the native test stopped, reads at `0x0` for `0x10000` bytes and at `0x390000` for `0x70000` bytes matched the original flash backup. This covered the bootloader, table, NVS, OTA metadata, `flashApp` and SPIFFS. Esptool restored and verified the original `0x380000`-byte application slot at `0x10000`. OBS reported `app`, retained its settings JSON and returned its original RSA leaf from both TLS and `/cert` with SHA-256 `1eb256f3d07532705d3c96429b6a06f938dcbb8a2719ed4707cbe1d179afbf57`.

The updater check sent the same 2,494,992-byte OBS image through authenticated `POST /updateSdUrl`. The existing SD staging file had already matched that image byte for byte. Serial showed `flashApp` v0.3.111 validating the staged file and reporting `Flash from SD card done.` before a normal OBS boot. The client was still reading the `/reboot` response when the board restarted, so the HTTP wait was interrupted after serial confirmed completion. A fresh authenticated check verified the settings and original TLS leaf again. Esptool matched the OBS image at `0x10000` and the updater at `0x390000` against their original bytes and reset the board into normal boot.

## Legacy build baseline

`pio run -e obs -e obspro` passed at firmware commit `6b2494a1f328ca6cb5b4d7f0814839a2c46b75e4` using cached dependencies. Both variants resolved Espressif32 6.9.0, Arduino ESP32 2.0.17 (PlatformIO package `3.20017.241212+sha.dcc1105b`), Xtensa GCC `8.4.0+2021r2-patch5` and HTTPS fork commit `f5595bf8190a98b4340aa3b24e7522ef58635a15`. The generated application image metadata reports ESP-IDF `v4.4.7-dirty`.

| Environment | Application bytes | Bootloader bytes | Partition image bytes | Free bytes in ota_0 |
| --- | ---: | ---: | ---: | ---: |
| `obs` | 2,494,928 | 17,536 | 3,072 | 1,175,088 |
| `obspro` | 2,492,864 | 17,536 | 3,072 | 1,177,152 |

Both bootloader and application images specify ESP32 minimum revision v0.0. Both partition images match and use the [firmware partition CSV](src/sd-partition-table.csv).

| Partition | Type | Subtype | Offset | Size | Flags |
| --- | --- | --- | ---: | ---: | --- |
| nvs | data | nvs | `0x009000` | `0x005000` | None |
| otadata | data | ota | `0x00e000` | `0x002000` | None |
| app | app | ota_0 | `0x010000` | `0x380000` | None |
| flashApp | app | ota_1 | `0x390000` | `0x040000` | None |
| spiffs | data | spiffs | `0x3D0000` | `0x030000` | None |

The two PlatformIO environments generate the main application. A separately built flashApp image is needed to verify the ota_1 size.

## Revision 1 hardware baseline

The original timing run on `/dev/ttyUSB0` used an ESP32-D0WDQ6 revision 1 running `OBS/v0.23-dev`. Its exact historical build commit and PSRAM status were unverified at the time. The host used the existing trusted Wi-Fi network. The run used authenticated HTTPS and checked that port 80 rejected absent and invalid credentials. The device presented the same TLS leaf across all three warm boots and returned it from the authenticated HTTPS certificate endpoint.

| Measurement | Observed |
| --- | --- |
| Server start message after boot | 13.303 s, 12.147 s, 14.004 s |
| Reset release to first successful TLS probe | 16.847 s, 15.680 s, 17.684 s |
| Fresh TCP + TLS, 20 samples | 1.714 s minimum, 1.866 s median, 2.143 s maximum |
| Negotiated protocol and cipher | TLS 1.2, `ECDHE-RSA-AES256-GCM-SHA384` |
| Heap readings on `/about` | 257 KiB total, 74 KiB free, 59 KiB minimum free |
| HTTP and HTTPS checks | 52 passed |

The serial start message is emitted before the listeners start. The TLS probe timing includes the serial wait, TCP connection and TLS negotiation.

The HTTPS configuration upload passed on the same board. The 605-byte multipart POST to `/settings/restore` returned HTTP 200 and `OK` in 310 ms, measured after the TLS connection was established. The configuration downloaded before and after the restore matched as JSON. The configuration stayed in memory on the test host.

Two HTTPS downloads of the existing 101,704-byte SD ephemeris file returned matching bytes and the expected Content-Length. They took 688 ms and 580 ms after TLS connection establishment. This run used the file already on the card. The independently supplied fixture and interrupted-transfer checks remain pending.

Cold boots from temporary SPIFFS images without `/key.der` and `/cert.der` generated fresh RSA identities. Each new 903-byte DER certificate matched the HTTPS download and its self-signature verified. The downloaded configuration matched the pre-test configuration.

| Cold boot | RSA generation between firmware log markers | Server start message after boot | Reset release to first TLS probe |
| --- | ---: | ---: | ---: |
| 1 | 16.817 s | 30.989 s | 34.613 s |
| 2 | 10.154 s | 27.414 s | 30.822 s |

Inspection of the second disposable SPIFFS image confirmed a 1,191-byte DER PKCS#1 `RSAPrivateKey` in `/key.der`. Its public key matched `/cert.der`. The X.509 certificate used RSA-2048, SHA-256 with RSA, serial 1, CA=true with path length 0, and DNS SAN `obs.local`. Its validity ran from 2026-12-17 17:22:04 UTC to 2029-03-20 17:22:04 UTC, a span of 824 days.

The initial certificate-delete request closed the connection without a response. The legacy fork flushes header-only redirects from its keep-alive buffer. With `Connection: keep-alive`, an empty POST to the delete route returned 302 to `/` and left the configuration unchanged. The baseline client now sends that header explicitly.

On the same Wi-Fi network with its OBS Private setting temporarily disabled, all 31 untrusted listener checks passed. HTTP initially served the HTTPS landing page and the public certificate. An opt-in request without a Referer returned 302 and left the landing page active. The landing page's opt-in request returned 302 and enabled the PIN-protected HTTP routes. Authenticated HTTPS passed, and the disposable cold-boot certificate survived the warm reboot. The test used the valid PIN over HTTPS.

After the cold and untrusted Wi-Fi runs, the original SPIFFS snapshot passed flash verification. After reboot, the original TLS certificate and JSON configuration matched their pre-test values. Temporary private key material was removed from host RAM-backed storage.

An initial AP boot brought up `172.20.0.1`, loaded the existing key at 5.844 s and emitted the server start message at 5.868 s. The host detected the OBS SSID while staying connected to its current network. In a follow-up run the client joined the AP and passed 49 HTTP and HTTPS checks, including public certificate download, authenticated HTTPS, both opt-in cases and authenticated HTTP after opt-in. The follow-up boot loaded the key at 5.829 s and emitted the server start message at 5.853 s. The host reconnected to its previous Wi-Fi. The original SPIFFS and NVS images passed flash verification after restoration, and the original certificate and configuration matched after reboot. The second board variant remains open.

### Verified Classic baseline

On `/dev/ttyUSB0`, esptool identified an ESP32-D0WDQ6 revision v1.0 and CRC-checked OTA metadata selected `ota_0` with sequence 5. `verify-flash 0x10000 .pio/build/obs/firmware.bin` matched the installed 2,494,992-byte Classic image with SHA-256 `f00775a186e838a20368e133bb18b0d5172b5c0dd83ed948af95b5268ab5ca3b`. The source was commit `6b2494a1f328ca6cb5b4d7f0814839a2c46b75e4` plus the uncommitted multipart stack fix. The SHA-256 of `git diff --binary HEAD -- src` was `cf42af9c7cd28555dbccd15294bbb7aecc0a68adcc62548efd1192194d1341bb`. The installed version string was `OBS/v0.23-dev`. This verifies the current baseline image. The original timing run above predates the identified image.

A temporary ESP-IDF 6.0.1 probe enabled automatic quad PSRAM detection at 40 MHz, with `CONFIG_SPIRAM_IGNORE_NOTFOUND=y` and `CONFIG_SPIRAM_USE_CAPS_ALLOC=y`. The probe used the OBS partition table and was written only at `0x10000`. Startup attempted detection and read ID `0xffffffff`. The application reported `PSRAM initialized=0, size=0, heap=0`. The test board has no detectable PSRAM. The installed Classic ELF also has no linked PSRAM initialization routine. After the probe, the original OBS app was restored at `0x10000`. Flash verification matched the app, original OTA metadata and `flashApp` slot.

The host joined the OBS AP on channel 1 and used temporary 2.4 GHz hotspots for the station runs. The OBS AP used GPS time during the test, and both station runs reached NTP sync before starting the configuration server. The reports include 20 fresh TCP + TLS samples per run and the round-trip restore of disposable settings. The AP and untrusted runs exercised the explicit HTTP opt-in. All three runs negotiated TLS 1.2 with `ECDHE-RSA-AES256-GCM-SHA384` and presented the same pinned legacy RSA leaf. The original OBS settings were restored and verified after deleting the test profiles through configuration restore. These measurements describe the identified Classic image and this network setup.

| Network | Checks | TCP + TLS min / median / max | Settings upload | Total / free / minimum free heap |
| --- | ---: | --- | ---: | --- |
| [AP](tests/https/baseline/classic-ap.json) | 73 passed | 1.830 / 1.992 / 2.013 s | 204 ms, 496 bytes | 257 / 73 / 62 KiB |
| [Untrusted Wi-Fi](tests/https/baseline/classic-untrusted.json) | 73 passed | 1.715 / 1.725 / 1.755 s | 177 ms, 716 bytes | 257 / 77 / 65 KiB |
| [Trusted Wi-Fi](tests/https/baseline/classic-trusted.json) | 62 passed | 1.708 / 1.726 / 1.756 s | 172 ms, 716 bytes | 257 / 74 / 62 KiB |

The Classic matrix passed 208 checks and retained 60 handshake samples. The Pro hardware matrix is pending. Release limits remain open pending Pro measurements, agreement on thresholds, and measurements of largest free internal heap block and task stack high-water marks under load.

## Standalone ESP-IDF build

The [isolated PlatformIO project](tests/https/platformio.ini) uses Espressif32 7.0.1 and ESP-IDF 6.0.1. From the repository root, build it with PlatformIO and inspect its images with esptool 5.3.0.

```sh
pio run -d tests/https -e https-idf
python -m esptool --chip esp32 image-info tests/https/.pio/build/https-idf/bootloader.bin
python -m esptool --chip esp32 image-info tests/https/.pio/build/https-idf/firmware.bin
```

The same project builds directly after installing and activating [ESP-IDF v6.0.1](https://github.com/espressif/esp-idf/releases/tag/v6.0.1).

```sh
cd tests/https
idf.py set-target esp32
idf.py build
python -m esptool --chip esp32 image-info build/bootloader/bootloader.bin
python -m esptool --chip esp32 image-info build/obs_https_test.bin
```

| Build path | Bootloader bytes | Application bytes | Minimum revision in both image headers |
| --- | ---: | ---: | --- |
| `idf.py` | 26,128 | 861,424 | v1.0 |
| PlatformIO | 26,128 | 861,616 | v1.0 |

Both local builds used Xtensa GCC 15.2.0 and produced ESP32 images for 4 MB flash. The [versioned defaults](tests/https/sdkconfig.defaults) set the compiled minimum to v1.0 and disable PSRAM in both builds. The [PlatformIO script](tests/https/image_revision.py) passes the generated SDK revision limits to esptool for both images, including the legacy minimum field used by older bootloaders. Esptool 5.3.0 reported v1.0 and valid image hashes for both regenerated PlatformIO binaries. CI requires v1.0 in both headers.

The defaults enable the native HTTPS server, X.509 parsing and writing, key parsing and serialization, ECDSA P-256, SHA-256 and RSA. The app checks these settings at compile time and logs the running and configured boot partitions. Both identity paths passed the [revision 1 handshake test](#revision-1-native-handshake-results).

### Production Arduino SDK probe

Run the isolated project from the repository root.

```sh
pio run -d tests/https/arduino -e https-arduino
```

The build resolved Espressif32 6.9.0, Arduino ESP32 2.0.17 (PlatformIO package `3.20017.241212+sha.dcc1105b`), ESP-IDF 4.4.7, Mbed TLS 2.28.7 and Xtensa GCC `8.4.0+2021r2-patch5`. It linked a 520,928-byte app using the released OBS partition layout. Both `obs` and `obspro` rebuilt with the same production toolchain.

The shipped SDK enables `CONFIG_ESP_HTTPS_SERVER_ENABLE`, `CONFIG_MBEDTLS_ECP_DP_SECP256R1_ENABLED` and `CONFIG_MBEDTLS_ECDSA_C`. Its Mbed TLS headers also enable SHA-256, RSA, X.509 read and write, and key read and write. The probe links native HTTPS start and stop, P-256 generation, DER serialization and parsing, SHA-256 certificate signing, certificate parsing and key-pair verification. On ESP-IDF 4.4 the listener's leaf certificate goes in `cacert_pem` and `cacert_len`. ESP-IDF 6.0 exposes `servercert` and `servercert_len` and uses the newer PSA Crypto APIs. Runtime results above apply to the ESP-IDF 6.0 test app. Legacy RSA import, TLS connections, timing and memory headroom still require a device run with the Arduino SDK.

### Revision 1 serial smoke test

On 2026-12-17, esptool 5.3.0 identified the board on `/dev/ttyUSB0` as ESP32-D0WDQ6 revision v1.0. Esptool verified the writes of the then-current `idf.py` bootloader, factory partition table and app. After reset, serial capture at 115200 baud showed the factory app booting from 4 MB flash. Heap initialization listed only internal DRAM, D/IRAM and IRAM regions with `CONFIG_SPIRAM` disabled. The factory table's NVS and PHY partitions overlap OBS OTA metadata. Use the [application-only acceptance procedure](#application-only-hardware-acceptance) for an existing installation.

```text
I (28) boot: chip revision: v1.0
I (38) boot.esp32: SPI Flash Size : 4MB
I (171) app_init: Project name:     obs_https_test
I (256) obs_https_test: ESP-IDF 6.0.1, ESP32 revision v1.0, PSRAM disabled
I (256) main_task: Returned from app_main()
```

The app returned normally at 256 ms in the boot log. The eight-second serial capture showed one boot and no panic.

## Every pull request

- Build `obs`, `obspro` and the isolated PlatformIO ESP-IDF app in [CI](.github/workflows/ci.yml).
- [x] Check the generated image minimum revision against ESP32 revision 1 and the main application against the ota_0 size in the partition CSV.
- [ ] Check the separate flashApp image against ota_1.
- [ ] Run host C++ tests with fake storage, clock and random sources. Cover missing files, truncated reads, oversized lengths, short writes, mismatched pairs, invalid DER and failed generation.
- [ ] Inject a reset at each persistence step. After recovery require a complete old or new pair, or an explicit error if neither exists. A transient read failure must never replace a valid identity.
- [ ] Test validity boundaries with no clock, build time, corrected GPS time, expiry and dates beyond 2030. Keep legacy acceptance rules separate from new certificate requirements.
- [ ] Test the route and authentication policy as a table of method, path, listener, network trust, opt-in and login state. Include unknown paths and wrong methods.
- [ ] Use disposable test keys only. Keep real device keys, credentials and configuration out of fixtures and CI artifacts.

## Automated device tests

- [ ] Add ESP-IDF Unity tests for the actual crypto and storage backend. Generate, serialize, reload, sign and verify on the ESP32. Exercise the legacy RSA fixtures and the new EC format.
- [ ] Use pytest with pytest-embedded for flashing, serial capture and resets on a dedicated board. Use a host connected to the test network for HTTPS requests. Keep hardware jobs separate from ordinary hosted CI.
- [ ] Parse the public certificate independently with Python cryptography. Verify self-signature, curve, serial, SAN types, key usage and validity. Compare the peer certificate with the downloaded certificate and the fingerprint reported over serial.
- [ ] Trust the test certificate explicitly in a Python SSL context. Connect to the device IP with server name `obs.local`. Require success for the expected name and failure for a wrong name or unrelated trust anchor. Test the AP IP separately.
- [ ] Verify that reboot preserves the fingerprint, explicit regeneration changes it and two freshly provisioned devices have different public keys.
- [ ] Run the route matrix over the network. Assert response status, redirect destination, authentication and absence of protected content on denied requests. Verify rejected writes leave settings unchanged.
- [ ] Stream a known SD fixture in both directions and compare hashes. Interrupt uploads, disconnect slow clients and retry. Verify cleanup and continued access from a second client.
- [ ] Test firmware updates only on a designated recoverable board with disposable data and a known-good recovery image.

## Hardware release checklist

- [ ] Record chip model and revision from the boot log or esptool. Require **ESP32-D0WDQ6 revision 1 without PSRAM**. Include Classic and Pro coverage and identify which board exercised the minimum chip.
- [ ] Run the same workload on the baseline and candidate. Record firmware commit, toolchain, board, clock state, client and network conditions.
- [ ] Measure cold key generation time, reboot-to-ready time, handshake latency, minimum free internal heap, largest free internal block and task stack high-water marks. Include concurrent requests during a large transfer.
- [ ] Repeat connections and server restarts after warm-up. Check for declining available memory, watchdog resets, task failures and stalled clients. Compare against agreed limits from the baseline.
- [ ] Upgrade a legacy installation without erasing flash. Verify identity, settings, SD access and update capability. Test interrupted credential writes and recovery on the minimum chip.
- [ ] Manually check OLED progress, fingerprint comparison, browser trust prompts and configuration from a phone in AP mode. Record remaining manual checks in the release report.
