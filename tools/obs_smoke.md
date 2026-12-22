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
traffic can still allow replies to arrive on Wi-Fi. See the
[bench comparison](../wifi-tls-investigation.md#controlled-ethernet-only-comparison-and-restoration).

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

The script makes ten authenticated HTTPS requests to About. Without a PIN
it skips those requests and the default recording check fails. For firmware
without PIN logging, supply `OBS_PIN` or use `--no-csv`.

- Check the SD card type and a positive battery reading. Readings outside
  3.0–4.3 V produce a warning so USB-powered benches can still pass.
- After a three-second settling period, require the valid GPS message count
  to rise. New checksum errors during HTTPS requests produce a warning.
- Compare median free internal heap on requests 2–4 and 8–10. A drop over
  4096 bytes prints a warning and all nine samples after warm-up. These
  readings include transient allocations during HTTPS handling.

## Recording check

The script lists the SD root before normal boot. Let the OBS acquire GPS
or briefly press the button when the display says **Wait for GPS**. A fix
is optional. The OBS can record while the host scans for BLE advertisements.
Without the recording check, the script monitors boot for ten seconds after
the NAV-TIMEGPS request.

The script watches the serial log for up to 150 seconds for a full track
buffer write (about 10 KB). After a smaller write it waits up to another
minute within that limit. Resetting can discard rows still in RAM.

The script then reboots into server mode, lists the SD root again and
downloads the single new `.obsdata.csv` file over authenticated HTTPS.
It checks for at least three rows spanning two seconds and some sensor
measurements. When BLE data is available, it also compares the track UUID
and both offsets with the CSV header. Coordinates are optional.
The download stays in memory. The track remains on the SD card and may
include your location. The OBS stays in server mode after download.

With `AbsolutePrivacy` enabled, a recording inside a privacy zone can contain
only headers. The test reports this as a failed recording check because it
cannot verify any measurements. Run outside the zone to test data generation.

## Bluetooth scan and subscription

The default run checks the Bluetooth checkbox in General settings. If it
is off, the script prints INFO and skips the scan. A missing Bleak library
produces a warning and skips the scan. A missing advertisement from an
enabled device fails the check. To confirm BLE coverage, look for
`BLE distance and heart rate OK` in the output.

The ten-second scan checks a nonempty name and both the OBS and Heart Rate
service UUIDs. Disconnect other BLE clients before running the test.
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

The default target is the ESP32 station MAC from About plus
two. If About is unavailable, the script asks the USB Improv service for
the device ID before leaving server mode. Some IDs omit leading zeros
and cannot be decoded unambiguously.
Use `--ble AA:BB:CC:DD:EE:FF` with the actual Bluetooth address to
override it or to scan with `--serial-only`. The script never pairs or
changes settings.

## Optional button check

The `--button` check passed on an OBS Classic with a physical button press.
The same check is still pending on the Pro.

Run one board at a time outside a privacy zone. The default unattended
test subscribes to pass events without waiting for a press. To require one,
run the following command and substitute your USB port.

```sh
python3 tools/obs_smoke.py /dev/ttyUSB0 --button
```

Wait for the prompt after the Heart Rate check. If the OBS still displays
**Wait for GPS**, briefly press and release once to skip GPS. During recording,
briefly press and release once to confirm a pass. The test allows
60 seconds for an eight-byte BLE pass event after the prompt.

With CSV enabled by default, the test also waits for the matching timestamp in the USB
log and a subsequent SD write. The new track must contain a positive
`Confirmed` value. Look for `BLE pass event at` and `CSV contains a confirmed pass`
in the output. Use `--button --no-csv` to skip the recording check.
Bluetooth and Bleak are required. With `--serial-only`, supply the Bluetooth
address explicitly using `--ble ADDRESS`.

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
