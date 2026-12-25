"""Loopback-only UI fixture server. Never reads device data or contacts a portal."""
import argparse
import gzip
import json
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPSServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
from generate_http_assets import assets

parser = argparse.ArgumentParser()
parser.add_argument("--port", type=int, default=8080)
parser.add_argument("--delay", type=int, default=0, help="milliseconds per API call")
parser.add_argument("--strict", action="store_true")
parser.add_argument("--scenario", choices=["normal", "guide", "fresh", "no-sd", "no-fix", "no-gps", "large",
                                           "portal-error", "no-flash", "interrupted", "auth"], default="normal")
args = parser.parse_args()
scenario = args.scenario
lock = threading.Lock()
ride = (HERE / "fixtures/ride.csv").read_bytes()
files = {"/2026-01-%02dT12.00.00-demo.obsdata.csv" % i: ride for i in range(1, 150 if scenario == "large" else 4)}
files.update({"/.hidden": b"", "/uploaded/ride.obsdata.csv": ride, "/trash/2026-01-01T12.00.00-demo.obsdata.csv": ride + b"\n"})
# Synthetic location near OpenBikeSensor e. V., Liststraße 43, 70180 Stuttgart.
# Coordinates © OpenStreetMap contributors (ODbL).
home = dict(lat=48.76298, lon=9.17140)
fingerprint = "0123456789abcdef" * 4
settings = dict(name="OBS Stuttgart", url="https://example.org", tokenSet=scenario != "fresh", left=32, right=30,
                seconds=5, display=15, privacy=1, bluetooth=True, wifi=[dict(ssid="Demo", trusted=False)],
                ssid="Demo", rssi=-46, zones=[dict(**home, radius=500)], presets="[]")
versions = dict(failed=False, firmware="v0.24.100", flash="" if scenario == "no-flash" else "v0.3.111", result="")


if scenario == "guide":
    sample = HERE.parents[1] / "docs/software/firmware/classic/obs-to-hlrs.obsdata.csv"
    files = {
        "/2026-06-14T09.00.00-hlrs.obsdata.csv": sample.read_bytes(),
        "/2026-06-13T16.30.00-empty.obsdata.csv": b"".join(ride.splitlines(keepends=True)[:2]),
        "/uploaded/2026-01-01T12.00.00-demo.obsdata.csv": ride,
    }
    settings.update(name="OBS Classic", zones=[])
    versions.update(firmware="v0.24-dev", flash="v0.5.142")


class Handler(BaseHTTPRequestHandler):
    def send(self, value, status=200, mime="application/json"):
        data = value if isinstance(value, bytes) else json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError):
            pass  # The browser left the view.

    def do_GET(self):
        url = urlsplit(self.path)
        if url.path == "/" or url.path.startswith("/ui/"):
            asset = assets().get("/ui/" if url.path == "/" else url.path)
            if asset:
                return self.send(gzip.decompress(asset[0]), mime=asset[2])
        acquired = lock.acquire(blocking=not args.strict)
        if not acquired:
            return self.send({"error": "parallel request"}, 429)
        try:
            time.sleep(args.delay / 1000)
            values = parse_qs(url.query, keep_blank_values=True)
            if self.command == "POST":
                body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
                if "urlencoded" in self.headers.get("Content-Type", ""):
                    values = parse_qs(body.decode(), keep_blank_values=True)
            self.route(url.path.removeprefix("/api/v1/"), {k: v[0] for k, v in values.items()})
        finally:
            lock.release()

    do_POST = do_GET

    def route(self, key, data):
        path = data.get("path", "/")
        if scenario == "auth":
            return self.send({"error": "PIN"}, 401)
        if key == "status":
            return self.send(dict(name=settings["name"], hardware="Classic", variant="OBS Classic", portal=settings["tokenSet"],
                                  firmware=versions["firmware"], flash=versions["flash"], online=True))
        if key == "power":
            if self.command != "POST":
                return self.send({"error": "method"}, 405)
            if data not in ({"mode": "server"}, {"mode": "road"}):
                return self.send({"error": "invalid"}, 400)
            return self.send(dict(ok=True), 202)
        if key == "settings":
            return self.send(settings)
        if key == "settings/reset":
            return self.send({k: "queued" if k in ("flash", "flashCert") else "done" for k in data})
        if key == "settings/restore":
            return self.send(dict(ok=True))
        if key.startswith("settings/"):
            section = key.split("/")[1]
            if section in ("zone", "wifi"):
                items = settings["zones" if section == "zone" else "wifi"]
                i = int(data["index"])
                if data.get("remove"):
                    items.pop(i)
                else:
                    item = (dict(ssid=data["ssid"], trusted="trusted" in data) if section == "wifi" else
                            {k: float(data[k]) for k in ("lat", "lon", "radius")})
                    items[i:i+1] = [item]
            elif section == "bike":
                settings.update({k: data[k] for k in ("name", "left", "right", "seconds")})
                settings["presets"] = json.loads(data["presets"])
                settings["display"] = settings["display"] & ~32 | (32 if "swap" in data else 0)
            elif section in ("privacy", "display"):
                settings[section] = int(data["bits"])
            elif section == "bluetooth":
                settings[section] = "bluetooth" in data
            elif section == "portal":
                settings.update(url=data["url"], tokenSet="clear" not in data and bool(data.get("token") or settings["tokenSet"]))
        if key == "tracks/counts":
            return self.send({folder: sum(p.rsplit("/", 1)[0] == folder.rstrip("/") and
                              p.endswith(".obsdata.csv") and not p.split("/")[-1].startswith(".") for p in files)
                              for folder in ("/", "/uploaded", "/trash") if folder != data.get("exclude")})
        if key in ("tracks", "files"):
            if scenario == "no-sd":
                return self.send({"error": "storage"}, 503)
            rows = [dict(name=p.split("/")[-1], size=len(b), dir=False) for p, b in files.items()
                    if p.rsplit("/", 1)[0] == path.rstrip("/") and (key == "files" or p.endswith(".csv"))]
            if key == "files" and path == "/":
                rows.extend(dict(name=d, size=0, dir=True) for d in ("uploaded", "trash"))
            i = int(data.get("offset", 0))
            return self.send(dict(files=rows[i:i+64], more=len(rows) > i+64))
        if key == "/sd":
            if path not in files:
                return self.send({"error": "missing"}, 404)
            return self.send(files[path], mime="text/csv")
        if key in ("tracks/upload", "files/action"):
            if key == "tracks/upload" and scenario == "portal-error":
                return self.send({"error": "network"}, 503)
            action = data["action"]
            if path not in files:
                return self.send({"error": "missing"}, 404)
            trash = path.startswith("/trash/")
            if key == "files/action":
                if not ((action == "delete" and trash) or (action == "trash" and not trash) or
                        (action == "restore" and (trash or path.startswith("/uploaded/")))):
                    return self.send({"error": "invalid"}, 400)
            elif trash or action != "upload":
                return self.send({"error": "invalid"}, 400)
            target = {"trash": "/trash/", "restore": "/", "upload": "/uploaded/"}.get(action, "") + path.split("/")[-1]
            if target != path and target in files:
                return self.send({"error": "collision"}, 409)
            content = files.pop(path)
            if action != "delete":
                files[target] = content
            return self.send(dict(location="https://example.org/tracks/1" if action == "upload" else ""))
        if key == "portal/check":
            if scenario == "portal-error":
                return self.send({"error": "dns"}, 503)
            return self.send(dict(version="0.9.0"))
        if key == "wifi/scan":
            return self.send(dict(networks=[dict(ssid="Demo", rssi=-46), dict(ssid="Workshop", rssi=-68)]))
        display = dict(variant="OBS Classic", panel="SSD1306 · I²C", displayAck=True,
                       i2cError=0, i2cClock=400, i2cTimeout=50)
        if key == "selftest/sd":
            if self.command != "POST":
                return self.send({"error": "method"}, 405)
            if scenario == "no-sd":
                return self.send({"error": "sdTestFailed"}, 503)
            return self.send(dict(bytes=10240, writeUs=125000))
        if key == "selftest":
            return self.send({**display, "Left raw": 81, "Right raw": 101, "buttonChanged": 10, "buttonDown": False,
                              "messages": int(time.monotonic()), "fix": scenario != "no-fix",
                              "sd": scenario != "no-sd", "sdMHz": 0 if scenario == "no-sd" else 20, "voltage": 4.1})
        if key == "sensors":
            return self.send({"Left (cm)": 82, "Right (cm)": 101, "Left raw": 81, "Right raw": 101})
        if key == "device":
            if data.get("details") == "1":
                return self.send({"hardware": {"Chip": "ESP32", "Chip id": "A1B2C3D4E5F6"},
                                  "buildInfo": {"App size (B)": 2828624, "App space (B)": 655360,
                                                "DEVELOP": True, "Log default level": 3, "Core debug level": 4},
                                  "spiffsFiles": [{"name": "config.json", "size": 1536,
                                                   "modified": "2026-01-01 12:00:00"}],
                                  "httpsCertificate": {"Certificate SHA-256": fingerprint,
                                                       "Public key": "EC 256 bits",
                                                       "Valid from": "2026-01-01 00:00:00 UTC",
                                                       "Valid until": "2036-01-01 00:00:00 UTC",
                                                       "Validity by device clock": "Valid"},
                                  "partitions": {"running": "app"},
                                  "connection": {"SSID": "Workshop"},
                                  "HTTP": {"protocol": "HTTPS", "preHttpsMinimum": 115128,
                                           "firstTlsMinimum": 43344}})
            return self.send({**display, "Flash App": versions["flash"], "Free heap": 91000, "IP": "192.0.2.1",
                              "Fingerprint": fingerprint, "Left (cm)": 82, "Right (cm)": 101})
        if key == "gps":
            return self.send(dict(Receiver="M8", Baud=115200, Fix=scenario not in ("no-fix", "no-gps"), Alive=scenario != "no-gps",
                                  Satellites=8, **{"Receive buffer overflows": 0}, **home, log=" // Startup // Demo log"))
        if key == "gps/capture":
            return self.send(bytes(8) + b"$GPGLL,,,,,,V\r\n", mime="application/octet-stream")
        if key == "update/status":
            return self.send(versions)
        if key in ("update/flash", "update/firmware"):
            versions["failed"] = scenario == "interrupted"
            if scenario == "interrupted":
                versions["result"] = "Update failed. network"
            else:
                versions[key.split("/")[1]] = data["downloadUrl"].split("/")[-2]
        if key == "/settings/backup.json":
            return self.send(settings)
        if self.command == "POST":
            return self.send(dict(ok=True))
        self.send({"error": "missing"}, 404)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        key, cert = Path(tmp) / "key.pem", Path(tmp) / "cert.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                        "-nodes", "-days", "1", "-subj", "/CN=localhost", "-addext",
                        "subjectAltName=IP:127.0.0.1,DNS:localhost", "-out", cert, "-keyout", key], check=True)
        with ThreadingHTTPSServer(("127.0.0.1", args.port), Handler, certfile=cert, keyfile=key) as server:
            print(f"UI at https://127.0.0.1:{args.port}/ with a temporary local certificate", flush=True)
            server.serve_forever()
