# OBS bench smoke test

Run from the repository root with Python 3.9+ and a powered test unit.
Close serial monitors first. The script resets the board with DTR/RTS,
interrupting any active ride. It needs the firmware's info logs at 115200 baud.

```sh
python3 -m pip install pyserial urllib3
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
to record a track and scan for BLE, then returns to server mode to download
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

On Linux, if the host has multiple routes to the OBS, use
`--interface wlan0` with the actual interface name from `ip -brief address`.
This binds only the test's HTTPS sockets. By default the OS chooses the route.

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
measurements. It does not validate individual fields or require coordinates.
The download stays in memory. The track remains on the SD card and may
include your location. The OBS stays in server mode after download.

With `AbsolutePrivacy` enabled, a recording inside a privacy zone can contain
only headers. The test reports this as a failed recording check because it
cannot verify any measurements. Run outside the zone to test data generation.

## Bluetooth scan

The default run checks the Bluetooth checkbox in General settings. If it
is off, the script prints INFO and skips the scan. A missing Bleak library
produces a warning and skips the scan. A missing advertisement from an
enabled device fails the check. On Linux with a powered BlueZ
adapter, install Bleak in the same Python environment as the script.
For Debian's system Python, use `sudo apt install python3-bleak`. In a
virtual environment, use pip.

```sh
python3 -m pip install bleak
python3 tools/obs_smoke.py /dev/ttyUSB0 --ble
```

The ten-second scan checks a nonempty name and both the OBS and Heart Rate
service UUIDs. The default target is the ESP32 station MAC from About plus
two. If About is unavailable, the script asks the USB Improv service for
the device ID before leaving server mode. Some IDs omit leading zeros
and cannot be decoded unambiguously.
Use `--ble AA:BB:CC:DD:EE:FF` with the actual Bluetooth address to
override it or to scan with `--serial-only`. The script never pairs or
changes settings.

## Results

Terminal output highlights failures in red, warnings in yellow and success
in green. Set `NO_COLOR=1` to disable color. Redirected output is plain text.
The final failure summary repeats each reason.
Independent checks continue after failures. A failed check gives a nonzero
exit status even if later checks pass. A timeout after the Wi-Fi address
appears can indicate a TLS or network problem.

## Gaps

The script does not identify the installed Espressif package from the OBS
version. Record the flashed build separately. It does not verify GPS accuracy,
sustained reception, battery calibration, sensor distances, full CSV format
compliance, BLE connections and subscriptions, buttons, display, browser
JavaScript, Wi-Fi provisioning, uploads or Flash App installation and OTA.
Keep those checks manual. The USB reset also misses cold power-on behavior.
