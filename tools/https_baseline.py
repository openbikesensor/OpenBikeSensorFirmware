#!/usr/bin/env python3
"""Measure the configuration server on a dedicated OpenBikeSensor."""

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
import getpass
import hashlib
import http.client
import json
from pathlib import Path
import re
import ssl
import statistics
import time
from urllib.parse import urlencode
import uuid


NOT_FOUND = "/__obs_baseline_missing__"
PROTECTED = (
    ("GET", "/", b"Navigation"),
    ("GET", "/settings/wifi", b"WiFi Settings"),
    ("GET", "/settings/general", b"General"),
    ("GET", "/settings/privacy", b"Privacy Zones"),
    ("GET", "/settings/security", b"Settings Security"),
)


class CheckFailed(Exception):
    pass


def require(condition, message):
    if not condition:
        raise CheckFailed(message)


class Device:
    def __init__(self, args, cert):
        self.args = args
        self.cert = cert
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        # The legacy leaf has a DNS SAN for obs.local. Pin it before sending requests to an IP.
        self.context.check_hostname = False
        self.context.verify_mode = ssl.CERT_NONE
        self.checks = []
        self.handshakes_ms = []
        self.tls = {}
        self.about = {}
        self.parallel = []

    def request(self, listener, method, path, *, status, marker=None, location=None,
                challenge=False, pin=None, headers=None, body=None, measure=False):
        # The legacy fork flushes header-only redirects from its keep-alive buffer.
        headers = {"Connection": "keep-alive", **(headers or {})}
        if pin is not None:
            token = base64.b64encode(f"obs:{pin}".encode()).decode("ascii")
            headers["Authorization"] = f"Basic {token}"
        label = f"{listener.upper()} {method} {path}"
        if listener == "https":
            conn = http.client.HTTPSConnection(self.args.host, self.args.https_port,
                                               timeout=self.args.timeout, context=self.context)
        else:
            conn = http.client.HTTPConnection(self.args.host, self.args.http_port,
                                              timeout=self.args.timeout)
        check = {"listener": listener, "method": method, "path": path,
                 "authorization_sent": pin is not None, "expected_status": status}
        self.checks.append(check)
        try:
            if listener == "https":
                started = time.monotonic()
                conn.connect()
                require(conn.sock.getpeercert(binary_form=True) == self.cert,
                        f"{label} presented an unexpected certificate")
                if measure:
                    self.handshakes_ms.append((time.monotonic() - started) * 1000)
                    self.tls = {"version": conn.sock.version(), "cipher": conn.sock.cipher()[0]}
            started = time.monotonic()
            conn.request(method, path, body=body, headers=headers)
            response = conn.getresponse()
            check["status"] = response.status
            data = response.read()
            check["request_ms"] = round((time.monotonic() - started) * 1000, 3)
            require(response.status == status, f"{label} returned {response.status}, expected {status}")
            require(response.getheader("Location") == location, f"{label} unexpected Location")
            auth = response.getheader("WWW-Authenticate", "")
            if challenge:
                require(auth.startswith('Basic realm="OBS-') and auth.endswith('"'),
                        f"{label} missing OBS Basic challenge")
                require(data.strip() == b"401: See OBS display", f"{label} unexpected denial body")
            else:
                require(not auth, f"{label} unexpected authentication challenge")
            if marker is not None:
                require(marker in data, f"{label} missing expected page content")
            check["passed"] = True
            return response, data
        except (OSError, http.client.HTTPException, CheckFailed) as exc:
            check["passed"] = False
            if isinstance(exc, CheckFailed):
                raise
            raise CheckFailed(f"{label} failed ({type(exc).__name__})") from exc
        finally:
            conn.close()

    def certificate(self, listener, pin=None):
        response, data = self.request(listener, "GET", "/cert", status=200, pin=pin)
        require(response.getheader("Content-Type") == "application/octet-stream",
                f"{listener} /cert unexpected content type")
        require(response.getheader("Content-Disposition") == 'attachment; filename="obs.crt"',
                f"{listener} /cert unexpected attachment name")
        try:
            der = ssl.PEM_cert_to_DER_cert(data.decode("ascii"))
        except (ValueError, UnicodeError) as exc:
            raise CheckFailed(f"{listener} /cert did not return PEM") from exc
        require(der == self.cert, f"{listener} /cert differs from the pinned TLS leaf")

    def denied(self, listener):
        for method, path, _ in PROTECTED:
            self.request(listener, method, path, status=401, challenge=True)
        self.request(listener, "GET", "/cert", status=401, challenge=True)
        self.request(listener, "GET", "/settings/backup.json", status=401, challenge=True)
        self.request(listener, "POST", "/settings/security", status=401, challenge=True, body=b"")
        self.request(listener, "GET", NOT_FOUND, status=401, challenge=True)
        self.request(listener, "POST", "/about", status=401, challenge=True)
        self.request(listener, "GET", "/", status=401, challenge=True, pin="invalid-baseline-pin")

    def authenticated(self, listener, pin):
        for method, path, marker in PROTECTED:
            self.request(listener, method, path, status=200, pin=pin, marker=marker)
        self.request(listener, "GET", NOT_FOUND, status=404, pin=pin)
        self.request(listener, "POST", "/about", status=404, pin=pin, body=b"")
        self.certificate(listener, pin)

    def landing(self):
        for method, path in (("GET", "/"), ("GET", "/settings/security"),
                             ("POST", "/about"), ("GET", NOT_FOUND)):
            self.request("http", method, path, status=200, marker=b"Enable unencrypted access")

    def restore_backup(self, pin):
        _, backup = self.request("https", "GET", "/settings/backup.json", status=200, pin=pin)
        boundary = uuid.uuid4().hex
        body = (
            f"--{boundary}\r\n"
            'Content-Disposition: form-data; name="upload"; filename="baseline.json"\r\n'
            "Content-Type: application/json\r\n\r\n"
        ).encode() + backup + f"\r\n--{boundary}--\r\n".encode()
        response, data = self.request(
            "https", "POST", "/settings/restore", status=200, pin=pin, body=body,
            headers={"Content-Type": f"multipart/form-data; boundary={boundary}"},
        )
        self.checks[-1]["upload_bytes"] = len(body)
        require(response.reason == "Restore successful!" and data == b"OK",
                "Configuration restore did not acknowledge success")
        _, restored = self.request("https", "GET", "/settings/backup.json", status=200, pin=pin)
        require(json.loads(restored) == json.loads(backup), "Restored configuration differs from backup")

    def native_checks(self, pin):
        for path in ("/gps", "/delete", "/updatesd", "/updateFlash", "/settings/backup", "/sd"):
            self.request("https", "GET", path, status=200, pin=pin)
        self.request("https", "GET", "/sd?" + urlencode({"path": NOT_FOUND}), status=404, pin=pin)
        for path in ("/updatesd", "/updateFlash", "/settings/restore"):
            self.request("https", "POST", path, status=401, challenge=True, body=b"")
        # A form with a valid first field and malformed suffix must be rejected as a unit.
        _, before = self.request("https", "GET", "/settings/backup.json", status=200, pin=pin)
        self.request("https", "POST", "/settings/security", status=400, pin=pin,
                     headers={"Content-Type": "application/x-www-form-urlencoded"},
                     body=b"pin=12345678&extra=%xx")
        self.request("https", "POST", "/settings/restore", status=500, pin=pin,
                     headers={"Content-Type": "multipart/form-data; boundary=obs"},
                     body=b'--obs\r\nContent-Disposition: form-data; name="upload"\r\n\r\n{}')
        _, after = self.request("https", "GET", "/settings/backup.json", status=200, pin=pin)
        require(json.loads(before) == json.loads(after), "Rejected POST changed the configuration")

    def parallel_about(self, pin, rounds):
        # Use independent clients and fresh TLS sessions. The server previously
        # ran out of heap while rendering About with two sessions open.
        def sample():
            peer = Device(self.args, self.cert)
            _, page = peer.request("https", "GET", "/about", status=200, pin=pin,
                                   marker=b"HTTPS certificate", measure=True)
            peer.check_about(page)
            require(peer.about.get("Certificate SHA-256") == hashlib.sha256(self.cert).hexdigest(),
                    "Incomplete or incorrect About response during parallel test")
            return {"tcp_tls_ms": round(peer.handshakes_ms[0], 3), "about": peer.about}

        with ThreadPoolExecutor(max_workers=2) as pool:
            for _ in range(rounds):
                requests = [pool.submit(sample) for _ in range(2)]
                self.parallel.append([request.result() for request in requests])
        time.sleep(5)
        self.parallel.append([sample()])

    def check_about(self, about):
        for field in ("Chip Model", "Chip Revision", "IDF Version", "Arduino Version",
                      "Heap size", "Free heap", "Min. free heap", "Free internal bytes",
                      "Largest internal block", "Server stack low water (bytes)", "Certificate SHA-256",
                      "Public key", "Valid from", "Valid until"):
            match = re.search(rb"<b>" + re.escape(field.encode()) + rb":</b> ([^<]+)", about)
            if match:
                self.about[field] = match[1].decode("ascii").strip()
        # Older firmware has no certificate section.
        if b"<h3>HTTPS certificate</h3>" in about:
            require(self.about.get("Certificate SHA-256") == hashlib.sha256(self.cert).hexdigest(),
                    "About fingerprint differs from the pinned TLS certificate")

    def run(self):
        self.denied("https")
        if self.args.network == "trusted":
            self.denied("http")
        else:
            self.landing()
            self.certificate("http")
            self.request("http", "POST", "/http", status=302, location="/", body=b"")
            self.landing()
        pin = getpass.getpass("Disposable OBS PIN (see OLED) ")
        require(pin and pin != "invalid-baseline-pin", "A disposable OBS PIN is required")
        self.authenticated("https", pin)
        if self.args.network == "trusted":
            self.authenticated("http", pin)
        if self.args.http_opt_in:
            root = f"http://{self.args.host}:{self.args.http_port}/"
            self.request("http", "POST", "/http", status=302, location="/",
                         headers={"Referer": root}, body=b"")
            self.denied("http")
            self.authenticated("http", pin)
        for _ in range(self.args.samples):
            self.request("https", "GET", "/", status=200, pin=pin, measure=True)
        _, about = self.request("https", "GET", "/about", status=200, pin=pin, marker=b"ESP32")
        self.check_about(about)
        if getattr(self.args, "native_checks", False):
            self.native_checks(pin)
        if self.args.sd_fixture:
            remote, local = self.args.sd_fixture
            query = urlencode({"path": remote})
            _, data = self.request("https", "GET", f"/sd?{query}", status=200, pin=pin)
            require(data == Path(local).read_bytes(), "SD download differs from local fixture")
            self.checks[-1]["download_bytes"] = len(data)
        if self.args.restore_backup:
            self.restore_backup(pin)
        if getattr(self.args, "parallel_rounds", 0):
            self.parallel_about(pin, self.args.parallel_rounds)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    parser.add_argument("--network", choices=("trusted", "untrusted", "ap"), required=True)
    parser.add_argument("--cert", type=Path, required=True, help="known public certificate in PEM format")
    parser.add_argument("--http-port", type=int, default=80)
    parser.add_argument("--https-port", type=int, default=443)
    parser.add_argument("--samples", type=int, default=10, help="number of fresh TLS connections to time")
    parser.add_argument("--timeout", type=float, default=15)
    parser.add_argument("--http-opt-in", action="store_true", help="enable port 80 config until restart")
    parser.add_argument("--sd-fixture", nargs=2, metavar=("REMOTE_PATH", "LOCAL_FILE"))
    parser.add_argument("--native-checks", action="store_true",
                        help="check additional pages and rejected POSTs on a disposable native server")
    parser.add_argument("--parallel-rounds", type=int, default=0,
                        help="run pairs of concurrent HTTPS About requests, then sample after five seconds")
    parser.add_argument("--restore-backup", action="store_true",
                        help="upload and restore a copy of the current disposable configuration")
    parser.add_argument("--firmware", required=True, help="firmware commit or build identifier")
    parser.add_argument("--board", required=True, help="board variant and chip revision")
    args = parser.parse_args()
    if args.parallel_rounds < 0:
        parser.error("--parallel-rounds cannot be negative")
    if args.samples < 1 or args.timeout <= 0:
        parser.error("--samples and --timeout must be positive")
    if args.http_opt_in and args.network == "trusted":
        parser.error("--http-opt-in applies to untrusted and AP scenarios")

    try:
        device = Device(args, ssl.PEM_cert_to_DER_cert(args.cert.read_text(encoding="ascii")))
    except (OSError, ValueError) as exc:
        parser.error(f"Cannot load the public PEM certificate ({type(exc).__name__})")

    error = None
    try:
        device.run()
    except CheckFailed as exc:
        error = str(exc)
    except (OSError, ValueError, EOFError) as exc:
        error = f"Baseline could not complete ({type(exc).__name__})"

    samples = device.handshakes_ms
    print(json.dumps({
        "passed": error is None,
        "failure": error,
        "firmware": args.firmware,
        "board": args.board,
        "network": args.network,
        "http_opt_in": args.http_opt_in,
        "client_openssl": ssl.OPENSSL_VERSION,
        "leaf_sha256": hashlib.sha256(device.cert).hexdigest(),
        "tls": device.tls,
        "about": device.about,
        "parallel_about": device.parallel,
        "tcp_tls_samples_ms": [round(sample, 3) for sample in samples],
        "tcp_tls_median_ms": round(statistics.median(samples), 3) if samples else None,
        "checks": device.checks,
    }, indent=2))
    return int(error is not None)


if __name__ == "__main__":
    raise SystemExit(main())
