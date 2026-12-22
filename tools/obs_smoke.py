#!/usr/bin/env python3
"""Reset one OBS over USB and smoke-test its firmware. See obs_smoke.md."""

import argparse
import asyncio
from contextlib import contextmanager
import os
import re
import sys
import time

import serial
import urllib3


def check(condition, message):
    if not condition:
        raise ValueError(message)


@contextmanager
def test(failures, name):
    try:
        yield
    except (OSError, ValueError, KeyError, urllib3.exceptions.HTTPError) as error:
        failures.append(name)
        print(f"FAIL {name}: {error}")


def boot(port, failures, normal=False):
    # ESP32 auto-reset circuit: release GPIO0, pulse EN.
    port.dtr = False
    port.rts = True
    time.sleep(0.12)
    port.reset_input_buffer()
    port.rts = False
    deadline = time.monotonic() + 60
    version = hardware = ip = None
    gps = False
    fingerprint = []
    normal_since = None
    while time.monotonic() < deadline:
        line = port.readline().decode(errors="replace")
        check(not re.search(r"Guru Meditation|Brownout detector|panic'ed|abort\(\)|watchdog got triggered", line),
              "Crash or brownout on serial")
        if normal:
            check(not re.search(r"start in server mode|tryWiFiConnect|Adding wifi SID|Native HTTPS|Initialize SoftAP", line),
                  "Unexpected server mode")
            check("BLE advertising failed" not in line, "BLE advertising failed")
            if "Requesting NAV-TIMEGPS" in line:
                normal_since = normal_since or time.monotonic()
        if "openbikesensor.org - OBS/" in line:
            check(not version, "Unexpected reboot")
            version = line.split(" - OBS/")[1].split()[0]
            if not normal:
                port.write(b"I")  # setup() checks for the Improv prefix
            print("Firmware", version)
        elif "Hardware: OBS " in line:
            hardware = line.split("Hardware: ")[1].strip()
            print(hardware)
        elif "MON-VER protocol version" in line:
            gps = True
        elif "AP successful IP:" in line:
            raise ValueError("Wi-Fi fell back to the device access point")
        elif match := re.search(r"Connected to .+, IP: ([\d.]+)", line):
            ip = match[1]
            print("Wi-Fi", ip)
        elif match := re.search(r"TLS fingerprint \d/4 ([a-fA-F0-9]{16})", line):
            fingerprint.append(match[1])
        elif not normal and "Native HTTPS ready" in line:
            break
        if normal_since and time.monotonic() - normal_since >= 10:
            break
    else:
        raise ValueError("Timed out waiting for " + ("GPS initialization" if normal else "HTTPS startup"))

    check(version and hardware, "Missing OBS boot or hardware identification")
    if not gps:
        failures.append("GPS identification")
        print("FAIL No GPS MON-VER response")
    if not normal:
        check(ip and len(fingerprint) == 4, "Missing Wi-Fi address or TLS fingerprint")
    return hardware, ip, "".join(fingerprint)


def check_tap(path):
    # Start after GPS configuration, when the receiver should be at 115200.
    with serial.Serial(path, 115200, timeout=6, exclusive=True) as tap:
        tap.reset_input_buffer()
        data = tap.read(65536)
    check(data, f"No GPS bytes received on {path} in six seconds")
    for sync in re.finditer(b"\xb5\x62\x01", data):  # UBX-NAV
        frame = data[sync.start():]
        end = 6 + int.from_bytes(frame[4:6], "little")
        if len(frame) < end + 2:
            continue
        a = b = 0
        for byte in frame[2:end]:
            a = (a + byte) & 255
            b = (b + a) & 255
        if frame[end:end + 2] == bytes((a, b)):
            print("GPS tap received a valid UBX-NAV frame")
            return
    raise ValueError("No complete UBX-NAV frame with valid checksum on GPS tap")


def diagnostics(samples, failures):
    # Keep the only UI dependency here.
    rows = [dict(re.findall(r"<b>([^<]+):</b>\s*([^<]*)", body.decode(errors="replace")))
            for body in samples]
    first, last = rows[0], rows[-1]
    with test(failures, "SD"):
        card = last["SD card type"]
        check(card in ("MMC", "SD", "SDHC"), "SD card missing or unknown")
        print("SD", card)
    with test(failures, "battery"):
        voltage = float(last["Battery voltage"].rstrip("V"))
        check(voltage > 0, "Invalid battery voltage")
        print(f"Battery {voltage:.2f} V")
        if not 3.0 <= voltage <= 4.3:
            print("WARN outside expected battery range (3.0–4.3 V), check USB power and calibration")
    with test(failures, "GPS reception"):
        start, end = int(first["GPS valid checksum"]), int(last["GPS valid checksum"])
        print(f"Valid GPS messages {start} -> {end}")
        check(end > start, "GPS message counter stalled or reset")
    with test(failures, "GPS checksum"):
        start, end = int(first["GPS failed checksum"]), int(last["GPS failed checksum"])
        print(f"GPS checksum errors {start} -> {end}")
        if end > start:
            print(f"WARN {end - start} new GPS checksum error(s) in server mode")
    with test(failures, "heap"):
        # Compare like requests after the first connection has warmed up.
        heap = [int(row["Free internal bytes"]) for row in rows[1:]]
        print(f"Free internal heap {heap[0]} -> {heap[-1]} bytes")
        check(heap[0] - heap[-1] <= 4096, "Lost over 4 KiB of internal heap")
    return last.get("MAC")


def check_ble(mac):
    try:
        from bleak import BleakScanner
        from bleak.exc import BleakError
    except ImportError:
        raise ValueError("Install bleak to use --ble") from None
    check(mac, "No Wi-Fi MAC from About, supply --ble ADDRESS")
    required = {"1fe7faf9-ce63-4236-0004-000000000000", "0000180d-0000-1000-8000-00805f9b34fb"}
    try:
        devices = asyncio.run(BleakScanner.discover(timeout=10, return_adv=True))
    except BleakError as error:
        raise ValueError(str(error)) from error
    for device, adv in devices.values():
        if device.address.upper() == mac.upper():
            check(adv.local_name, "No BLE name in scan response")
            check(required <= set(adv.service_uuids), f"Missing services {required - set(adv.service_uuids)}")
            print(f"BLE {adv.local_name} ({mac}), OBS and Heart Rate services OK")
            return
    raise ValueError(f"No advertisement from {mac}, check Bluetooth is enabled on the OBS")


def serial_pin(port):
    # Firmware logs the PIN when displaying it for the 401 challenge.
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        match = re.search(rb"HTTP password: ([0-9]+)\b", port.readline())
        if match:
            return match[1].decode("ascii")


def check_server(ip, fingerprint, port, failures):
    # Trust the certificate identified on the physical UART, including on DHCP networks.
    with urllib3.HTTPSConnectionPool(ip, assert_fingerprint=fingerprint,
                                     cert_reqs="CERT_NONE", retries=False, timeout=30) as pool:
        response = pool.request("GET", "/about")
        check(response.status == 401 and response.headers.get("WWW-Authenticate", "").startswith("Basic"),
              f"Expected HTTPS Basic challenge, got {response.status}")
        print("HTTPS fingerprint and authentication challenge OK")
        pin = os.getenv("OBS_PIN") or serial_pin(port)
        if not pin:
            print("SKIP authenticated diagnostics (no serial PIN, OBS_PIN unset)")
            return
        headers = urllib3.make_headers(basic_auth="obs:" + pin)
        samples = []
        time.sleep(3)  # Let the GPS parser drain its startup backlog before sampling.
        for i in range(10):
            response = pool.request("GET", "/about", headers=headers)
            check(response.status == 200, f"Authenticated /about request {i+1} returned {response.status}")
            samples.append(response.data)
        print("10 authenticated HTTPS requests OK")
        return diagnostics(samples, failures)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="OBS USB serial port")
    parser.add_argument("--gps-port", help="optional receive-only GPS TX tap")
    parser.add_argument("--serial-only", action="store_true", help="normal boot without Wi-Fi tests")
    parser.add_argument("--expect", help="expected hardware name, e.g. 'OBS Classic'")
    parser.add_argument("--ble", nargs="?", const="auto", metavar="ADDRESS",
                        help="scan for OBS services, optionally specifying the BLE address")
    args = parser.parse_args()
    failures = []
    mac = None
    with serial.Serial(args.port, 115200, timeout=0.5, exclusive=True) as port:
        if not args.serial_only:
            with test(failures, "server"):
                hardware, ip, fingerprint = boot(port, failures)
                check(not args.expect or hardware == args.expect, f"Expected {args.expect}, found {hardware}")
                mac = check_server(ip, fingerprint, port, failures)
        with test(failures, "normal boot"):
            hardware, _, _ = boot(port, failures, normal=True)
            check(not args.expect or hardware == args.expect, f"Expected {args.expect}, found {hardware}")
            print("Normal boot OK")
        if args.gps_port:
            with test(failures, "GPS tap"):
                check_tap(args.gps_port)
        if args.ble:
            with test(failures, "BLE"):
                address = args.ble
                if address == "auto":
                    # ESP32 assigns the public BT address two above station Wi-Fi.
                    address = (int(mac.replace(":", ""), 16) + 2).to_bytes(6, "big").hex(":") if mac else None
                check_ble(address)
    if failures:
        sys.exit("Failed checks: " + ", ".join(failures))
    print("PASS", hardware)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, urllib3.exceptions.HTTPError) as error:
        sys.exit(f"FAIL {error}")
