#!/usr/bin/env python3
"""Reset one OBS over USB and smoke-test its firmware. See obs_smoke.md."""

import argparse
import asyncio
import csv
import gzip
import hashlib
import io
import json
from concurrent.futures import ThreadPoolExecutor, as_completed
from contextlib import closing, contextmanager
from datetime import datetime
import os
from pathlib import Path
import re
import socket
import struct
from statistics import median
import sys
from threading import Barrier, Event
import time
from urllib.parse import parse_qsl, urlencode
from uuid import UUID
import zlib

import serial
import urllib3

import obs_improv as improv


def report(level, message):
    colors = {"FAIL": 31, "WARN": 33, "PASS": 32, "INFO": 36}
    if sys.stdout.isatty() and "NO_COLOR" not in os.environ and os.getenv("TERM") != "dumb":
        level = f"\033[1;{colors[level]}m{level}\033[0m"
    print(f"{level}  {message}", flush=True)


def check(condition, message):
    if not condition:
        raise ValueError(message)


@contextmanager
def test(failures, name):
    try:
        yield
    except (OSError, ValueError, KeyError, EOFError, zlib.error, urllib3.exceptions.HTTPError) as error:
        failures.append(f"{name}: {error}")
        report("FAIL", failures[-1])


class StartupProbe:
    """Interleave text and binary requests on the same connection until HTTPS starts."""

    def __init__(self, port, started):
        self.port = port
        self.started = started
        self.state = self.first = self.info = self.snapshot = self.https = None
        self.ready = []
        self.pending = []
        self.delays = []
        self.request = self.elapsed()
        improv.request(port, 2)
        port.write(b"OBS CAPABILITIES\nOBS SELFTEST\nOBS SELFTEST\r\n")

    def elapsed(self):
        return time.monotonic() - self.started

    def read(self, hardware):
        if self.first and not self.https:
            while not self.port.in_waiting and self.elapsed() < self.next_query:
                time.sleep(0.005)
            if self.elapsed() >= self.next_query:
                self.pending.append(self.elapsed())
                improv.request(self.port, 3)
                self.next_query += 1
        event = improv.read_event(self.port)
        now = self.elapsed()
        if isinstance(event, bytes):
            if event.startswith(improv.CAPABILITIES):
                self.ready.append(improv.capabilities(event))
            elif event.startswith(improv.SELFTEST):
                check(self.snapshot is None and self.ready == [False], "Unexpected early self-test")
                improv.parse_self_test(event, hardware)
                self.snapshot = now
                self.port.write(b"OBS CAPABILITIES\n")
            elif b"Native HTTPS ready" in event:
                self.https = now
                check(self.snapshot and self.ready == [False, True], "Missing USB readiness before HTTPS")
            return event
        kind, code, fields = event
        if (kind, code) == (1, 2):
            check(self.state is None, "Duplicate startup state")
            self.state = now
            improv.request(self.port, 3)
        elif (kind, code) == (4, 3):
            if self.first is None:
                self.first, self.info = now, fields
                self.next_query = now + 1
            else:
                check(self.pending and fields == self.info, "Unexpected device information during startup")
                self.delays.append(now - self.pending.pop(0))
        else:
            check((kind, code) == (2, 0), f"Unexpected early Improv response {kind}/{code}")
        return b""

    def finish(self):
        check(self.state and self.first, "Missing early Improv state or device information")
        check(self.delays and not self.pending, "Missing device information during startup")
        print(f"From reset: request {self.request:.3f} s, state {self.state:.3f} s, device {self.first:.3f} s, "
              f"self-test {self.snapshot:.3f} s, HTTPS ready {self.https:.3f} s, "
              f"{len(self.delays)} follow-ups, slowest {max(self.delays):.3f} s")
        check(self.first < 5, "Improv device information took at least 5 seconds")
        check(max(self.delays) < 1, "Improv follow-up took at least 1 second")
        return self.info


def boot(port, failures, normal=False, recording=False, usb=False):
    # ESP32 auto-reset circuit: release GPIO0, pulse EN.
    port.dtr = False
    port.rts = True
    time.sleep(0.12)
    port.reset_input_buffer()
    port.rts = False
    started = time.monotonic()
    deadline = started + 60
    if usb:
        time.sleep(0.12)
        probe = StartupProbe(port, started)
    version = hardware = ip = None
    gps = False
    fingerprint = []
    normal_since = None
    while time.monotonic() < deadline:
        event = probe.read(hardware) if usb else port.readline()
        line = event.decode(errors="replace")
        check(not re.search(r"Guru Meditation|Brownout detector|panic'ed|abort\(\)|watchdog got triggered", line),
              "Crash or brownout on serial")
        if "Failed to set hostname" in line or "esp_wifi_set_ps(WIFI_PS_NONE)" in line:
            failures.append("Wi-Fi hostname or power-save configuration failed")
            report("FAIL", failures[-1])
        if normal:
            check(not re.search(r"start in server mode|tryWiFiConnect|Adding wifi SID|Native HTTPS|Initialize SoftAP", line),
                  "Unexpected server mode")
            check(not re.search(r"BLE (initialization|server creation|server startup|advertising(?: payload)?) failed", line),
                  f"BLE startup failed: {line.strip()}")
            if "Requesting NAV-TIMEGPS" in line:
                normal_since = normal_since or time.monotonic()
                if recording:
                    break  # Monitor writes in wait_for_recording instead.
        if "openbikesensor.org - OBS/" in line:
            check(not version, "Unexpected reboot")
            version = line.split(" - OBS/")[1].split()[0]
            if not normal and not usb:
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
        elif not normal and ((probe.https and not probe.pending) if usb else "Native HTTPS ready" in line):
            break
        if normal_since and time.monotonic() - normal_since >= 10:
            break
    else:
        raise ValueError("Timed out waiting for " + ("GPS initialization" if normal else "HTTPS startup"))

    check(version and hardware, "Missing OBS boot or hardware identification")
    if not gps:
        failures.append("GPS identification: no MON-VER response")
        report("FAIL", failures[-1])
    if not normal:
        check(ip and len(fingerprint) == 4, "Missing Wi-Fi address or TLS fingerprint")
    if usb:
        info = probe.finish()
        check(info[:3] == ["OpenBikeSensor", version, hardware] and info == improv.device_info(port),
              "Early Improv device information differs from boot or running firmware")
        improv.check_names(port, info[3])
        improv.poll(port, f"https://{ip}/")
    return hardware, ip, "".join(fingerprint), version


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


class CertificateCheck:
    def __init__(self, expected=None):
        self.expected = expected
        self.fingerprint = None

    def observe_boot(self, fingerprint):
        fingerprint = fingerprint.lower()
        check(self.fingerprint in (None, fingerprint), "HTTPS certificate changed between server boots")
        self.fingerprint = fingerprint

    def check_details(self, row):
        check(row["Certificate SHA-256"].strip().lower() == self.fingerprint,
              "Device certificate differs from USB fingerprint")
        key = row["Public key"].strip()
        print("HTTPS certificate", key)
        if self.expected:
            check(key.startswith(self.expected + " "), f"Expected {self.expected} certificate, got {key}")


DEVICE = "/api/v1/device"


def device_sample(body):
    row = json.loads(body)
    check(isinstance(row, dict) and "Internal free" in row, "Incomplete device response")
    return row


def tls_memory(rows):
    if all("listenerHeap" not in row for row in rows):
        report("WARN", "Firmware lacks TLS heap samples")
        return
    baseline = int(rows[0]["listenerHeap"])
    check(all(int(row["listenerHeap"]) == baseline for row in rows),
          "Listener heap baseline changed during sampling")
    free = [int(row["tlsHeap"]) for row in rows]
    check(baseline > 0 and min(free) > 0, "Missing TLS heap measurement")
    largest = min(int(row["Largest block"]) for row in rows)
    low = min(int(row["Internal minimum"]) for row in rows)
    print(f"Internal heap (bytes): listener {baseline}, TLS session free {min(free)}–{max(free)}, "
          f"estimated median cost {baseline - median(free):g}, "
          f"largest contiguous block (worst sample) {largest}, minimum since boot {low}")
    warn_low_heap(low)


def warn_low_heap(low):
    if low < 4096:
        report("WARN", f"Internal heap low-water mark since boot below 4 KiB ({low} bytes)")


def concurrent_https(get, count, failures):
    # The shared urllib3 pool is non-blocking, so each worker can open its own socket.
    ready = Barrier(count)

    def request():
        ready.wait()
        started = time.monotonic()
        row = device_sample(get(DEVICE))
        elapsed = time.monotonic() - started
        return elapsed, row

    rows = []
    with ThreadPoolExecutor(max_workers=count) as workers:
        pending = [workers.submit(request) for _ in range(count)]
        for index, future in enumerate(as_completed(pending), 1):
            with test(failures, f"Concurrent HTTPS {index}/{count}"):
                elapsed, row = future.result()
                details = ""
                if "tlsHeap" in row:
                    details = (f", TLS free {row['tlsHeap']}, "
                               f"largest block {row['Largest block']}, "
                               f"minimum {row['Internal minimum']} bytes")
                print(f"Concurrent HTTPS {index}/{count} completed in {elapsed:.3f}s{details}")
                rows.append(row)
    # Always check recovery, even when a queued handshake failed.
    with test(failures, "HTTPS after burst"):
        row = device_sample(get(DEVICE))
        print(f"HTTPS after burst OK, {row['Internal free']} internal bytes free")
        tls_memory(rows + [row])


def check_voltage(row):
    voltage = float(row["Battery (V)"])
    check(voltage > 0, "Invalid battery voltage")
    print(f"Battery {voltage:.2f} V")
    # A USB-powered Classic can report the supply voltage.
    upper = 5.25 if row.get("variant") == "OBS Classic" else 4.3
    if not 3.0 <= voltage <= upper:
        report("WARN", f"Outside expected range (3.0–{upper} V), check USB power and calibration")


def diagnostics(get, failures, certificate):
    details = json.loads(get(DEVICE + "?details=1"))
    gps = "/api/v1/gps?log=0"
    before = json.loads(get(gps))
    rows = [device_sample(get(DEVICE)) for _ in range(10)]
    after = json.loads(get(gps))
    print("10 authenticated device samples OK")
    last = rows[-1]
    with test(failures, "HTTPS certificate"):
        certificate.check_details(details["httpsCertificate"])
    with test(failures, "SD"):
        card = details["hardware"]["SD"]
        check(card in ("MMC", "SD", "SDHC"), "SD card missing or unknown")
        print("SD", card)
    with test(failures, "battery"):
        check_voltage(last)
    with test(failures, "GPS reception"):
        start, end = before["Messages"], after["Messages"]
        print(f"Valid GPS messages {start} -> {end}")
        check(end > start, "GPS message counter stalled or reset")
    with test(failures, "GPS checksum"):
        start, end = before["Checksum failures"], after["Checksum failures"]
        print(f"GPS checksum errors {start} -> {end}")
        if end > start:
            report("WARN", f"{end - start} new GPS checksum error(s) in server mode")
    if "Receive buffer overflows" in before:
        with test(failures, "GPS UART"):
            start = before["Receive buffer overflows"]
            end = after["Receive buffer overflows"]
            print(f"GPS UART overflows {start} -> {end}")
            if end > start:
                report("WARN", f"{end - start} new GPS UART overflow(s) in server mode")
    with test(failures, "TLS heap"):
        tls_memory(rows)
    with test(failures, "heap"):
        # Compare like requests after the first connection has warmed up.
        heap = [int(row["Internal free"]) for row in rows[1:]]
        early, late = median(heap[:3]), median(heap[-3:])
        print(f"Free internal heap (median) {early} -> {late} bytes")
        if early - late > 4096:
            report("WARN", f"Median heap dropped by {early - late} bytes. Samples: {heap}")
    return details["connection"].get("MAC")


def serial_mac(port):
    # OBS_ID is the eFuse MAC in reverse byte order, without zero padding.
    identifier = improv.device_info(port)[3].split("-")[-1]
    if len(identifier) == 12:
        return bytes.fromhex(identifier)[::-1].hex(":")


def bluetooth_disabled(get):
    enabled = json.loads(get("/api/v1/settings"))["bluetooth"]
    check(isinstance(enabled, bool), "Invalid Bluetooth setting")
    return not enabled


async def check_measurements(packets, since=None):
    # HeartRateService notifies immediately BEFORE the OBS distance for
    # the closing sample. Ignore the first (partially observed) window.
    previous = pending = None
    synced = False
    samples = []
    verified = []
    gaps = []
    while len(verified) < 3:
        kind, packet = await packets.get()
        if kind == "heart":
            check(packet and packet[0] in (0, 1) and len(packet) == 2 + packet[0],
                  "Malformed BLE heart rate flags or length")
            check(pending is None, "Missing OBS sample between heart rate notifications")
            pending = int.from_bytes(packet[1:], "little")
            continue
        check(len(packet) == 8, f"Expected 8 BLE {kind} bytes, got {len(packet)}")
        timestamp, left, right = struct.unpack("<IHH", packet)
        if kind == "button":
            continue
        check(left and right, f"Zero raw BLE distance {left}/{right}, expected cm or 65535")
        if previous is None and since is not None:
            check((timestamp - since) % (1 << 32) < 30000,
                  "First BLE distance predates the subscription or is stale")
        if previous is not None:
            gap = (timestamp - previous) % (1 << 32)
            check(0 < gap < (1 << 31), "BLE distance timestamps did not advance")
            gaps.append(gap)
        previous = timestamp
        samples.append(999 if left == 65535 else left)
        if pending is not None:
            if synced:
                check(pending == min(samples), f"Heart rate {pending} differs from left minimum {min(samples)}")
                verified.append(pending)
            synced = True
            pending = None
            samples.clear()
    print(f"BLE distance and heart rate OK, last left/right {left}/{right}, left minima {verified}")
    # Sensor timestamps reflect firmware sampling, not host notification arrival.
    missed = sum(max(0, (gap + 50) // 100 - 1) for gap in gaps)
    print(f"BLE {len(gaps) + 1} samples, mean {sum(gaps) / len(gaps):.1f} ms, "
          f"longest gap {max(gaps)} ms, estimated missing samples {missed}")


def prompt_button(timeout):
    print(f"If still waiting for GPS, skip it first. During recording, briefly press and "
          f"release the OBS button once within {timeout}s.", flush=True)


async def wait_for_button(packets, timeout=60):
    # Ignore events queued before the prompt, including any GPS skip.
    while not packets.empty():
        packets.get_nowait()

    async def next_event():
        while True:
            kind, packet = await packets.get()
            if kind == "button":
                check(len(packet) == 8, f"Expected 8 BLE button bytes, got {len(packet)}")
                return struct.unpack("<IHH", packet)

    prompt_button(timeout)
    try:
        timestamp, left, right = await asyncio.wait_for(next_event(), timeout)
    except asyncio.TimeoutError as error:
        raise ValueError("No BLE pass event after button prompt") from error
    print(f"BLE pass event at {timestamp} ms, raw left/right {left}/{right}")
    return timestamp


def check_ble_advertisement(adv):
    check(adv.local_name and adv.local_name.startswith("OpenBikeSensor-"),
          f"Missing OpenBikeSensor- prefix in BLE name {adv.local_name!r}")
    check(len(adv.local_name.encode("utf-8")) <= 29, "BLE name exceeds scan response capacity")
    required = {"1fe7faf9-ce63-4236-0004-000000000000", "0000180d-0000-1000-8000-00805f9b34fb"}
    check(required <= set(adv.service_uuids), f"Missing services {required - set(adv.service_uuids)}")


async def ble_sessions(probe, reconnects, button):
    baseline = None
    for index in range(reconnects + 1):
        if index:
            delay = 65 if index == reconnects else 1
            print(f"BLE reconnect {index}/{reconnects}, scanning again in {delay}s", flush=True)
            await asyncio.sleep(delay)
        metadata, event = await probe(button and index == reconnects)
        if index == 0:
            baseline = metadata
        else:
            for key in ("TrackId", "OffsetLeft", "OffsetRight"):
                check(metadata[key] == baseline[key], f"BLE {key} changed on reconnect {index}")
            print(f"BLE reconnect {index}/{reconnects} OK", flush=True)
    return baseline, event


def check_ble(mac, version, button=False, reconnects=0, before_button=None):
    try:
        from bleak import BleakClient, BleakScanner
        from bleak.exc import BleakError
    except ImportError:
        check(not reconnects, "BLE reconnect tests require Bleak")
        report("WARN", "BLE skipped, install python3-bleak or pip install bleak")
        return None, None
    check(mac, "Could not identify the device, supply --ble ADDRESS")
    stage = "scanning for advertisements"

    async def probe(wait_for_press):
        nonlocal stage
        stage = "scanning for advertisements"
        devices = await BleakScanner.discover(timeout=10, return_adv=True)
        for device, adv in devices.values():
            if device.address.upper() == mac.upper():
                break
        else:
            raise ValueError(f"No advertisement from {mac}, check Bluetooth is enabled on the OBS")
        check_ble_advertisement(adv)
        print(f"BLE {adv.local_name} ({mac}), OBS and Heart Rate services OK")

        def obs(index):
            return f"1fe7faf9-ce63-4236-0004-{index:012x}"

        def standard(number):
            return f"0000{number:04x}-0000-1000-8000-00805f9b34fb"

        stage = "connecting and discovering GATT services"
        async with BleakClient(device, timeout=15) as client:
            print("BLE connected, GATT discovery complete", flush=True)

            async def read(uuid, name, length=None):
                nonlocal stage
                stage = f"reading {name} ({uuid})"
                data = bytes(await asyncio.wait_for(client.read_gatt_char(uuid), timeout=15))
                check(length is None or len(data) == length, f"Unexpected BLE length for {uuid}: {len(data)}")
                return data

            manufacturer = await read(standard(0x2a29), "manufacturer")
            check(manufacturer == b"openbikesensor.org", "Unexpected BLE manufacturer")
            check(await read(standard(0x2a26), "firmware version") == version.encode(), "BLE firmware differs from USB")
            battery = (await read(standard(0x2a19), "battery", 1))[0]
            check(battery <= 100, f"Invalid BLE battery level {battery}")
            offsets = struct.unpack("<HH", await read(obs(4), "offsets", 4))
            track = (await read(obs(5), "track UUID", 36)).decode("ascii")
            check(str(UUID(track)) == track.lower(), "Malformed BLE track ID")
            print(f"BLE device info OK, battery {battery}%, offsets {offsets}, track UUID OK")

            start = int.from_bytes(await read(obs(1), "clock", 4), "little")
            packets = asyncio.Queue()
            for uuid, kind in ((obs(3), "button"), (obs(2), "distance"), (standard(0x2a37), "heart")):
                stage = f"subscribing to {kind} notifications"

                characteristic = client.services.get_characteristic(uuid)
                check(characteristic and "notify" in characteristic.properties,
                      f"Missing BLE notify property for {kind}")
                check(characteristic.get_descriptor(standard(0x2902)) is not None,
                      f"Missing BLE notification descriptor for {kind}")

                def enqueue(_, data, kind=kind):
                    packets.put_nowait((kind, bytes(data)))

                await asyncio.wait_for(client.start_notify(uuid, enqueue), timeout=15)
            stage = "waiting for distance and Heart Rate notifications"
            print("BLE subscriptions active, waiting for measurements", flush=True)
            await asyncio.wait_for(check_measurements(packets, start), timeout=15)
            end = int.from_bytes(await read(obs(1), "clock", 4), "little")
            check(0 < (end - start) % (1 << 32) < 30000, "BLE clock did not advance normally")
            metadata = {"TrackId": track, "OffsetLeft": str(offsets[0]), "OffsetRight": str(offsets[1])}
            if wait_for_press and before_button:
                await asyncio.to_thread(before_button)
            event = await wait_for_button(packets) if wait_for_press else None
            stage = "disconnecting"
            return metadata, event

    try:
        return asyncio.run(ble_sessions(probe, reconnects, button))
    except asyncio.TimeoutError as error:
        raise ValueError(f"Timed out while {stage}") from error
    except (BleakError, EOFError) as error:
        raise ValueError(f"Error while {stage}: {error}") from error


def serial_pin(port):
    # Firmware logs the PIN when displaying it for the 401 challenge.
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        match = re.search(rb"HTTP password: ([0-9]+)\b", port.readline())
        if match:
            return match[1].decode("ascii")


def timed_challenge(pool):
    """Time the real pinned request, including failures, without opening a probe socket."""
    started = time.monotonic()
    phases = {}

    class TimedConnection(urllib3.connection.HTTPSConnection):
        def _new_conn(self):
            sock = super()._new_conn()
            phases["TCP"] = time.monotonic()
            return sock

        def connect(self):
            super().connect()
            phases["TLS"] = time.monotonic()

    original = pool.ConnectionCls
    pool.ConnectionCls = TimedConnection
    try:
        response = pool.request("GET", DEVICE)
        phases["HTTP"] = time.monotonic()
        return response
    finally:
        pool.ConnectionCls = original
        previous = started
        details = []
        for name in ("TCP", "TLS", "HTTP"):
            if name not in phases:
                details.append(f"{name} failed after {time.monotonic() - previous:.3f}s")
                break
            details.append(f"{name} {phases[name] - previous:.3f}s")
            previous = phases[name]
        print("HTTPS challenge", ", ".join(details))


def check_routes(pool, headers):
    def request(method, path, status, *, extra=None, auth=True, body=None):
        options = {"Accept-Encoding": "gzip", "Connection": "close", **(headers if auth else {})}
        try:
            response = pool.request(method, path, headers={**options, **(extra or {})}, body=body,
                                    decode_content=False, redirect=False)
        except (OSError, urllib3.exceptions.HTTPError) as error:
            raise ValueError(f"{method} {path} expected {status}: {error}") from error
        check(response.status == status, f"{method} {path} expected {status}, got {response.status}")
        return response

    def asset(path, media, policy):
        response = request("GET", path, 200)
        fields = response.headers
        check(fields["Content-Type"].split(";")[0] == media and fields["Content-Encoding"] == "gzip",
              f"Wrong type or encoding for {path}")
        check(int(fields["Content-Length"]) == len(response.data), f"Incorrect size for {path}")
        check(fields["Vary"].lower() == "accept-encoding", f"Missing Vary for {path}")
        tag = fields["ETag"]
        check(tag == '"' + hashlib.sha256(response.data).hexdigest()[:16] + '"', f"Wrong ETag for {path}")
        check(policy in fields["Cache-Control"] and "private" in fields["Cache-Control"],
              f"Incorrect caching policy for {path}")
        head = request("HEAD", path, 200)
        check(not head.data and head.headers["Content-Length"] == fields["Content-Length"]
              and head.headers["ETag"] == tag, f"Incorrect HEAD response for {path}")
        cached = request("GET", path, 304, extra={"If-None-Match": tag})
        check(not cached.data and cached.headers["ETag"] == tag, f"Invalid revalidation for {path}")
        return gzip.decompress(response.data)

    request("GET", "/", 401, auth=False)
    page = asset("/", "text/html", "no-cache")
    request("GET", "/ui/", 401, auth=False)
    preview = asset("/ui/", "text/html", "no-cache")
    check(page == preview, "Root and /ui/ must serve the same SPA")
    request("GET", "/legacy/", 401, auth=False)
    legacy = request("GET", "/legacy/", 200)
    check(b"/settings/general" in legacy.data and b"/updatesd" in legacy.data,
          "Incomplete legacy fallback")
    core = re.search(rb'src="(/ui/app\.[a-f0-9]+\.js)"', preview)
    check(core, "Missing UI script")
    bundle = asset(core[1].decode(), "text/javascript", "immutable")
    for analyzer in (b"track", b"gps"):
        url = re.search(rb'/ui/' + analyzer + rb'\.[a-f0-9]+\.html', bundle)
        check(url and asset(url[0].decode(), "text/html", "immutable"),
              f"Missing {analyzer.decode()} analyzer")
    request("GET", "/api/v1/status", 401, auth=False)
    request("GET", "/api/v1/selftest/frame", 401, auth=False)
    request("GET", "/api/v1/display/preview?bits=16", 401, auth=False)
    request("POST", "/api/v1/selftest/display", 401, auth=False)
    request("GET", "/api/v1/display/preview?bits=67108864", 400)
    status = request("GET", "/api/v1/status", 200)
    check("no-store" in status.headers["Cache-Control"] and b'"firmware"' in status.data,
          "Missing or cacheable API status")
    request("GET", "/", 406, extra={"Accept-Encoding": "identity"})
    rejected = request("POST", "/", 405)
    check({m.strip() for m in rejected.headers["Allow"].split(",")} == {"GET", "HEAD"}, "Wrong Allow")
    request("GET", "/ui-demo/", 404)
    dynamic = request("HEAD", DEVICE, 405)
    check(dynamic.headers["Allow"] == "GET", "Wrong method list on dynamic route")
    # Older builds execute these actions on GET. Inspect methods without invoking them.
    for path in ("/reboot", "/cold", "/upload", "/settings/wifi/delete", "/privacy_delete"):
        allowed = request("HEAD", path, 405).headers["Allow"]
        check({m.strip() for m in allowed.split(",")} == {"GET", "POST"},
              f"Missing legacy confirmation route for {path}")
    # IDF dispatches a nonempty POST on its first body byte. Withhold the
    # remainder so waiting for the declared length would fail this check.
    request("POST", "/settings/restore", 413,
            extra={"Content-Type": "multipart/form-data; boundary=obs", "Content-Length": "20481"}, body=b"x")
    form = {"Content-Type": "application/x-www-form-urlencoded"}
    request("POST", "/updateSdUrl", 400, extra=form, body=b"unused=%ZZ")
    request("POST", "/updateSdUrl", 415, extra={"Content-Type": "application/json"}, body=b"{}")
    request("POST", "/updateSdUrl", 413, extra={**form, "Content-Length": "8193"}, body=b"x")
    print("HTTPS /, /ui/, /legacy/, analyzers, cache validation and route errors OK")


def check_response_framing(pool, headers):
    headers = {**headers, "Connection": "close"}
    # Compare the wire length even when the new root serves gzip.
    page = pool.request("GET", "/", headers={**headers, "Accept-Encoding": "gzip"}, decode_content=False)
    check(page.status == 200 and page.data, "Missing index page")
    check(not page.chunked and int(page.headers.get("Content-Length", -1)) == len(page.data),
          "Incorrect Content-Length on index")
    with pool.request("GET", DEVICE + "?details=1", headers=headers, preload_content=False) as response:
        check(response.status == 200 and response.chunked, "Expected chunked device response")
        chunks = list(response.read_chunked())
        check(json.loads(b"".join(chunks))["HTTP"]["protocol"] == "HTTPS", "Incomplete device details")
    missing = pool.request("GET", "/obs-smoke/missing", headers=headers)
    check(missing.status == 404 and missing.data.rstrip().endswith(b"</html>"),
          "Incomplete 404 response")
    print(f"Response framing OK, index {len(page.data)} bytes, device {len(chunks)} chunks")


def check_reuse(pool, headers, competitor):
    """Count real TLS handshakes, including reconnects on the same urllib3 object."""
    connections = []

    class CountedConnection(urllib3.connection.HTTPSConnection):
        def connect(self):
            super().connect()
            connections.append(self.sock)

    pool.ConnectionCls = CountedConnection

    def request(expected="keep-alive", auth=True):
        started = time.monotonic()
        response = pool.request("GET", DEVICE, headers=headers if auth else {})
        elapsed = time.monotonic() - started
        check(response.status == (200 if auth else 401), f"Unexpected HTTPS status {response.status}")
        check(response.headers.get("Connection", "").lower() == expected,
              f"Request expected Connection: {expected}, got {response.headers.get('Connection')}")
        if auth:
            device_sample(response.data)
        return elapsed

    times = [request() for _ in range(3)]
    times.append(request("close"))
    check(len(connections) == 1, f"Four requests used {len(connections)} TLS handshakes")
    print("Four device requests on one TLS session (s):", ", ".join(f"{t:.3f}" for t in times))

    request()
    request("close", auth=False)
    check(len(connections) == 2, "Authentication challenge did not use the same session")
    print("Reused session still requires credentials")

    request()
    idle = connections[-1]
    check(idle.fileno() >= 0, "Session closed before idle test")
    elapsed = competitor()
    check(elapsed < 3, f"Second client's TLS handshake took {elapsed:.3f}s")
    idle.settimeout(1)
    check(idle.recv(1) == b"", "Idle session still sending data")
    print(f"Idle session released, second client connected in {elapsed:.3f}s")


def check_recovery(pool, headers, client, failures):
    """Keep the offending socket open until a fresh authenticated GET succeeds."""
    def recover(case):
        limit = 14 if case == "Trickled form" else 10
        started = time.monotonic()
        response = pool.request("GET", DEVICE, headers={**headers, "Connection": "close"},
                                timeout=limit, retries=False)
        elapsed = time.monotonic() - started
        check(response.status == 200,
              f"Incomplete recovery response (HTTP {response.status})")
        device_sample(response.data)
        check(elapsed < limit, f"Recovery took {elapsed:.2f}s")
        print(f"{case}, HTTPS recovered in {elapsed:.2f}s")

    with test(failures, "Idle before TLS"), closing(urllib3.util.connection.create_connection(
            (pool.host, pool.port or 443), timeout=5, socket_options=pool.conn_kw["socket_options"])):
        recover("Idle before TLS")

    for name in ("Idle after TLS", "Partial headers", "Trickled headers", "Partial form",
                 "Trickled form", "Interrupted upload", "Interrupted download", "Stalled download"):
        with test(failures, name), closing(client()) as peer:
            if name == "Stalled download":
                peer.socket_options = [*peer.socket_options, (socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)]
            peer.connect()
            if name in ("Partial headers", "Trickled headers"):
                peer.send(b"GET / HTTP/1.1\r\nHost: obs\r\nX-Test: ")
            elif name in ("Partial form", "Trickled form"):
                peer.request("POST", "/updateSdUrl", body=b"unused=",
                             headers={**headers, "Content-Length": "256"})
            elif name == "Interrupted upload":
                # Incomplete multipart, invalid JSON. Never send settings or firmware.
                peer.request("POST", "/settings/restore",
                             headers={**headers, "Content-Length": "4096",
                                      "Content-Type": "multipart/form-data; boundary=obs"},
                             body=b'--obs\r\nContent-Disposition: form-data; name="upload"\r\n\r\n'
                                  + b"x" * 1500)
                peer.close()
            elif name in ("Interrupted download", "Stalled download"):
                peer.request("GET", "/ui/", headers={**headers, "Accept-Encoding": "gzip"}, preload_content=False)
                if name == "Interrupted download":
                    with peer.getresponse() as response:
                        check(response.status == 200 and response.read(1), "Download did not start")
                    peer.close()

            if name.startswith("Trickled"):
                with ThreadPoolExecutor(max_workers=1) as executor:
                    healthy = executor.submit(recover, name)
                    while not healthy.done():
                        time.sleep(0.5)
                        try:
                            peer.send(b"x")
                        except OSError:
                            break
                    healthy.result()
            else:
                recover(name)


def check_display_values(data):
    def integer(key, minimum=0):
        value = data.get(key)
        check(type(value) is int and value >= minimum, f"Invalid {key}")
        return value

    check(isinstance(data, dict), "Invalid display diagnostics")
    spi = data["variant"] == "OBS Pro v2.1"
    check(data["panel"] == ("ST7567 · SPI" if spi else "SSD1306 · I²C"), "Wrong display type")
    bus = data.get("displayBus")
    if spi:
        check(bus == "spi", "Wrong display bus")
        check(not any(k in data for k in ("i2cClock", "i2cTimeout", "i2cError", "displayAck")),
              "I²C diagnostics on SPI display")
    else:
        check(bus in ("dedicated", "shared"), "Wrong display bus")
        integer("i2cClock", 1)
        integer("i2cTimeout", 1)
        check(type(data.get("i2cError")) is int, "Missing I²C error code")
        if data["variant"] == "OBS Classic":
            check(type(data.get("displayAck")) is bool, "Missing OLED startup result")

    maximum = integer("displayMaxUs")
    if "displayFullUs" in data or "displayFullAgeMs" in data:
        check(integer("displayFullUs", 1) <= maximum, "Display duration exceeds maximum")
        integer("displayFullAgeMs")
    else:
        check(data.get("displayPending") is True, "Missing full-frame timing")

    history = {"displayLastError", "displayErrorAgeMs"}
    if bus != "dedicated":
        fields = history | {"displayFailures", "displayRecoveries", "displayPending"}
        check(fields.isdisjoint(data), "Unexpected recovery diagnostics")
        return
    failures = integer("displayFailures")
    check(type(data.get("displayPending")) is bool, "Invalid displayPending")
    check(integer("displayRecoveries") + data["displayPending"] <= failures, "Invalid display failure count")
    if failures:
        check(type(data.get("displayLastError")) is int and data["displayLastError"] != 0,
              "Missing display error code")
        integer("displayErrorAgeMs")
    else:
        check(history.isdisjoint(data), "Unexpected display error history")


def check_display(pool, headers):
    # The frame may contain credentials. Never print or save its contents.
    headers = {**headers, "Connection": "close"}

    def frame(path):
        response = pool.request("GET", "/api/v1/" + path, headers=headers, redirect=False)
        check(response.status == 200 and len(response.data) == 128 * 64 // 8, "Invalid display frame")
        check("no-store" in response.headers.get("Cache-Control", ""), "Cacheable display frame")
        check(response.headers.get("Content-Type") == "application/octet-stream", "Wrong display frame type")
        return response.data

    frame("selftest/frame")
    simple = frame("display/preview?bits=16")
    detail = frame("display/preview?bits=528")
    check(any(simple) and any(detail) and simple != detail, "Missing or identical display previews")

    result = pool.request("POST", "/api/v1/selftest/display", headers=headers, redirect=False, retries=False)
    if result.status == 503:
        check(json.loads(result.data) == {"error": "displayUnavailable"}, "Invalid display failure response")
        raise ValueError("Display unavailable during manual resend")
    check(result.status == 200, f"Display resend returned {result.status}")
    duration = json.loads(result.data)["transferUs"]
    check(type(duration) is int and duration > 0, "Invalid display transfer duration")
    after = pool.request("GET", "/api/v1/selftest", headers=headers, redirect=False)
    check(after.status == 200, "Missing self-test after display resend")
    snapshot = json.loads(after.data)
    check_display_values(snapshot)
    check(snapshot.get("displayFullUs") == duration and not snapshot.get("displayPending"),
          "Display resend missing from self-test")
    print(f"Display preview OK, full frame in {duration / 1000:.2f} ms")


@contextmanager
def server(port, failures, expected, certificate, interface=None, reuse=False, routes=False, raw_session=False, usb=False):
    options = list(urllib3.connection.HTTPSConnection.default_socket_options)
    if interface:
        options.append((socket.SOL_SOCKET, socket.SO_BINDTODEVICE, interface.encode() + b"\0"))
    for attempt in range(3):
        hardware, ip, fingerprint, version = boot(port, failures, usb=usb)
        check(not expected or hardware == expected, f"Expected {expected}, found {hardware}")
        certificate.observe_boot(fingerprint)
        if usb:
            sample = improv.self_test(port, hardware)
            check_display_values(sample)
        with urllib3.HTTPSConnectionPool(ip, assert_fingerprint=fingerprint,
                                         cert_reqs="CERT_NONE", retries=False, timeout=30,
                                         socket_options=options) as pool:
            try:
                response = timed_challenge(pool)
            except (urllib3.exceptions.SSLError, urllib3.exceptions.ReadTimeoutError) as error:
                if attempt == 2 or (isinstance(error, urllib3.exceptions.SSLError) and "EOF" not in str(error)):
                    raise
                report("WARN", f"HTTPS startup: {error}. Restarting server mode ({attempt + 1}/2)")
                continue
            check(response.status == 401 and response.headers.get("WWW-Authenticate", "").startswith("Basic"),
                  f"Expected HTTPS Basic challenge, got {response.status}")
            print(f"HTTPS fingerprint and authentication challenge OK (attempt {attempt + 1})")
            pin = os.getenv("OBS_PIN") or serial_pin(port)
            if not pin:
                yield None
                return
            headers = urllib3.make_headers(basic_auth="obs:" + pin)

            if routes:
                with test(failures, "HTTPS routes"):
                    check_routes(pool, headers)

            if reuse:
                with test(failures, "HTTPS response framing"):
                    check_response_framing(pool, headers)

                def client():
                    return urllib3.connection.HTTPSConnection(
                        ip, assert_fingerprint=fingerprint, cert_reqs="CERT_NONE",
                        timeout=5, socket_options=options)

                def competitor():
                    with closing(client()) as peer:
                        started = time.monotonic()
                        peer.connect()
                        return time.monotonic() - started

                with test(failures, "HTTPS reuse"), urllib3.HTTPSConnectionPool(
                        ip, assert_fingerprint=fingerprint, cert_reqs="CERT_NONE",
                        retries=False, timeout=30, socket_options=options) as persistent:
                    check_reuse(persistent, headers, competitor)
                check_recovery(pool, headers, client, failures)

            # Keep the original heap samples and concurrent clients independent.
            def get(path):
                response = pool.request("GET", path, headers={**headers, "Connection": "close"})
                check(response.status == 200, f"Authenticated {path} returned {response.status}")
                check(response.headers.get("Connection", "").lower() == "close",
                      f"Server ignored Connection: close on {path}")
                return response.data

            if usb:
                status = json.loads(get("/api/v1/status"))
                check(status["variant"] == hardware and status["firmware"] == version and status["online"],
                      "Improv and HTTPS status disagree")
                web = json.loads(get("/api/v1/selftest"))
                check_display_values(web)
                # Recovery between snapshots can add the first timing or error fields.
                optional = {"displayFullUs", "displayFullAgeMs", "displayLastError", "displayErrorAgeMs"}
                check((sample.keys() ^ web.keys()) <= optional and sample["displayBus"] == web["displayBus"]
                      and sample["variant"] == web["variant"], "Serial and HTTPS self-test disagree")
                with test(failures, "Display self-test"):
                    check_display(pool, headers)
                details = json.loads(get(DEVICE + "?details=1"))
                check(improv.hostname(port) == details["connection"]["Hostname"],
                      "Improv and HTTPS hostnames disagree")
                print("Improv names, serial self-test and HTTPS agree")
            yield (pool, headers) if raw_session else get
            return


def tracks(get):
    paths = set()
    while True:
        page = json.loads(get(f"/api/v1/tracks?path=%2F&offset={len(paths)}"))
        check("error" not in page and isinstance(page.get("files"), list)
              and isinstance(page.get("more"), bool), "Incomplete SD listing")
        for entry in page["files"]:
            name = entry["name"]
            path = "/" + name
            check("/" not in name and name.endswith(".obsdata.csv") and path not in paths
                  and not entry["dir"], "Invalid or repeated track")
            paths.add(path)
        if not page["more"]:
            return paths
        check(len(page["files"]) == 64, "Incomplete track page")


def recording_line(port):
    line = port.readline()
    message = re.search(rb"\bBTLE (?:connected(?:!|, free heap \d+ bytes)|disconnected(?:!|: -?\d+))", line)
    if message:
        print("USB log:", message[0].decode())
    check(not re.search(rb"openbikesensor.org - OBS/|Guru Meditation|tryWiFiConnect|Native HTTPS", line),
          "Reboot, crash or server startup during recording")
    return line


def monitor_ble(port, stop):
    # Long reconnect runs can fill the USB buffer before the CSV check starts.
    written = 0
    while not stop.is_set():
        line = recording_line(port)
        match = re.search(rb"Writing (\d+) bytes to concrete file done", line)
        if match:
            written += int(match[1])
    return written


def wait_for_usb_button(port, csv_enabled, timeout=60):
    # Discard earlier presses before asking for a new one.
    port.reset_input_buffer()
    prompt_button(timeout)
    deadline = time.monotonic() + timeout
    written = 0
    while time.monotonic() < deadline:
        line = recording_line(port)
        if b"Pass button released" in line:
            print("USB pass button release OK")
            return written, True
        match = re.search(rb"Writing (\d+) bytes to concrete file done", line)
        if match:
            written += int(match[1])
    check(csv_enabled, "No USB pass button release. Check the firmware supports button logging")
    report("WARN", "No USB button log. Checking the new CSV for confirmation")
    return written, False


def wait_for_recording(port, event=None, written=0, awaiting_write=False):
    # A GPS skip can flush just the header. Wait for the writer's automatic flush.
    deadline = time.monotonic() + 150
    awaiting_event = event is not None
    # USB output queued during BLE discovery and sampling may predate the press.
    queued = port.in_waiting if awaiting_event else 0
    awaiting_write = awaiting_write or awaiting_event
    if written >= 10000 and not awaiting_write:
        return
    while time.monotonic() < deadline:
        line = recording_line(port)
        if awaiting_event:
            marker = re.search(rb"BLE new pass event at (-?\d+),", line)
            if marker and int(marker[1]) % (1 << 32) == event:
                awaiting_event = False
            elif queued <= 0:
                report("WARN", "Missing matching USB pass event. Checking confirmation in CSV")
                awaiting_event = False
            queued -= len(line)
        match = re.search(rb"Writing (\d+) bytes to concrete file done", line)
        if match:
            written += int(match[1])
            print(f"Track writes reported {written} bytes")
            if awaiting_event:
                continue
            awaiting_write = False
            if written >= 10000:
                return
            deadline = min(deadline, time.monotonic() + 60)
    check(not awaiting_write, "No SD write after the pass event")
    check(written, "No track write within 150 s. Check GPS wait and SD card")
    print("Only a partial buffer was written, checking the downloaded track")


def check_csv_measurements(fields, rows):
    """Check OBS format 2 without assuming a moving target or a GPS fix."""
    check(fields.get("OBSDataFormat") == "2" and fields.get("DataPerMeasurement") == "3",
          "Expected OBS format 2 with three columns per measurement")
    capacity = int(fields.get("MaximumMeasurementsPerLine", "0"))
    max_us = int(fields.get("MaximumValidFlightTimeMicroseconds", "0"))
    check(0 < capacity <= 255 and max_us > 0, "Invalid CSV measurement limits")
    # PGA460 uses 343 m/s, while the metadata rounds the conversion to 58 µs/cm.
    echo_limit = 35000 if fields.get("HardwareType") == "OBSPro" else max_us
    columns = [f"{name}{i}" for i in range(1, capacity + 1) for name in ("Tms", "Lus", "Rus")]
    required = {"Date", "Time", "Millis", "Measurements", "Factor", "Left", "Right",
                "Confirmed", "Latitude", "Longitude", *columns}
    check(required <= rows[0].keys(), "Missing CSV columns")
    previous = None
    samples = fixes = 0
    for line, row in enumerate(rows, 3):
        prefix = f"CSV line {line}: "
        check(None not in row and None not in row.values(), prefix + "wrong number of fields")
        stamp = datetime.strptime(row["Date"] + " " + row["Time"], "%d.%m.%Y %H:%M:%S")
        ticks = int(row["Millis"])
        confirmed = int(row["Confirmed"])
        if previous:
            last_stamp, last_ticks, last_confirmed = previous
            # Multiple confirmed passes can write the same dataset several times.
            delta = ticks - last_ticks
            check(delta > 0 or (delta == 0 and confirmed and last_confirmed),
                  prefix + "non-increasing Millis")
            check(abs((stamp - last_stamp).total_seconds() * 1000 - delta) < 1000,
                  prefix + "clock disagrees with Millis")
        previous = stamp, ticks, confirmed

        if row["Latitude"] or row["Longitude"]:
            try:
                lat, lon = float(row["Latitude"]), float(row["Longitude"])
            except ValueError:
                raise ValueError(prefix + "invalid GPS coordinates") from None
            check(-90 <= lat <= 90 and -180 <= lon <= 180, prefix + "invalid GPS coordinates")
            fixes += 1
        count = int(row["Measurements"])
        check(0 <= count <= capacity, prefix + "invalid measurement count")
        check(0 <= confirmed <= count, prefix + "invalid confirmation index")
        factor = int(row["Factor"])
        check(factor > 0, prefix + "invalid distance factor")
        for side in ("Left", "Right"):
            if row[side]:
                check(0 < int(row[side]) * factor <= max_us, prefix + "invalid " + side + " distance")
        last_offset = 0
        for i in range(1, count + 1):
            offset = int(row[f"Tms{i}"])
            check(last_offset <= offset < 2000, prefix + "invalid sample timing")
            last_offset = offset
            # A timeout on one side can leave it blank or report an out-of-range echo.
            echoes = [int(row[f"{side}us{i}"]) for side in "LR" if row[f"{side}us{i}"]]
            check(all(echo > 0 for echo in echoes) and any(echo <= echo_limit for echo in echoes),
                  prefix + f"no plausible echo for sample {i}")
        check(not any(row[key] for key in columns[3 * count:]), prefix + "data after last measurement")
        samples += count
    check(samples > 0, "No measurements recorded")
    print(f"CSV measurements OK, {samples} samples, {fixes} rows with coordinates")


def check_recording(get, before, ble_metadata, button=False):
    check(get, "Missing PIN for CSV download")
    added = tracks(get) - before
    check(len(added) == 1, f"Expected one new track, found {len(added)}")
    data = get("/sd?" + urlencode({"path": added.pop()}))
    check(data.endswith(b"\n"), "Empty or incomplete track download")
    stream = io.StringIO(data.decode())
    metadata = stream.readline()
    fields = dict(parse_qsl(metadata.strip()))
    if ble_metadata:
        for key, value in ble_metadata.items():
            check(fields.get(key) == value, f"BLE and CSV disagree on {key}")
        print("BLE track ID and left/right offsets match CSV")
    rows = list(csv.DictReader(stream, delimiter=";"))
    if not rows and "AbsolutePrivacy" in metadata:
        raise ValueError("Header only with AbsolutePrivacy enabled. Try outside the privacy zone")
    check(len(rows) >= 3, "Too few data rows in new track")
    check_csv_measurements(fields, rows)
    elapsed = int(rows[-1]["Millis"] or "") - int(rows[0]["Millis"] or "")
    check(elapsed >= 2000, "Track does not span two seconds")
    if button:
        check(any(int(row["Confirmed"] or "0") > 0 for row in rows), "No confirmed pass in CSV")
        print("CSV contains a confirmed pass")
    print(f"CSV download OK, {len(rows)} rows spanning {elapsed / 1000:.1f} s")


def hostname_test(port, failures, args, certificate):
    original = improv.hostname(port)
    device_id = improv.device_info(port)[3]
    temporary = "obs-test-" + os.urandom(3).hex()
    try:
        improv.hostname(port, temporary)
        check(improv.check_names(port, device_id) == temporary, "Live hostname mismatch")
        with server(port, failures, args.expect, certificate, args.interface, usb=True):
            check(improv.check_names(port, device_id) == temporary, "Hostname not persisted")
    finally:
        improv.hostname(port, original)
    with server(port, failures, args.expect, certificate, args.interface, usb=True):
        check(improv.check_names(port, device_id) == original, "Hostname not restored")
    print("Improv hostname persisted and restored, device ID unchanged")


def guest_test(port, failures, args, certificate, original):
    credentials = args.improv_guest.expanduser().read_bytes().splitlines()
    check(len(credentials) == 2, "Guest file needs SSID and password on separate lines")
    ssid, password = credentials
    check(0 < len(ssid) <= 32 and 8 <= len(password) <= 64 and b"\0" not in ssid + password,
          "Expected a protected guest network with valid credentials")
    name = ssid.decode("utf8")
    check(original and all(w["ssid"] != name for w in original), "Use a new guest SSID")
    improv.check_guest_visible(port, name)
    # Keep USB open, even when the guest network isolates clients from HTTPS.
    try:
        improv.failed_setup(port, ssid, os.urandom(12).hex().encode())
        improv.request(port, 1, ssid, password)
        improv.expect(port, 1, 3)
        improv.expect(port, 1, 4, 25)
        urls = improv.expect(port, 4, 1)
        check(len(urls) == 1 and re.fullmatch(r"https://[0-9.]+/", urls[0]), "No guest URL")
        improv.poll(port, urls[0])
        print("Wrong guest password rejected, retry and network status OK")
    finally:
        # Never delete a pre-existing entry or one whose identity changed.
        with server(port, failures, args.expect, certificate, args.interface, raw_session=True) as session:
            check(session, "PIN required to clean up guest Wi-Fi")
            pool, headers = session

            def networks():
                response = pool.request("GET", "/api/v1/settings", headers=headers)
                check(response.status == 200, "Cannot verify saved networks")
                return json.loads(response.data)["wifi"]

            saved = networks()
            if saved != original:
                check(saved == original + [{"ssid": name, "trusted": False}],
                      "Unexpected saved Wi-Fi list, refusing automatic deletion")
                response = pool.request("POST", "/api/v1/settings/wifi",
                                        body=urlencode({"index": len(original), "remove": "on"}),
                                        headers={**headers, "Content-Type": "application/x-www-form-urlencoded"})
                check(response.status == 200 and networks() == original, "Guest cleanup failed")
                print("Verified guest after reboot and removed it")
    check(saved != original, "Guest was not persisted")


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("port", help="OBS USB serial port")
    parser.add_argument("--improv-hostname", action="store_true",
                        help="temporarily rename the Wi-Fi host, reboot and restore the original hostname")
    parser.add_argument("--improv-guest", type=Path, metavar="FILE",
                        help="test a new guest network (two-line credentials file), reboot and remove it")
    parser.add_argument("--improv-failures", action="store_true",
                        help="disconnect Wi-Fi and test repeated setup failures and hotspot fallback")
    parser.add_argument("--gps-port", help="optional receive-only GPS TX tap")
    parser.add_argument("--serial-only", action="store_true", help="normal boot without Wi-Fi tests")
    parser.add_argument("--button", action="store_true",
                        help="wait up to 60 s for a pass via BLE or USB and check confirmation if recording")
    parser.add_argument("--https-routes", "--ui-root", action="store_true",
                        help="verify the SPA, fallback, analyzers, cache validation and route errors")
    parser.add_argument("--https-reuse", action="store_true",
                        help="verify HTTPS reuse, authentication and recovery from stalled clients")
    parser.add_argument("--https-burst", type=int, choices=range(7), default=2,
                        help="simultaneous authenticated device requests (default 2, 0 to skip)")
    parser.add_argument("--interface", help="Linux network interface for HTTPS, e.g. wlan0")
    parser.add_argument("--csv", action=argparse.BooleanOptionalAction, default=None,
                        help="record and download a new track via HTTPS (default on)")
    parser.add_argument("--expect", help="expected hardware name, e.g. 'OBS Classic'")
    parser.add_argument("--expect-cert", type=str.upper, choices=("RSA", "EC"),
                        help="require the HTTPS public key type reported by the device API")
    ble = parser.add_mutually_exclusive_group()
    ble.add_argument("--ble", nargs="?", const="auto", metavar="ADDRESS",
                     help="scan for OBS services (default on), optionally specifying the BLE address")
    ble.add_argument("--no-ble", dest="ble", action="store_const", const=False, help="skip BLE scan")
    parser.add_argument("--ble-reconnects", type=int, default=0, metavar="N",
                        help="run N additional BLE sessions, waiting 65 s before the last scan")
    # argparse otherwise consumes the positional port in '--ble /dev/ttyUSB0'.
    argv = list(argv)
    for i, arg in enumerate(argv[:-1]):
        if arg == "--ble" and not re.fullmatch(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}", argv[i+1]):
            argv[i] = "--ble=auto"
    args = parser.parse_args(argv)
    if args.serial_only and args.improv_hostname:
        parser.error("--improv-hostname requires server mode")
    if args.serial_only and args.improv_guest:
        parser.error("--improv-guest requires HTTPS")
    if args.serial_only and args.improv_failures:
        parser.error("--improv-failures requires server mode")
    if args.serial_only and args.https_routes:
        parser.error("--https-routes requires HTTPS")
    if args.serial_only and args.https_reuse:
        parser.error("--https-reuse requires HTTPS")
    if args.serial_only and args.expect_cert:
        parser.error("--expect-cert requires HTTPS")
    if args.serial_only and args.ble == "auto":
        parser.error("With --serial-only, supply --ble ADDRESS or omit --ble for USB only")
    if args.interface and not hasattr(socket, "SO_BINDTODEVICE"):
        parser.error("--interface requires Linux SO_BINDTODEVICE support")
    if args.csv and args.serial_only:
        parser.error("--csv requires Wi-Fi, remove --serial-only")
    if args.csv is None:
        args.csv = not args.serial_only
    if args.ble is None and not args.serial_only:
        args.ble = "auto"
    if args.ble_reconnects < 0:
        parser.error("--ble-reconnects must be non-negative")
    if args.ble_reconnects and not args.ble:
        parser.error("--ble-reconnects requires BLE (supply --ble ADDRESS with --serial-only)")
    return args


def main():
    args = parse_args(sys.argv[1:])
    failures = []
    mac = before = ble_metadata = event = original = None
    ble_target = args.ble
    certificate = CertificateCheck(args.expect_cert)
    with serial.Serial(args.port, 115200, timeout=0.5, exclusive=True) as port:
        if not args.serial_only:
            with test(failures, "server"), server(port, failures, args.expect, certificate, args.interface,
                                                  reuse=args.https_reuse, routes=args.https_routes, usb=True) as get:
                if get:
                    if args.improv_guest:
                        original = json.loads(get("/api/v1/settings"))["wifi"]
                    time.sleep(3)  # Drain the GPS startup backlog before sampling.
                    with test(failures, "HTTPS diagnostics"):
                        mac = diagnostics(get, failures, certificate)
                    if args.https_burst:
                        concurrent_https(get, args.https_burst, failures)
                    if args.csv:
                        with test(failures, "SD listing"):
                            before = tracks(get)
                    if ble_target:
                        with test(failures, "Bluetooth settings"):
                            if bluetooth_disabled(get):
                                ble_target = None
                                check(not args.ble_reconnects, "BLE reconnects requested but Bluetooth is disabled on the OBS")
                                report("INFO", "BLE skipped, Bluetooth is disabled on the OBS")
                else:
                    check(not args.https_routes, "--https-routes requires a PIN")
                    check(not args.https_reuse, "--https-reuse requires a PIN")
                    check(not args.expect_cert, "--expect-cert requires a PIN for diagnostics")
                    check(not args.csv, "CSV test requires a PIN")
                    print("SKIP authenticated diagnostics (no serial PIN, OBS_PIN unset)")
            if args.improv_hostname:
                with test(failures, "Improv hostname"):
                    hostname_test(port, failures, args, certificate)
            if args.improv_guest:
                with test(failures, "Improv guest Wi-Fi"):
                    check(original, "Guest test requires initial authenticated settings")
                    guest_test(port, failures, args, certificate, original)
            if args.improv_failures:
                with test(failures, "Improv Wi-Fi errors"):
                    improv.request(port, 7)
                    state = improv.expect(port, 4, 7)
                    check(len(state) == 2 and state[0] == "3", "Wi-Fi required for failure test")
                    improv.negative_tests(port, state[1])
                with test(failures, "Wi-Fi recovery"), server(port, failures, args.expect, certificate,
                                                             args.interface, usb=True):
                    print("Saved Wi-Fi recovered after reset")
            if ble_target == "auto" and not mac:
                mac = serial_mac(port)
                if mac:
                    print("Identified BLE target via USB")
            if args.csv and before is None:
                print("SKIP CSV recording: initial SD listing unavailable")
        if before is not None:
            print("Normal boot next. Wait for GPS or briefly press the button at 'Wait for GPS'.", flush=True)
        ready = False
        with test(failures, "normal boot"):
            hardware, _, _, version = boot(port, failures, normal=True, recording=before is not None)
            check(not args.expect or hardware == args.expect, f"Expected {args.expect}, found {hardware}")
            ready = True
            print("Normal boot OK")
        if args.gps_port:
            with test(failures, "GPS tap"):
                check_tap(args.gps_port)
        usb_button = args.button and not ble_target
        written, awaiting_write = 0, False
        if ble_target and ready:
            with test(failures, "BLE"):
                address = ble_target
                if address == "auto":
                    # ESP32 assigns the public BT address two above station Wi-Fi.
                    address = (int(mac.replace(":", ""), 16) + 2).to_bytes(6, "big").hex(":") if mac else None
                if args.ble_reconnects:
                    stop = Event()
                    with ThreadPoolExecutor(max_workers=1) as pool:
                        monitor = pool.submit(monitor_ble, port, stop)
                        # Leave button markers and subsequent writes for wait_for_recording.
                        def stop_monitor():
                            stop.set()
                            return monitor.result()

                        try:
                            ble_metadata, event = check_ble(address, version, args.button,
                                                            args.ble_reconnects, stop_monitor)
                            if not args.button:
                                # BlueZ can finish disconnecting before the ESP logs it over USB.
                                time.sleep(1)
                        finally:
                            written = stop_monitor()
                else:
                    ble_metadata, event = check_ble(address, version, args.button)
                usb_button = args.button and ble_metadata is None  # Bleak unavailable
        if ready and usb_button:
            with test(failures, "USB button"):
                written, awaiting_write = wait_for_usb_button(port, before is not None)
        if ready and before is not None:
            with test(failures, "CSV recording"):
                wait_for_recording(port, event, written, awaiting_write)
                with server(port, failures, args.expect, certificate, args.interface) as get:
                    if args.button and not usb_button and event is None:
                        report("INFO", "Skipping CSV confirmation because the BLE button check failed")
                    check_recording(get, before, ble_metadata, usb_button or event is not None)
                    with test(failures, "HTTPS reconnect after CSV download"):
                        row = device_sample(get(DEVICE))
                        print("HTTPS reconnect after CSV download OK")
                        tls_memory([row])
    if failures:
        report("FAIL", f"{args.port} — {len(failures)} failed checks")
        for reason in failures:
            print(f"  - {reason}")
        sys.exit(1)
    report("PASS", hardware)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, urllib3.exceptions.HTTPError) as error:
        report("FAIL", error)
        sys.exit(1)
