#!/usr/bin/env python3
"""Exercise the installed UI and measure sequential HTTPS sessions without recording a ride."""

import argparse
from collections import defaultdict
import json
from statistics import median
import time

import serial

from generate_http_assets import assets
from obs_smoke import CertificateCheck, check, server, warn_low_heap


def exercise(pool, headers, rounds, scan, idle_seconds=0, sd_write=False):
    elapsed = defaultdict(list)

    def request(path, method="GET"):
        start = time.monotonic()
        response = pool.request(method, path, headers={**headers, "Accept-Encoding": "gzip"},
                                decode_content=False, redirect=False)
        elapsed[path].append(time.monotonic() - start)
        check(response.status == 200, f"{method} {path} returned {response.status}")
        return response

    def api(name, method="GET"):
        response = request("/api/v1/" + name, method)
        check("no-store" in response.headers["Cache-Control"], f"Cacheable API response for {name}")
        return json.loads(response.data)

    def checkpoint(stage):
        sample = api("device")
        print(f"{stage}: free {sample['Internal free']:,}, boot minimum {sample['Internal minimum']:,}, "
              f"largest block {sample['Largest block']:,} bytes", flush=True)

    checkpoint("Before assets")
    for path, (body, tag, _, _) in assets().items():
        response = request(path)
        check(response.headers["ETag"] == f'"{tag}"' and response.data == body,
              f"Installed asset differs from the local build at {path}")
    print("All compressed assets match")
    checkpoint("After assets")
    if scan:
        networks = api("wifi/scan", "POST")["networks"]
        names = {network["ssid"] for network in networks}
        check(len(names) == len(networks) <= 24, "Duplicate or excessive scan entries")
        print(f"Wi-Fi scan OK ({len(names)} networks)")

    status = api("status")
    update = api("update/status")
    check(isinstance(update["failed"], bool), "Missing update failure flag")
    counts = api("tracks/counts?exclude=%2F")
    check(set(counts) == {"/uploaded", "/trash"} and
          all(type(n) is int and n >= 0 for n in counts.values()), "Invalid track counts")
    check(status["flash"] == update["flash"], "Inconsistent Flash App version")
    gps = api("gps")
    check("log" in gps, "Missing GPS messages")
    overflows = gps.get("Receive buffer overflows")
    check(type(overflows) is int and overflows >= 0, "Invalid GPS receive buffer overflow count")

    test = api("selftest")
    check(test["sd"] and test["sdMHz"] in (20, 10, 4), "Missing SD card or invalid SPI clock")
    print(f"SD mounted at {test['sdMHz']} MHz")
    if sd_write:
        sample = api("selftest/sd", "POST")
        check(sample["bytes"] == 10 * 1024 and sample["writeUs"] > 0, "Invalid SD write result")
        print(f"SD write and readback OK, 10 KiB in {sample['writeUs'] / 1000:.1f} ms")
    spi = test["variant"] == "OBS Pro v2.1"
    check(test["panel"] == ("ST7567 · SPI" if spi else "SSD1306 · I²C"), "Wrong display type")
    fields = ("i2cClock", "i2cTimeout", "i2cError")
    if spi:
        check(not any(k in test for k in (*fields, "displayAck")), "I²C diagnostics on SPI display")
    else:
        check(all(type(test.get(k)) is int for k in fields), "Missing I²C diagnostics")
    if status["hardware"] == "Classic":
        check(type(test.get("displayAck")) is bool, "Missing OLED startup result")
    details = api("device?details=1")
    check(details["partitions"]["running"] and details["HTTP"]["protocol"] == "HTTPS",
          "Missing partition or connection details")
    check(("sensors" in details) == (status["hardware"] == "Classic"), "Wrong sensor timing data")
    check(details["hardware"]["Chip id"] and details["buildInfo"]["App size (B)"] > 0
          and type(details["buildInfo"]["DEVELOP"]) is bool, "Missing hardware or build details")
    http = details["HTTP"]
    print(f"Boot minimum before HTTPS startup {http['preHttpsMinimum']:,}, "
          f"after first TLS handshake {http['firstTlsMinimum']:,} bytes")
    checkpoint("After diagnostics")
    inventory = details["spiffsFiles"]
    check(isinstance(inventory, list) and all(file["name"] and file["size"] >= 0
          and set(file) <= {"name", "size", "modified"} for file in inventory), "Invalid SPIFFS inventory")
    cert = details["httpsCertificate"]
    check(cert["Certificate SHA-256"].lower() == pool.assert_fingerprint.lower()
          and cert["Public key"] and cert["Valid from"] and cert["Valid until"],
          "Certificate details missing or inconsistent with the USB fingerprint")
    print("Display and technical diagnostics OK")

    def listing(endpoint):
        start = time.monotonic()
        entries = {}
        while True:
            page = api(f"{endpoint}?path=%2F&offset={len(entries)}")
            check("error" not in page, "Incomplete SD read")
            check(len(page["files"]) <= 64, "Unbounded directory page")
            for entry in page["files"]:
                name = entry["name"]
                check(name and name not in entries, "Invalid or repeated directory entry")
                check(type(entry["size"]) is int and entry["size"] >= 0 and type(entry["dir"]) is bool,
                      "Invalid directory metadata")
                check(not entry["dir"] or entry["size"] == 0, "Unexpected folder size")
                entries[name] = (entry["size"], entry["dir"])
            if not page["more"]:
                break
            check(len(page["files"]) == 64, "Incomplete directory page")
        print(f"{endpoint}: {len(entries)} entries in {time.monotonic()-start:.3f}s")
        return entries

    files = listing("files")
    tracks = listing("tracks")
    check(tracks == {name: info for name, info in files.items()
                     if not info[1] and name.endswith(".obsdata.csv")}, "Track and SD listings disagree")
    visible = sum(not name.startswith(".") for name in tracks)
    check(api("tracks/counts") == {**counts, "/": visible}, "Track counts disagree with listing")
    print(f"Verified {visible} visible tracks")

    def sample_round():
        # Keep the device read fourth, including after a long idle period.
        check("log" not in api("gps?log=0"), "Unrequested GPS log")
        values = api("sensors")
        for key in ("Left (cm)", "Right (cm)", "Left raw", "Right raw"):
            check(isinstance(values[key], int), f"Invalid {key} reading")
        check("wifi" in api("settings"), "Incomplete settings")
        d = api("device")
        check(("Left errors" in d) == (status["hardware"] == "Classic"), "Wrong sensor counters")
        return d

    checkpoint("After SD listings")
    free = []
    minimum = largest = None
    for i in range(rounds):
        time.sleep(0.5)  # Exceed the idle timeout.
        d = sample_round()
        free.append(d["Internal free"])
        minimum = min(minimum, d["Internal minimum"]) if i else d["Internal minimum"]
        largest = min(largest, d["Largest block"]) if i else d["Largest block"]
        if not i or (i+1) % 10 == 0 or i+1 == rounds:
            print(f"Round {i+1}: internal free {d['Internal free']:,}, "
                  f"minimum {minimum:,}, worst contiguous block {largest:,} bytes", flush=True)
    if rounds >= 20:
        first, last = median(free[:10]), median(free[-10:])
        print(f"Median free internal bytes over first and last 10 rounds: "
              f"{first:,.0f} → {last:,.0f} ({last-first:+,.0f})")
    if idle_seconds:
        print(f"Waiting {idle_seconds} s before one more round", flush=True)
        time.sleep(idle_seconds)
        after = sample_round()
        minimum = min(minimum, after["Internal minimum"])
        print(f"After idle: free {after['Internal free']:,} ({after['Internal free'] - free[-1]:+,}), "
              f"largest block {after['Largest block']:,} bytes")
    warn_low_heap(minimum)
    for path, samples in elapsed.items():
        if path.startswith("/api/"):
            print(f"{path}: median {median(samples):.3f}s, max {max(samples):.3f}s")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--expect")
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--idle-seconds", type=int, default=0,
                        help="pause after the loop and compare one more four-request round")
    parser.add_argument("--scan", action="store_true", help="run one Wi-Fi scan")
    parser.add_argument("--sd-write", action="store_true", help="write, verify and delete a 10 KiB test file")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    if args.idle_seconds < 0:
        parser.error("--idle-seconds must be nonnegative")
    failures = []
    with serial.Serial(args.port, 115200, timeout=0.5, exclusive=True) as port:
        with server(port, failures, args.expect, CertificateCheck(None), raw_session=True) as session:
            check(session is not None, "PIN required for UI tests")
            exercise(*session, args.rounds, args.scan, args.idle_seconds, args.sd_write)
    check(not failures, ", ".join(failures))


if __name__ == "__main__":
    main()
