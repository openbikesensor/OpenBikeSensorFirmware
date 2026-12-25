#!/usr/bin/env python3
"""Opt-in bench test. Replaces firmware via the real SPA and watches the USB boot log."""
import argparse
from contextlib import closing
import hashlib
import json
import re
from pathlib import Path
import ssl
import subprocess
import time

import serial
import urllib3

from obs_smoke import CertificateCheck, check, server


def flash_start(line):
    # v0.5.142 combines version and reset reason in one log entry.
    return bool(re.search(rb"OpenBikeSensorFlash (?:version |v?\d+\.\d+(?:\.\d+|-dev), reset reason )", line))


def flash_marker(line):
    """Report only known boot stages. USB can also contain credentials."""
    if b"flash-sd: " in line:
        message = line.split(b"flash-sd: ", 1)[1]
        percent = re.match(rb"(?:100|[1-9]?0)%(?=\s|\x1b|$)", message)
        if percent:
            return percent.group().decode("ascii")
        if b", reset reason 0x" in message:
            line = message.replace(b", reset reason ", b" Reset reason ")
    match = re.search(rb"Running partition: (?:flashApp|app)\b|(?:Reset reason |rst:)0x[0-9a-fA-F]+"
                      rb"|Loaded app from partition at offset 0x[0-9a-fA-F]+", line)
    if match:
        return match.group().decode("ascii")
    for marker in (b"Initializing SD card", b"SD card mounted", b"File check valid",
                   b"Will flash from SD card", b"Flash from SD card done",
                   b"Partition swap done", b"New partition table created",
                   b"Rollback to previously worked partition", b"sdmmc_card_init failed",
                   b"ota data partition invalid", b"is not bootable", b"invalid magic byte",
                   b"CHECKING: SD CARD", b"CHECKING: SD FIRMWARE",
                   b"INSTALLING: ERASING FLASH", b"INSTALLING: WRITING FIRMWARE",
                   b"VERIFYING: INSTALLED FIRMWARE", b"Update complete, restarting",
                   b"UPDATING: PARTITION LAYOUT", b"MOVING: FLASH APP",
                   b"Returning to previous application", b"Previous app unavailable",
                   b"VERIFY FAILED", b"FIX AND RESTART", b"DO NOT POWER OFF",
                   b"UPDATE FAILED", b"Checksum mismatch"):
        if marker in line:
            return marker.decode("ascii")
    return None


def image_id(path, flash):
    data = path.read_bytes()
    check(320 <= len(data) <= (0x40000 if flash else 0x380000), "Unexpected image size")
    check(data[0] == 0xe9 and data[32:36] == bytes.fromhex("3254cdab"), "Missing ESP image descriptor")
    check(hashlib.sha256(data[:-32]).digest() == data[-32:], "Image digest mismatch")
    project = data[80:112].split(b"\0")[0]
    expected = b"OpenBikeSensorFlash" if flash else b"arduino-lib-builder"
    check(project == expected, "Wrong image type")
    check(any(data[176:208]), "Missing ELF identifier")
    return data[176:208].hex()


def interrupt_firmware(port, pool, headers, firmware, fingerprint):
    """Disconnect during SD staging only. Flash App writes are direct to OTA 1."""
    def read(path):
        response = pool.request("GET", "/api/v1/" + path, headers={**headers, "Connection": "close"})
        check(response.status == 200, "Failed recovery check for " + path)
        return json.loads(response.data)

    def staged_files():
        listing = read("files?path=%2Fsdflash")
        check(not listing["more"], "Unexpectedly large staging directory")
        return {entry["name"]: entry["size"] for entry in listing["files"]}

    before = read("update/status")
    files = staged_files()
    check("obsnew.tmp" not in files and "obsold.tmp" not in files, "Unresolved SD staging files")
    with firmware.open("rb") as source:
        prefix = source.read(65536)
    body = (b'--obs\r\nContent-Disposition: form-data; name="upload"; filename="firmware.bin"\r\n'
            b'Content-Type: application/octet-stream\r\n\r\n' + prefix)
    with closing(urllib3.connection.HTTPSConnection(pool.host, assert_fingerprint=fingerprint,
                                                    cert_reqs="CERT_NONE", timeout=15)) as peer:
        peer.request("POST", "/updatesd", body=body, headers={
            **headers, "Content-Type": "multipart/form-data; boundary=obs",
            "Content-Length": str(len(body) + 65536)})
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        if b"Receiving firmware file for SD staging" in port.readline():
            break
    else:
        raise ValueError("Did not observe SD staging")
    check(read("update/status") == before, "Update state changed after aborted transfer")
    check(staged_files() == files, "Staging directory changed after aborted transfer")
    print("Interrupted firmware transfer recovered. Staging names and sizes unchanged.", flush=True)


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--expect", required=True)
    parser.add_argument("--firmware", required=True, type=Path)
    parser.add_argument("--flash", type=Path, help="Also replace the Flash App first")
    parser.add_argument("--github", metavar="TAG", help="Install an official unified release first, then restore --firmware")
    parser.add_argument("--interrupt", action="store_true", help="Abort one SD upload before installing")
    parser.add_argument("--install", action="store_true", required=True, help="Write the selected images")
    args = parser.parse_args(argv)
    if args.github is not None and (args.flash or args.interrupt or not re.fullmatch(r"v0\.24\.[0-9]+", args.github)):
        parser.error("--github expects a unified v0.24.N release and cannot be combined with --flash or --interrupt")
    return args


def main():
    args = parse_args()
    cycles = 2 if args.github else 1
    images = []
    for part, path in (("flash", args.flash), ("firmware", args.firmware)):
        if path:
            images.append(dict(part=part, path=str(path.resolve()), build=image_id(path, part == "flash")))
    certificate = CertificateCheck()
    failures = []
    script = Path(__file__).resolve().parents[1] / "web/tests/update-device.cjs"
    with serial.Serial(args.port, 115200, timeout=0.5, exclusive=True) as port:
        with server(port, failures, args.expect, certificate, raw_session=True) as session:
            check(session and not failures, "Board preflight failed")
            pool, headers = session
            if args.interrupt:
                interrupt_firmware(port, pool, headers, args.firmware, certificate.fingerprint)
            host = pool.host
            pool.close()
            pem = ssl.get_server_certificate((host, 443), timeout=10)
            digest = hashlib.sha256(ssl.PEM_cert_to_DER_cert(pem)).hexdigest()
            check(digest == certificate.fingerprint, "Certificate changed")
            # Pass the PIN only through the private pipe. Never log the full serial output.
            params = dict(origin="https://" + host, pem=pem, auth=headers["authorization"],
                          images=images, github=args.github)
            with subprocess.Popen(["node", str(script)], stdin=subprocess.PIPE, text=True) as browser:
                browser.stdin.write(json.dumps(params))
                browser.stdin.close()
                started = time.monotonic()
                deadline = started + 600
                boots = flash_boots = 0
                fallback = False
                ready = False
                try:
                    while browser.poll() is None:
                        check(time.monotonic() < deadline, "UI update timeout")
                        line = port.readline()
                        if b"openbikesensor.org - OBS/" in line:
                            boots += 1
                            ready = False
                            port.write(b"I")  # Improv prefix requests server mode after installation.
                            print(f"{time.monotonic() - started:.1f}s Application boot detected", flush=True)
                        if b"Native HTTPS ready" in line:
                            ready = True
                        if b"Firmware validated." in line:
                            print("Firmware validated", flush=True)
                        if flash_start(line):
                            flash_boots += 1
                            print(f"{time.monotonic() - started:.1f}s Flash App start {flash_boots}", flush=True)
                        if marker := flash_marker(line):
                            print(f"{time.monotonic() - started:.1f}s {marker}", flush=True)
                            if marker in ("Returning to previous application", "VERIFY FAILED"):
                                fallback = True
                        check(not any(msg in line for msg in (b"Guru Meditation", b"Brownout detector", b"panic'ed")),
                              "Crash during update")
                    check(browser.returncode == 0, "UI update failed")
                    check(not fallback, "Flash App failed verification or returned to the previous image")
                    check(flash_boots == cycles, f"Unexpected Flash App boot count: {flash_boots}")
                    check(boots == cycles and ready, f"Expected {cycles} application boots into HTTPS server mode")
                finally:
                    if browser.poll() is None:
                        browser.terminate()
    print("Update cycle passed")


if __name__ == "__main__":
    main()
