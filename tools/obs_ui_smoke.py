#!/usr/bin/env python3
"""Exercise the installed UI and measure sequential HTTPS sessions without recording a ride."""

import argparse
from collections import defaultdict
import json
from statistics import median
import time

import serial

from generate_http_assets import assets
from obs_smoke import CertificateCheck, check, server


def exercise(pool, headers, rounds, scan):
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

    for path, (body, tag, _, _) in assets().items():
        response = request(path)
        check(response.headers["ETag"] == f'"{tag}"' and response.data == body,
              f"Installed asset differs from the local build at {path}")
    print("All compressed assets match")
    if scan:
        networks = api("wifi/scan", "POST")["networks"]
        names = {network["ssid"] for network in networks}
        check(len(names) == len(networks) <= 24, "Duplicate or excessive scan entries")
        print(f"Wi-Fi scan OK ({len(names)} networks)")

    status = api("status")
    check(status["flash"] == api("update/status")["flash"], "Inconsistent Flash App version")
    check("log" in api("gps"), "Missing GPS messages")
    for route in ("tracks", "files"):
        page = api(route + "?path=%2F&offset=0")
        check(len(page["files"]) <= 64, "Unbounded directory page")

    minimum = largest = None
    for i in range(rounds):
        # Exceed the idle timeout, then make four back-to-back reads.
        time.sleep(0.5)
        check("log" not in api("gps?log=0"), "Unrequested GPS log")
        values = api("sensors")
        for key in ("Left (cm)", "Right (cm)", "Left raw", "Right raw"):
            check(isinstance(values[key], int), f"Invalid {key} reading")
        check("wifi" in api("settings"), "Incomplete settings")
        d = api("device")
        check(("Left errors" in d) == (status["hardware"] == "Classic"), "Wrong sensor counters")
        minimum = min(minimum, d["Internal minimum"]) if i else d["Internal minimum"]
        largest = min(largest, d["Largest block"]) if i else d["Largest block"]
        if not i or (i+1) % 10 == 0 or i+1 == rounds:
            print(f"Round {i+1}: internal free {d['Internal free']:,}, "
                  f"minimum {minimum:,}, worst contiguous block {largest:,} bytes", flush=True)
    for path, samples in elapsed.items():
        if path.startswith("/api/"):
            print(f"{path}: median {median(samples):.3f}s, max {max(samples):.3f}s")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--expect")
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--scan", action="store_true", help="run one Wi-Fi scan")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    failures = []
    with serial.Serial(args.port, 115200, timeout=0.5, exclusive=True) as port:
        with server(port, failures, args.expect, CertificateCheck(None), raw_session=True) as session:
            check(session is not None, "PIN required for UI tests")
            exercise(*session, args.rounds, args.scan)
    check(not failures, ", ".join(failures))


if __name__ == "__main__":
    main()
