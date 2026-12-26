# OBS bench smoke test

Run from the repository root with Python 3.9+ and a powered test unit.
Close serial monitors first. The script resets the board with DTR/RTS,
interrupting any active ride. It needs the firmware's info logs at 115200 baud.

## Install dependencies

On Debian or Ubuntu, install the full test dependencies for the system Python.
BlueZ provides Bluetooth support on Linux.

```sh
sudo apt-get update
sudo apt-get install python3 python3-serial python3-urllib3 python3-bleak bluez
/usr/bin/python3 -c 'import serial, urllib3, bleak'
```

If you use a virtual environment instead, install the Python packages there
with `python3 -m pip install pyserial urllib3 bleak`. Linux still needs BlueZ
and a powered Bluetooth adapter. For `--no-ble` runs you can omit Bleak
and BlueZ. Use the same interpreter for installation and testing. If a
virtual environment hides the apt packages, use `/usr/bin/python3` below.

If Linux reports an `EOFError` in `dbus_fast` during `BleakClient.disconnect()`,
repeat the test with Bleak 3.1.0 in an isolated environment. On the Classic
bench unit, Bleak 2.1.1 sometimes raised this error after the measurement
checks passed. Confirm that disconnect and subsequent discovery both succeed.

```sh
python3 -m venv .venv-obs
.venv-obs/bin/python -m pip install pyserial urllib3 bleak==3.1.0
.venv-obs/bin/python tools/obs_smoke.py /dev/ttyUSB0
```

## Run the test

List the ports first, then choose the command for your board. BLE and CSV
checks are enabled by default.

```sh
python3 -m serial.tools.list_ports -v
python3 tools/obs_smoke.py /dev/ttyUSB0
python3 tools/obs_smoke.py /dev/ttyUSB0 --expect 'OBS Classic' --gps-port /dev/ttyUSB3
python3 tools/obs_smoke.py /dev/ttyUSB1 --expect 'OBS Pro v2.1'
```

Select the USB port explicitly to avoid resetting unrelated devices.
Omit `--expect` to accept either model. Omit `--gps-port` unless a second
adapter's RX listens to GPS TX with a common ground. Leave its TX disconnected.
The tap checks for a checksum-valid UBX navigation frame at 115200 baud within
six seconds. No satellite fix is required.

With just the USB port, the script tests HTTPS, reboots into normal mode
to record a track and check BLE notifications, then returns to server mode to download
the track. The recording remains on the SD card and may contain your location.
Use `--no-csv` to skip the download and leave the device in normal mode,
`--no-ble` to skip Bluetooth, or `--serial-only` for an offline boot check.
Normal startup can create a track even with `--no-csv`.

## Server checks

Close browser tabs connected to the OBS during testing. The firmware allows
one active HTTPS socket, so concurrent requests can delay the test.
Configure Wi-Fi on the OBS beforehand and run
from a machine that can reach its LAN address on port 443. The script reads the address
and certificate fingerprint from USB and expects a Basic authentication
challenge over pinned HTTPS. AP fallback fails the test. The first challenge
can cause firmware to generate and store a PIN.
If the initial challenge times out while reading or the TLS connection
closes unexpectedly, the script warns and reboots into server mode up to
two more times, reading the IP and fingerprint again. Fingerprint
mismatches and failures during authenticated requests are not retried.
Each challenge reports TCP connection time, TLS negotiation including the
fingerprint check, and HTTP request through the complete response. A failed
phase includes time spent before the error. Count every attempt when
investigating startup reliability.

**Use one active host interface on the OBS subnet.** If the test computer
has both Ethernet and Wi-Fi on that subnet, disconnect its Wi-Fi for the
test and leave the OBS connected to Wi-Fi. Preferring Ethernet for outgoing
traffic can still allow replies to arrive on Wi-Fi and cause TLS timeouts.

By default the OS chooses the route. For Linux diagnostics,
`--interface wlan0` binds the HTTPS sockets to one interface. Substitute
the name from `ip -brief address`. This can miss replies arriving through
another interface and leaves both interfaces active.

The script uses `OBS_PIN` first, then waits up to five seconds for the
`HTTP password` serial message. Treat raw serial logs as sensitive. The
script does not print the PIN. For builds without PIN logging, use the
PIN shown on the display after the challenge.
In Bash, run the following for the corresponding device.

```bash
read -rsp 'OBS PIN: ' pin
OBS_PIN="$pin" python3 tools/obs_smoke.py /dev/ttyUSB0
unset pin
```

The current script requires firmware with the device details JSON API.
Use the matching smoke-test revision for earlier firmware.
The script reads device details once and compares GPS counters before and
after ten sequential authenticated requests to `/api/v1/device`. The requests
use fresh connections for comparable heap samples. Without a PIN the script
skips these requests and the default recording check fails. For firmware
without PIN logging, supply `OBS_PIN` or use `--no-csv`.

- Check the SD card type and a positive battery reading. Readings outside
  3.0–4.3 V produce a warning. A USB-powered Classic can report the supply
  voltage, so the bench check uses 5.25 V as its upper warning threshold.
- Validate display timing and bus-specific diagnostics over USB and HTTPS.
  The authenticated check reads the live framebuffer and two sample layouts
  (simple distance with and without the detail row). It requires uncached
  1,024-byte frames and distinct samples. It never saves or prints the pixels.
  A single POST to `/api/v1/selftest/display` resends the current image.
  Its elapsed time must match the next self-test snapshot. An unavailable
  display fails this check without further manual retries. Inspect the panel
  separately to confirm the visible pixels.
- After a three-second settling period, require the valid GPS message count
  to rise. New checksum errors or UART overflows during HTTPS requests
  produce a warning. Counts already present after startup are reported separately.
- Compare median free internal heap on requests 2–4 and 8–10. A drop over
  4096 bytes prints a warning and all nine samples after warm-up. These
  readings include transient allocations during HTTPS handling.

### Web UI and repeated HTTPS sessions

Use the separate UI test on a bench unit built from this checkout, with a working
SD card and the same Python and gzip toolchain as the build. It boots directly
into server mode, verifies the certificate fingerprint and PIN, then leaves the
server running. No recording, portal transfer or firmware write is performed.
The optional scan briefly uses the Wi-Fi radio without changing saved networks.
The self-test reports the mounted SD clock (20, 10 or 4 MHz). Add `--sd-write`
to create, verify and remove a temporary 10 KiB file. Only creation, writing
and closing are timed. Without this option, self-test polling stays read-only.

```sh
python3 tools/obs_ui_smoke.py /dev/ttyUSB0 --expect 'OBS Classic' --rounds 20 --scan
python3 tools/obs_ui_smoke.py /dev/ttyUSB1 --expect 'OBS Pro v2.1' --rounds 20 --scan
```

The test compares every gzip asset to the local package. It reads `selftest`
and `device?details=1` once before the loop. It checks display type, partition
and connection fields, build information and SPIFFS metadata. It compares
the certificate fingerprint with the one from USB. Keep these details local.
Classic reports whether the OLED acknowledged address 0x3c during startup.
The dedicated OLED path reports failure and recovery counts, pending recovery
and the last failure code and age when applicable. The shared Wire path omits
recovery counters. Pro v2.1 uses SPI and omits I²C readings. The UI smoke
loop only observes these values and does not request a display resend.

For a sustained run with a recovery measurement, leave other clients disconnected.

```sh
python3 tools/obs_ui_smoke.py /dev/ttyUSB0 --expect 'OBS Classic' --rounds 100 --idle-seconds 125
```

The device saves the boot minimum just before starting the listeners and
at the first successful TLS handshake. Look under Technical details → HTTP.
The test samples heap before and after the assets, after diagnostics and
after SD listings. ESP-IDF sums region minima that can occur at different
times. A reading below 4 KiB triggers a warning.

Each round waits 500 ms for the previous connection to expire, then reads
GPS, sensors, settings and device data sequentially. Compare the free heap
and largest contiguous block across rounds. From 20 rounds onward the test
compares the first and last ten-round medians. With `--idle-seconds`, it
repeats the same four requests after the pause and reports the change from
the final round. The 125 s example exceeds the current lwIP TIME_WAIT
interval of twice the 60 s maximum segment lifetime.

The test times all root directory and track pages. It checks names, sizes,
folder flags, pagination and visible track counts. Use the existing HTTPS reuse test
for handshake counts and recovery. Run browser flows against synthetic data
with `cd web && npm test`, including simulated update verification.

### SD file conflicts on a bench device

The default smoke test only reads the listings. For a manual test, use a spare
card with two disposable tracks of the same unique name, one in the root and
one in /trash. Give them different contents and keep copies for comparison.

1. Try moving the root copy to the trash, then restoring the trash copy.
   Both requests to `POST /api/v1/files/action` should return 409 with
   `collision`. Download both copies and compare their contents.
2. Cancel permanent deletion and check that no request is sent. Then delete
   only the disposable trash copy. Direct deletion from the root must return 400.
3. Move the root copy to the trash and restore it. Check its contents again.
   Move it back to the trash and delete it. Refresh each listing and compare
   the remaining names and sizes with the initial inventory.

### Opt-in browser update cycle

This writes flash and stages firmware on SD. Use stable power, a verified recovery
backup and trusted OBS images. The test boots the selected board in server mode.
Install Chromium once with `cd web && npm ci && npx playwright install chromium`.
Run from the repository root with the usual smoke-test Python environment.

```sh
python3 tools/obs_ui_update.py /dev/ttyUSB0 --expect 'OBS Classic' --install \
  --firmware .pio/build/obs/firmware.bin --flash /path/to/flash.bin
```

Omit `--flash` to update only the main application. Do this first on older
previews that lack build identifiers. With an existing /sdflash directory, add
`--interrupt` to disconnect during firmware staging before the full cycle.
The driver checks the installed state and staging file names and sizes after
disconnecting. It never interrupts a direct Flash App write.

The driver checks the USB-reported TLS
fingerprint, uses the PIN in memory and runs the actual file installer in Chromium.
It verifies the ELF identifiers from the ESP image descriptors after each upload.
The USB monitor requests server mode when the application boots. Do not disconnect
or reset during installation. If the browser times out, check the board and
installed build before attempting another upload. This test never runs in CI.

Expect one Flash App start and one firmware boot per main firmware install.
The monitor timestamps known USB messages relative to the browser launch.
If the Flash App starts again, keep the last SD or partition marker, the ROM
reset code (rst) and the Flash App reset reason from each boot. These codes
come from different interfaces. A matching build alone cannot prove a clean
update, especially when reinstalling the same image. Avoid sharing raw USB
logs since they may contain credentials.

Flash App v0.5.142 reports SD validation, erase, write and verification stages
over USB. Percentages restart for each pass. The monitor accepts the combined
version and reset message as well as the older two-line format. A reported
fallback fails the test even if the previous image matches the target.
Classic and Pro v2.2/v2.3 use the SSD1306 OLED. The Pro v2.1 SPI panel may
stay blank while the Flash App runs. Keep power connected. The browser
verifies the installed build after reconnection.

### Native GitHub download check

Run the two-install round trip on a bench OBS with internet access, a working
SD card, a verified backup and a local preview image. Keep power connected.

```sh
python3 tools/obs_ui_update.py /dev/ttyUSB0 --expect 'OBS Classic' \
  --github v0.24.1072 --firmware .pio/build/obs/firmware.bin --install
```

Chromium selects the exact unified release in the SPA. The ESP downloads
firmware.bin with certificate verification enabled. The test checks HTTP 202,
the installed tag after reboot (including the legacy Server header fallback),
then uses the original /updatesd form to restore the local image and compare
its ELF identifier. USB must report two Flash App starts and two application
boots. Only use a compatible v0.24.N tag offered by the release picker.
If the test stops after the first install, restore the preview via /updatesd.

This opt-in test excludes --flash and --interrupt. It runs outside CI.
Check native Flash App downloads separately. For an independent check of
downloaded bytes, compare /sdflash/app.bin with the release SHA-256 before
restoring the preview manually.

### HTTPS routes and static assets

The SPA at `/` and `/ui/` uses the normal PIN. Both paths serve the same
embedded gzip image with revalidation. Scripts and analyzers keep their
fingerprinted URLs under `/ui/`. Use `/legacy/` on the device to reach the
previous navigation, including the manual installer. The HTTP certificate
bootstrap and explicit HTTP opt-in still run before asset lookup.

Run `python3 tools/generate_http_assets.py` to check the size budget.
From `web/`, run `npm test` for the root or `OBS_UI_ROOT=0 npm test` for
the compatibility path. Both runs cover direct links on both paths.

With a PIN, check both SPA addresses, the authenticated legacy fallback,
the script and the analyzers on a board.

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --no-csv --no-ble --ui-root
```

`--https-routes` and `--ui-root` run the same checks. Neither flag is
needed for routine JSON diagnostics.

The check verifies compressed lengths, gzip decoding, HEAD, ETags, 304
responses and private caching. It exercises missing credentials, unknown
paths, disallowed methods, unsupported encodings and invalid forms.
The form checks supply no update URL, settings or firmware. HEAD is
supported on static assets only. The test checks the Allow header for the
five legacy actions without invoking them. On the new firmware, GET shows a
confirmation page. To automate an action, POST URL-encoded `confirm=yes` to
`/reboot`, `/cold` or `/upload`. For `/settings/wifi/delete` and `/privacy_delete`,
also send `erase` as a zero-based index in the body. Prefer the SPA for uploads
so the OBS can close its HTTPS listener during the portal transfer.
Older builds may execute an action immediately on GET.

Form routes accept up to 8192 URL-encoded bytes. The file limits are 16 KiB
for settings, 256 KiB for the Flash App and 3584 KiB for OBS firmware. Each
multipart request may contain up to the file limit plus 4096 bytes in total.
The checks declare oversized lengths and send just the first byte needed
for ESP-IDF to dispatch the request. Both routes must return 413 without
waiting for the remaining bytes.

On 2026-12-22 both Classic and Pro v2.1 passed `--https-routes --https-reuse
--https-burst 6 --no-ble --no-csv`. The boot low-water mark on Classic dropped to
7456 bytes during the burst. Pro recorded 29056 bytes. These values cover
the entire run and do not measure asset delivery in isolation.

### HTTPS connection reuse and recovery

Run the optional reuse and recovery checks on firmware that supports persistent HTTPS.

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --no-csv --no-ble --https-reuse --https-burst 6
```

With a PIN available, the test checks the index page's Content-Length and
the chunked device details JSON. It also checks the end of the 404 response.
It counts TLS handshakes across four consecutive authenticated device
requests. It expects one handshake and a close on the
fourth response. On a new connection it omits credentials on the second
request and requires a 401. Finally it leaves a session idle while a second
client connects, checks for EOF on the idle socket and allows three seconds
for the second handshake including network latency.

The recovery checks open a second connection before and after the TLS
handshake, stall or slowly send headers and form data, interrupt a dummy
multipart upload, then interrupt or stop reading a compressed SPA download.
The upload contains invalid JSON with no closing boundary. No firmware or
settings are submitted for installation. Each case requires a fresh pinned,
authenticated device JSON response within ten seconds
(fourteen for the trickled form), without retries. The stalled download
uses a small receive buffer. Whether it fills depends on the system and
the size of the compressed SPA.

The server allows up to four requests per TLS session. After an authenticated
GET without a body it waits up to 300 ms for socket readability outside the
shared state lock. This window starts when the server finishes sending.
Both HTTP and HTTPS allow five seconds to finish headers, including the
initial idle wait after connection setup. The TLS handshake has a separate
four-second timeout. Socket reads and writes have a three-second timeout.
To catch trickling clients, the server also allows ten seconds per 4 KiB
of request body and per response write. A timer checks deadlines every
500 ms. Multipart requests are limited to 4 MiB including framing.

Explicit close requests, authentication challenges and POST responses end
the session. The regular heap and burst checks send `Connection: close`
to keep each measurement on a fresh TLS connection.

Bench results before response buffering on 2026-12-22 with EC 256-bit certificates and one HTTPS
socket. Times are seconds. The reused column is the median of requests
two through four. The second client measurement includes TCP and TLS
while the first client remains idle.

| Board | First About | Reused About | Second client | Six fresh clients, last completion |
|---|---:|---:|---:|---:|
| Classic | 2.065 | 1.499 | 0.865 | 12.554 |
| Pro v2.1 | 1.906 | 1.289 | 0.854 | 11.179 |

Both boards passed the authentication, idle close, burst and recovery checks.

### Response buffering measurements (2026-12-22)

A temporary benchmark build rotated the buffer size across eight sessions
of four authenticated About requests on each board. The table shows medians
for six requests per setting per board, excluding the first request of each
session to avoid handshake time. Free internal heap is sampled during page
generation. Network queues and background tasks affect these readings.

| Buffer | Chunks | Classic ms | Pro v2.1 ms | Classic free bytes | Pro free bytes |
|---|---:|---:|---:|---:|---:|
| Off | 34 | 1507.5 | 1272 | 48754 | 51274 |
| 512 B | 8 | 1324 | 1108.5 | 51942 | 54392 |
| 1 KiB | 7 | 1319.5 | 1093.5 | 51408 | 53994 |
| 2 KiB | 5 | 1316 | 1079.5 | 50306 | 53154 |

The firmware uses 512 bytes, allocated on the first small write. The
additional 1536 bytes for a 2 KiB buffer saved only 8 ms on Classic and
29 ms on Pro. The Pro's boot low-water mark reached 4232 bytes during the
mixed run. That value spans multiple buffer sizes.

With the final 512-byte build, both boards passed the framing, reuse,
six-client burst and recovery checks. Classic finished the burst in
11.642 s with a boot low-water mark of 17,512 bytes. Pro finished in
10.465 s with 25,936 bytes. These are single runs.

For complete payloads such as embedded assets, set headers and call
`res->send(data, length)` once. The length is in bytes and may include
embedded zeroes. For generated content use `print` or `write`. A payload
that fits without flushing gets a Content-Length automatically. Call
`flush()` to publish pending output or `unbuffered()` before writing
progress updates or SD blocks. The dispatcher calls `finalize()`.

### Connection recovery measurements (2026-12-22)

Both boards passed all nine cases in one run with EC 256-bit certificates.
Times in seconds include the new client's TCP connection, TLS handshake
and complete authenticated About response. They include time spent waiting
for the previous connection to close.

| First client | Classic | Pro v2.1 |
|---|---:|---:|
| Idle before TLS | 7.92 | 7.70 |
| Idle after TLS | 6.97 | 6.72 |
| Partial headers | 4.92 | 4.68 |
| Trickled headers | 6.92 | 6.69 |
| Partial form | 4.93 | 4.75 |
| Trickled form | 12.34 | 12.04 |
| Interrupted upload | 1.96 | 1.73 |
| Interrupted download | 2.88 | 2.71 |
| Stalled download | 3.55 | 3.05 |

All six queued clients completed within 11.62 s on Classic and 10.18 s on
Pro v2.1. Both served another authenticated request after the burst.

### TLS memory and queued requests

The script estimates session cost by subtracting median free internal RAM at
the ESP-IDF TLS session creation callback from free internal RAM when both
listeners have registered their routes. This includes other changes since
startup, such as Wi-Fi activity. Handshake scratch allocations may already
have been released. The minimum free internal heap covers the whole boot.
The test reports the smallest observed largest contiguous block during sampling.
Older firmware without the new samples produces a warning.

By default, two authenticated requests start together. The device still
serves one HTTPS socket at a time. Each duration includes queueing, TLS and
the device JSON response. Results print in completion order with the free
heap at session creation, largest block during sampling and boot low-water
mark in bytes. A failed request fails the test, and a fresh
request checks recovery even after a timeout. The CSV test also checks a
fresh HTTPS connection after downloading the track.

Use `--https-burst 0` to skip the burst or increase it up to six to stress
the TCP backlog. For example, to skip recording and BLE during this check,

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --no-csv --no-ble --https-burst 6
```

The script warns below a 4 KiB internal heap low-water mark. This is a
bench heuristic. ESP-IDF sums region minima that may occur at different
times, so the value can be lower than the free heap at any single instant.

#### Classic UI memory check (2026-12-23)

The Classic with an EC certificate completed 100 rounds (400 API reads)
on build `5eef2b886279`. The boot minimum was 115,128 bytes before starting
HTTPS, 43,344 after the first handshake and 32,308 by the end of the run.
Free internal heap settled after the first ten rounds.

| Sample | Free internal heap (bytes) |
|---|---:|
| Rounds 1–10, median | 49,632 |
| Rounds 11–20, median | 48,144 |
| Rounds 91–100, median | 48,176 |
| Round 100 | 48,196 |
| One round after 125 seconds idle | 52,092 |

The recovery is consistent with temporary network allocations. The test
does not identify the allocation sites. An earlier isolated boot minimum of
1,028 bytes did not recur in this run or five starts of the previous build.

#### Single-socket baseline (2026-12-22)

Espressif32 9.0.0, EC 256-bit certificates, BLE and CSV checks skipped.
Each row represents one boot with ten sequential requests, a burst and a
recovery request. Cost is the estimated median for the sequential requests.
The minimum columns show the boot low-water mark sampled before and after
the burst. Memory values are bytes.

| Board | Burst | Cost | Last completion | Minimum before | Minimum after |
|---|---:|---:|---:|---:|---:|
| Classic | 2 | 44,810 | 4.20 s | 37,368 | 37,368 |
| Classic | 6 | 44,512 | 12.85 s | 36,632 | 1,420 |
| Pro v2.1 | 2 | 44,470 | 3.77 s | 41,176 | 38,760 |
| Pro v2.1 | 6 | 44,612 | 11.33 s | 40,812 | 29,456 |
| Classic (repeat) | 6 | 44,762 | 12.68 s | 31,084 | 23,004 |
| Pro v2.1 (repeat) | 6 | 45,238 | 11.22 s | 32,516 | 27,700 |

All requests and recovery checks succeeded. The Classic low-water mark
varied considerably between boots. On the repeats, session creation for
the first and last requests showed 37,656 and 47,224 free bytes on Classic,
39,332 and 49,200 on Pro. The burst delta includes queued connections, so
use sequential readings to estimate a single session's cost.

Server mode already releases Bluetooth memory before starting Wi-Fi.
The smoke tool's `--no-ble` flag only skips testing BLE after normal boot.
The single HTTPS socket limits simultaneous TLS allocations.

### Legacy certificate regression check

Use an upgraded board that still has its original RSA certificate. Run from
the repository root with the usual USB port and a PIN available.

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --expect-cert RSA --no-ble
```

The test checks the authenticated device details for an RSA public key and
compares its SHA-256 certificate fingerprint with the USB fingerprint used
to pin HTTPS. Every server boot in the run must present the same fingerprint,
including retries and the CSV download boot. Leave CSV enabled to cover the
reboot. To verify continuity across a firmware upgrade, separately compare
the USB fingerprint before and after flashing.

Use `--expect-cert EC` on a board with a newly generated EC certificate.
Without this option either key type is accepted. The test does not install
or renew certificates, or exercise browser trust and cached credentials.

## Recording check

The script lists root tracks in pages of 64 via `/api/v1/tracks` before normal boot. Let the OBS acquire GPS
or briefly press the button when the display says **Wait for GPS**. A fix
is optional. The OBS can record while the host scans for BLE advertisements.
Without the recording check, the script monitors boot for ten seconds after
the NAV-TIMEGPS request.

The script watches the serial log for up to 150 seconds for a full track
buffer write (about 10 KB). After a smaller write it waits up to another
minute within that limit. Resetting can discard rows still in RAM.

The script then reboots into server mode, lists the tracks again and
downloads the single new `.obsdata.csv` file over authenticated HTTPS.
It requires at least three rows spanning two seconds. It compares the clock
with elapsed milliseconds, checks measurement counts, sample timing, empty
padding, distance bounds and confirmation indices, and requires a plausible
echo on at least one side of each recorded sample. A fixed target and a missing
echo on one side are fine. Coordinates are optional and checked for range
when present. When BLE data is available, the test also compares the track
UUID and both offsets with the CSV header.
The download stays in memory. The track remains on the SD card and may
include your location. The OBS stays in server mode after download.

With `AbsolutePrivacy` enabled, a recording inside a privacy zone can contain
only headers. The test reports this as a failed recording check because it
cannot verify any measurements. Run outside the zone to test data generation.

## Bluetooth scan and subscription

The default run reads the Bluetooth flag from `/api/v1/settings`. If it
is off, the script prints INFO and skips the scan. A missing Bleak library
produces a warning and skips the scan. A missing advertisement from an
enabled device fails the check. To confirm BLE coverage, look for
`BLE distance and heart rate OK` in the output.

The ten-second scan checks the `OpenBikeSensor-` name prefix, a maximum
of 29 UTF-8 bytes for the name and both the OBS and Heart Rate service
UUIDs. Disconnect other BLE clients before running the test.
The script connects and checks the following values.

- Manufacturer, firmware version against USB, battery level (0–100%), an
  advancing 32-bit millisecond clock, left/right offsets and track UUID.
  When recording, the offsets and track ID must match the CSV header.
- Subscription to pass events. If a button event arrives during sampling,
  its packet must be eight bytes. No physical press is required.
- Eight-byte distance packets with advancing timestamps and nonzero raw
  distances. A distance of 65535 means no measurement.
- Three complete Heart Rate windows after ignoring the partial first one.
  OBS repurposes this characteristic to send the minimum raw left distance
  over approximately 500 ms. The test decodes both 8-bit and 16-bit values
  and treats missing distance as 999 on this characteristic.

Run `python3 tests/test_obs_smoke.py` for hardware-free packet checks.

The default target is the ESP32 station MAC from device details plus
two. If the MAC is unavailable, the script asks the USB Improv service for
the device ID before leaving server mode. Some IDs omit leading zeros
and cannot be decoded unambiguously.
Use `--ble AA:BB:CC:DD:EE:FF` with the actual Bluetooth address to
override it or to scan with `--serial-only`. The script never pairs or
changes settings.

### Optional reconnect test

Use `--ble-reconnects N` to run N additional sessions after the initial
connection. The default is zero. For example, to test five quick reconnects
and one after the fast advertising window, run

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --ble-reconnects 6
```

Each session starts a new ten-second scan, connects, reads the device
information and subscribes again to all three notifications. The track ID
and both offsets must remain unchanged. The first distance timestamp must
be at least as recent as the device clock read before subscription, allowing
for 32-bit rollover. With `--button`, only the final session prompts for a press.

The script waits one second before each quick scan and 65 seconds before
the final scan, even with `--ble-reconnects 1`. This checks rediscovery after
the 60-second fast advertising window without measuring the radio interval.
The USB log shows connection heap and disconnect reason when available.
Disabled Bluetooth or missing Bleak fails an explicitly requested reconnect
test. With `--serial-only`, supply `--ble ADDRESS` as well.

Each session reports the mean and longest gap between device timestamps.
The missing sample estimate assumes a 100 ms cadence and excludes time
spent disconnected. A gap alone cannot distinguish a sampling delay from
a lost notification.

## Optional button check

Run one board at a time outside a privacy zone. Choose one command and
substitute the USB port. Without `--button` the test stays unattended.

```sh
# BLE pass event and CSV confirmation
python3 tools/obs_smoke.py /dev/ttyUSB0 --button

# USB button log and CSV confirmation, no Bluetooth required
python3 tools/obs_smoke.py /dev/ttyUSB0 --button --no-ble

# USB button log alone, no Bluetooth or Wi-Fi required
python3 tools/obs_smoke.py /dev/ttyUSB0 --button --serial-only
```

Wait for the prompt. If the OBS still displays **Wait for GPS**, briefly
press and release once to skip GPS. During recording, briefly press and
release once to confirm a pass. The test allows 60 seconds for the event.

With BLE, the tool checks the eight-byte pass notification. With CSV enabled,
it also looks for the event timestamp in the USB log. If the marker is
missing, the tool warns and waits for an SD write beyond the USB output
already queued when the BLE check finished. If BLE is skipped,
the tool listens for `Pass button released` on USB instead. This includes
runs with Bluetooth disabled on the OBS or Bleak unavailable on the host.

With CSV enabled (the default outside `--serial-only`), the tool waits for
an SD write after the event and requires a positive `Confirmed` value in
the new track. Older firmware without the USB button log can still pass
via CSV after the 60-second wait. Without BLE or CSV, the USB log is required.

Physical button checks with BLE and CSV passed on the Classic and Pro v2.1.
The Pro v2.3 passed the recording test with Bluetooth disabled. Its BLE and
button checks and the USB-only button path still need hardware verification.

## Results

Terminal output highlights failures in red, warnings in yellow and success
in green. Set `NO_COLOR=1` to disable color. Redirected output is plain text.
The final failure summary repeats each reason.
Independent checks continue after failures. A failed check gives a nonzero
exit status even if later checks pass. A final PASS can include skipped
checks, warnings and a successful retry of the initial HTTPS challenge. A timeout after the Wi-Fi address
appears can indicate a TLS or network problem.

## Gaps

The script does not identify the installed Espressif package from the OBS
version. Record the flashed build separately. It does not verify GPS accuracy,
sustained reception, battery calibration, sensor distances, full CSV format
compliance, long button presses, display, browser
JavaScript, Wi-Fi provisioning, uploads or Flash App installation and OTA.
Keep those checks manual. The USB reset also misses cold power-on behavior.

## Improv Serial and self-test

The first server boot sends GET_CURRENT_STATE 120 ms after reset and then
GET_DEVICE_INFO. The first device information must arrive within five seconds.
The test repeats GET_DEVICE_INFO every second until HTTPS starts, checks that
all replies match and reports the slowest response (target below one second).
It also checks that two early self-test requests produce one snapshot and
that USB readiness changes from false to true before HTTPS starts.
Once HTTPS is ready it checks ten pairs of state and network queries, the
unknown-command error, and the USB self-test. When authenticated it compares
the variant and self-test schema with the web API. Live measurements can
change between samples. The normal ride boot does not send an Improv request.

For a USB-only JSON snapshot, run the following command. This resets the board
into configuration mode and works on the OBS hotspot without joining it.

```sh
python3 tools/obs_improv.py /dev/ttyUSB0
```

With a serial terminal already connected in configuration mode at 115200 baud,
send `OBS CAPABILITIES` followed by LF or CRLF. During startup the reply is
`OBS CAPABILITIES {"selftest":1,"ready":false}`. The number identifies the
self-test schema version. Once the first measurement cycle has run, `ready`
becomes true even without Wi-Fi. This flag does not indicate HTTPS availability.

Send `OBS SELFTEST` with the same line ending to request a snapshot. Both
commands can also initiate configuration mode during boot. Requests for a
snapshot before readiness are combined into one pending request. The reply is
one line starting with `OBS SELFTEST ` followed by the JSON object from
`GET /api/v1/selftest`. This OBS-specific command is available to anyone with
physical USB access. It returns sensor, display, button, GPS status, SD and
battery data without coordinates, credentials, the PIN or an SD write test.
It does not implement a private Improv command.

### Optional Wi-Fi changes

Both options interrupt Wi-Fi. Run on a bench unit with a working saved
network and authenticated HTTPS access. Disable CSV and BLE to test just the
configuration server and normal startup.

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --no-csv --no-ble --improv-failures
python3 tools/obs_smoke.py /dev/ttyUSB0 --no-csv --no-ble --improv-guest ~/gast.txt
```

The failure test rejects an oversized SSID, tries an unavailable network twice
without a reset, checks hotspot status and offline USB diagnostics, then
verifies recovery after reboot.
For the guest test use a private file (mode 0600) with a new SSID on line one
and its password on line two. The test tries a wrong password, retries with the
correct one and checks the new URL over USB. After reboot it verifies that the
new network is untrusted and removes it through HTTPS only if all previous
entries still match. The test requires a route to the OBS after reboot. If
guest isolation prevents cleanup, disable the guest AP, restart on the
original network and remove the test entry in Wi-Fi settings. The previous
configuration backup can still contain the guest credentials.

### Improv names

The default smoke test checks that command `0x06` returns the stable OBS ID
from device information. The ID is read-only. Writing it returns INVALID_RPC
(`0x01`). The bike name and BLE advertising name are separate from this ID.

Command `0x05` reads the Wi-Fi hostname with an empty payload. To change it,
send the single hostname label as raw RPC data, without a second length byte.
The default is `obs`. Use 1–31 ASCII letters, digits or hyphens, with no
leading or trailing hyphen. The ESP32 framework reserves one byte of its
32-byte hostname buffer for NUL. Invalid names return BAD_HOSTNAME (`0x05`).
The device updates mDNS and the hotspot DNS name. A DHCP server may display
the old name until lease renewal. The IP-based Improv URL and existing TLS
certificate stay unchanged.

The optional test below writes a temporary hostname, checks persistence on
reboot and restores the original name. Keep USB connected until it finishes.

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --no-csv --no-ble --improv-hostname
```
