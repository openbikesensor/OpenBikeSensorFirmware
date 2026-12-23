#!/usr/bin/env python3
"""Opt-in bench test. Replaces firmware via the real SPA and watches the USB boot log."""
import argparse
import hashlib
import json
from pathlib import Path
import ssl
import subprocess
import time

import serial

from obs_smoke import CertificateCheck, check, server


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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--expect", required=True)
    parser.add_argument("--firmware", required=True, type=Path)
    parser.add_argument("--flash", type=Path, help="Also replace the Flash App first")
    parser.add_argument("--install", action="store_true", required=True, help="Write the selected images")
    args = parser.parse_args()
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
            host = pool.host
            pool.close()
            pem = ssl.get_server_certificate((host, 443), timeout=10)
            digest = hashlib.sha256(ssl.PEM_cert_to_DER_cert(pem)).hexdigest()
            check(digest == certificate.fingerprint, "Certificate changed")
            # Pass the PIN only through the private pipe. Never log the full serial output.
            params = dict(origin="https://" + host, pem=pem, auth=headers["authorization"], images=images)
            with subprocess.Popen(["node", str(script)], stdin=subprocess.PIPE, text=True) as browser:
                browser.stdin.write(json.dumps(params))
                browser.stdin.close()
                deadline = time.monotonic() + 600
                boots = 0
                ready = False
                try:
                    while browser.poll() is None:
                        check(time.monotonic() < deadline, "UI update timeout")
                        line = port.readline()
                        if b"openbikesensor.org - OBS/" in line:
                            boots += 1
                            port.write(b"I")  # Improv prefix requests server mode after installation.
                            print("Application boot detected", flush=True)
                        if b"Native HTTPS ready" in line:
                            ready = True
                        if b"Firmware validated." in line or b"OpenBikeSensorFlash version" in line:
                            print("Firmware validated" if b"validated" in line else "Flash App started", flush=True)
                        check(not any(msg in line for msg in (b"Guru Meditation", b"Brownout detector", b"panic'ed")),
                              "Crash during update")
                    check(browser.returncode == 0, "UI update failed")
                    check(boots == 1 and ready, "Expected one application boot into HTTPS server mode")
                finally:
                    if browser.poll() is None:
                        browser.terminate()
    print("Update cycle passed")


if __name__ == "__main__":
    main()
