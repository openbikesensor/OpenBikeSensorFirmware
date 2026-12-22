# OBS bench smoke test

Run from the repository root with Python 3.9+ and a powered test unit.
Close serial monitors first. The script resets the board with DTR/RTS,
interrupting any active ride. It needs the firmware's info logs at 115200 baud.

```sh
python3 -m pip install pyserial urllib3
python3 -m serial.tools.list_ports -v
python3 tools/obs_smoke.py /dev/ttyUSB0 --expect 'OBS Classic' --gps-port /dev/ttyUSB4
python3 tools/obs_smoke.py /dev/ttyUSB1 --expect 'OBS Pro v2.1'
```

Select the USB port explicitly to avoid resetting unrelated devices.
Omit `--expect` to accept either model. Omit `--gps-port` unless a second
adapter's RX listens to GPS TX with a common ground. Leave its TX disconnected.
The tap checks for a checksum-valid UBX navigation frame at 115200 baud within
six seconds. No satellite fix is required.

The default run sends the Improv prefix during boot to enter server mode.
It resets the board again afterward and leaves it in normal mode. This can
create a track on the SD card. Configure Wi-Fi on the OBS beforehand and run
from a machine that can reach its LAN address on port 443. The script reads the address
and certificate fingerprint from USB and expects a Basic authentication
challenge over pinned HTTPS. AP fallback fails the test. The first challenge
can cause firmware to generate and store a PIN.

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
it skips those requests. All About markup parsing lives in `diagnostics()`.

- Check the SD card type and a positive battery reading. Readings outside
  3.0–4.3 V produce a warning so USB-powered benches can still pass.
- After a three-second settling period, require the valid GPS message count
  to rise. New checksum errors during HTTPS requests produce a warning.
- Compare free internal heap on requests 2 and 10. A drop over 4096 bytes
  fails the check. This is a smoke-test threshold, not proof of a leak.

Normal boot checks GPS identification, then watches for ten seconds after
the NAV-TIMEGPS request for crashes, reboots or unexpected server startup.
It does not require a GPS fix or prove that recording has started.
Use `--serial-only` to skip the server phase.

## Optional Bluetooth scan

Enable Bluetooth in the OBS settings first. On Linux with a powered BlueZ
adapter, install Bleak in the same Python environment as the script.
For Debian's system Python, use `sudo apt install python3-bleak`. In a
virtual environment, use pip.

```sh
python3 -m pip install bleak
python3 tools/obs_smoke.py /dev/ttyUSB0 --ble
```

The ten-second scan checks a nonempty name and both the OBS and Heart Rate
service UUIDs. The default target is the ESP32 station MAC from About plus
two. Use `--ble AA:BB:CC:DD:EE:FF` with the actual Bluetooth address to
override it or to scan with `--serial-only`. The script never pairs or
changes settings.

Independent checks continue after failures. A failed check gives a nonzero
exit status even if later checks pass. A timeout after the Wi-Fi address
appears can indicate a TLS or network problem.

## Gaps

The script does not identify the installed Espressif package from the OBS
version. Record the flashed build separately. It does not verify GPS accuracy,
sustained reception, battery calibration, sensor distances, SD writes or track
contents, BLE connections and subscriptions, buttons, display, browser
JavaScript, Wi-Fi provisioning, uploads or Flash App installation and OTA.
Keep those checks manual. The USB reset also misses cold power-on behavior.
