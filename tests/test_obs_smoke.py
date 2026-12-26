"""Exercise the OBS smoke checks without device hardware."""
import asyncio
import gzip
import hashlib
import io
import json
from pathlib import Path
from unittest.mock import AsyncMock, MagicMock, Mock, call, patch
from threading import Barrier, get_ident
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import obs_improv as improv
import obs_smoke
from obs_ui_smoke import exercise
from obs_ui_update import flash_marker, flash_start, image_id, parse_args as update_args
from obs_smoke import (CertificateCheck, check_ble_advertisement, bluetooth_disabled, diagnostics, tracks, check_measurements, check_csv_measurements, check_recording, check_recovery, check_reuse, check_voltage,
                       check_response_framing, check_routes, concurrent_https, parse_args, tls_memory, wait_for_button, wait_for_recording,
                       wait_for_usb_button, ble_sessions, check_ble, monitor_ble, recording_line)


class ImprovTests(unittest.TestCase):
    def test_capabilities_schema(self):
        for value in (True, False):
            line = improv.CAPABILITIES + json.dumps({"selftest": 1, "ready": value}).encode()
            self.assertIs(improv.capabilities(line), value)
        for data in ({"ready": False}, {"selftest": 1, "ready": 0}, {"selftest": True, "ready": False},
                     {"selftest": 1, "ready": True, "ssid": "private"}):
            with self.assertRaises(ValueError):
                improv.capabilities(improv.CAPABILITIES + json.dumps(data).encode())

    def test_startup_probe(self):
        port = Mock()
        info = ["OpenBikeSensor", "version", "OBS Classic", "id"]
        with patch.object(obs_smoke.time, "monotonic", return_value=0.12) as now, \
                patch.object(improv, "read_event") as event, patch.object(improv, "parse_self_test"):
            probe = obs_smoke.StartupProbe(port, 0)

            def receive(t, item):
                now.return_value = t
                event.return_value = item
                probe.read("OBS Classic")

            receive(2.8, (1, 2, []))
            receive(2.81, b'OBS CAPABILITIES {"selftest":1,"ready":false}')
            receive(2.83, (4, 3, info))
            receive(3, b"OBS SELFTEST {}")
            with self.assertRaisesRegex(ValueError, "Unexpected early"):
                receive(3.1, b"OBS SELFTEST {}")
            receive(3.2, b'OBS CAPABILITIES {"selftest":1,"ready":true}')
            receive(3.84, b"log")
            receive(3.86, (4, 3, info))
            receive(4.84, b"Native HTTPS ready")
            with self.assertRaisesRegex(ValueError, "Missing device"):
                probe.finish()
            receive(4.88, (4, 3, info))
            self.assertEqual(probe.finish(), info)
            self.assertAlmostEqual(max(probe.delays), 0.04)
            probe.delays.append(1)
            with self.assertRaisesRegex(ValueError, "follow-up"):
                probe.finish()

    def test_log_and_binary_with_embedded_newline(self):
        data = improv.frame(4, b"\x07\x0b\x0a1234567890")
        port = io.BytesIO(b"log\r\n" + data)
        self.assertEqual(improv.read_event(port), b"log\r")
        self.assertEqual(improv.read_event(port), (4, 7, ["1234567890"]))

    def test_corruption(self):
        packet = improv.frame(1, b"\x02")
        for data in [packet[:-2], packet[:-2] + b"\x00", improv.frame(4, b"\x03\x01\x05"),
                     improv.frame(4, b"\x07\x00\x00")]:
            with self.subTest(data=data), self.assertRaises(ValueError):
                improv.read_event(io.BytesIO(data))

    def test_clear_error_then_provisioning(self):
        port = io.BytesIO(improv.frame(2, b"\0") + improv.frame(1, b"\3") + improv.frame(2, b"\3"))
        self.assertEqual(improv.expect(port, 1, 3), [])
        self.assertEqual(improv.expect(port, 2, 3), [])

    def test_hostname_wire_format(self):
        port = Mock()
        port.read.side_effect = io.BytesIO(improv.frame(4, b"\x05\x07\x06obs-42")).read
        self.assertEqual(improv.hostname(port, "obs-42"), "obs-42")
        port.write.assert_called_once_with(improv.frame(3, b"\x05\x06obs-42"))

    def test_device_id_mismatch(self):
        port = Mock()
        port.read.side_effect = io.BytesIO(improv.frame(4, b"\x06\x04\x03abc")).read
        with self.assertRaisesRegex(ValueError, "device name"):
            improv.check_names(port, "other")

    def test_hostname_cleanup_after_reboot_failure(self):
        port = Mock()
        with patch.object(obs_smoke, "improv") as usb, patch.object(obs_smoke, "server") as server:
            usb.hostname.return_value = "obs"
            usb.device_info.return_value = ["OpenBikeSensor", "v1", "OBS Classic", "device"]
            usb.check_names.side_effect = lambda *_: usb.hostname.call_args.args[1]
            server.return_value.__enter__.side_effect = ValueError("unavailable")
            with self.assertRaisesRegex(ValueError, "unavailable"):
                obs_smoke.hostname_test(port, [], Mock(), Mock())
            usb.hostname.assert_called_with(port, "obs")

    def test_guest_requires_server(self):
        with self.assertRaises(SystemExit), patch("sys.stderr", io.StringIO()):
            parse_args(["usb", "--serial-only", "--improv-guest", "guest.txt"])

    def test_guest_cleanup_only_removes_exact_append(self):
        original = [{"ssid": "home", "trusted": True}]
        guest = {"ssid": "test", "trusted": False}
        args = Mock()
        args.improv_guest.expanduser.return_value.read_bytes.return_value = b"test\npassword\n"
        for saved in (original + [guest], [guest] + original, original + [dict(guest, trusted=True)]):
            pool = Mock()
            pool.request.side_effect = [Mock(status=200, data=json.dumps({"wifi": saved})),
                                        Mock(status=200), Mock(status=200, data=json.dumps({"wifi": original}))]
            with self.subTest(saved=saved), patch.object(obs_smoke, "server") as server, \
                    patch.object(obs_smoke, "improv") as usb:
                server.return_value.__enter__.return_value = (pool, {})
                usb.expect.side_effect = [[], [], ["https://192.168.1.2/"]]
                if saved == original + [guest]:
                    obs_smoke.guest_test(Mock(), [], args, Mock(), original)
                    self.assertEqual(pool.request.call_args_list[1].kwargs["body"], "index=1&remove=on")
                    self.assertEqual(pool.request.call_count, 3)
                else:
                    with self.assertRaisesRegex(ValueError, "refusing automatic deletion"):
                        obs_smoke.guest_test(Mock(), [], args, Mock(), original)
                    self.assertEqual(pool.request.call_count, 1)

    def test_existing_guest_never_submits_credentials(self):
        args = Mock()
        args.improv_guest.expanduser.return_value.read_bytes.return_value = b"test\npassword\n"
        port = Mock()
        with self.assertRaisesRegex(ValueError, "new guest SSID"):
            obs_smoke.guest_test(port, [], args, Mock(), [{"ssid": "test", "trusted": True}])
        port.write.assert_not_called()

    def test_binary_wifi_request(self):
        port = io.BytesIO()
        improv.request(port, 1, b"guest", b"secret")
        self.assertEqual(port.getvalue(), improv.frame(3, b"\x01\x0d\x05guest\x06secret"))


class BleAdvertisementTests(unittest.TestCase):
    def test_simra_discovery(self):
        adv = Mock(local_name="OpenBikeSensor-" + "ä" * 7,
                   service_uuids=["1fe7faf9-ce63-4236-0004-000000000000",
                                  "0000180d-0000-1000-8000-00805f9b34fb"])
        check_ble_advertisement(adv)
        for name in (None, "MyBike", "openbikesensor-bike", adv.local_name + "x"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                check_ble_advertisement(Mock(local_name=name, service_uuids=adv.service_uuids))
        adv.service_uuids.pop(0)
        with self.assertRaisesRegex(ValueError, "Missing services"):
            check_ble_advertisement(adv)


class BleLogTests(unittest.TestCase):
    def test_connection_messages(self):
        messages = ["BTLE connected!", "BTLE disconnected!",
                    "BTLE connected, free heap 133392 bytes", "BTLE disconnected: 531"]
        with patch("builtins.print") as output:
            for message in messages + ["BTLE connection failed", "notBTLE connected!"]:
                line = f"I (42) obs: {message}\x1b[0m\r\n".encode()
                self.assertEqual(recording_line(io.BytesIO(line)), line)
        self.assertEqual(output.call_args_list, [call("USB log:", message) for message in messages])

    def test_monitor_counts_writes_and_detects_reboots(self):
        port = io.BytesIO(b"Writing 120 bytes to concrete file done\nBTLE disconnected: 531\n"
                          b"Writing 10000 bytes to concrete file done\nGuru Meditation\n")
        stop = Mock()
        stop.is_set.side_effect = [False, False, False, True, False, True]
        self.assertEqual(monitor_ble(port, stop), 10120)
        with self.assertRaisesRegex(ValueError, "crash"):
            monitor_ble(port, stop)

    def test_explicit_reconnect_cannot_skip_missing_bleak(self):
        with patch.dict(sys.modules, {"bleak": None}):
            self.assertEqual(check_ble("address", "version"), (None, None))
            with self.assertRaisesRegex(ValueError, "require Bleak"):
                check_ble("address", "version", reconnects=1)


class HttpsTests(unittest.TestCase):
    def test_flash_feedback_versions(self):
        startup = b"I (90) flash-sd: OpenBikeSensorFlash v0.5.142, reset reason 0x3\x1b[0m"
        self.assertTrue(flash_start(startup))
        self.assertTrue(flash_start(b"I (90) flash-sd: OpenBikeSensorFlash v0.5-dev, reset reason 0x3"))
        self.assertTrue(flash_start(b"OpenBikeSensorFlash version v0.4.135."))
        self.assertFalse(flash_start(b"App 'OpenBikeSensorFlash', Version: 'v0.5.142'"))
        self.assertEqual(flash_marker(startup), "Reset reason 0x3")
        self.assertEqual(flash_marker(b"flash-sd: 100%\x1b[0m"), "100%")
        self.assertIsNone(flash_marker(b"other: 100%"))
        self.assertIsNone(flash_marker(b"flash-sd: 100%secret"))
        self.assertEqual(flash_marker(b"flash-sd: INSTALLING: WRITING FIRMWARE"), "INSTALLING: WRITING FIRMWARE")
        self.assertEqual(flash_marker(b"flash-sd: Returning to previous application"), "Returning to previous application")

    def test_flash_markers_exclude_unrelated_serial_data(self):
        self.assertEqual(flash_marker(b"\x1b[32mI (90) flash: Running partition: flashApp\x1b[0m"),
                         "Running partition: flashApp")
        self.assertEqual(flash_marker(b"Reset reason 0x3. unrelated"), "Reset reason 0x3")
        self.assertEqual(flash_marker(b"Flash from SD card done. extra"), "Flash from SD card done")
        self.assertEqual(flash_marker(b"rst:0xc (SW_CPU_RESET),boot:0x13"), "rst:0xc")
        self.assertIsNone(flash_marker(b"Running partition: other"))
        self.assertIsNone(flash_marker(b"PIN: 1234"))


    @patch("sys.stderr", new_callable=io.StringIO)
    def test_github_update_requires_explicit_compatible_install(self, stderr):
        base = ["USB", "--expect", "OBS Classic", "--firmware", "preview.bin", "--github"]
        valid = [*base, "v0.24.1072", "--install"]
        self.assertEqual(update_args(valid).github, "v0.24.1072")
        for argv in (valid[:-1], [*valid, "--flash", "flash.bin"], [*valid, "--interrupt"],
                     [*base, "", "--install"], [*base, "v0.23.1", "--install"],
                     [*base, "v0.24.1072/other", "--install"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit) as error:
                update_args(argv)
            self.assertEqual(error.exception.code, 2)

    def test_ui_update_preflight(self):
        image = bytearray(320)
        image[0] = 0xe9
        image[32:36] = bytes.fromhex("3254cdab")
        image[176:208] = bytes(range(32))
        for flash, project in ((True, b"OpenBikeSensorFlash"), (False, b"arduino-lib-builder")):
            image[80:112] = project.ljust(32, b"\0")
            path = Mock()
            path.read_bytes.return_value = image + hashlib.sha256(image).digest()
            self.assertEqual(image_id(path, flash), image[176:208].hex())
            with self.assertRaisesRegex(ValueError, "Wrong image type"):
                image_id(path, not flash)
            path.read_bytes.return_value[-1] ^= 1
            with self.assertRaisesRegex(ValueError, "digest mismatch"):
                image_id(path, flash)

    @patch("obs_ui_smoke.time.sleep")
    @patch("obs_ui_smoke.assets", return_value={})
    def test_ui_rounds(self, assets, sleep):
        pool = Mock()
        pool.assert_fingerprint = "ab" * 32
        data = {
            "status": {"hardware": "Pro", "flash": "v1"},
            "update/status": {"flash": "v1", "failed": False},
            "tracks/counts?exclude=%2F": {"/uploaded": 2, "/trash": 0},
            "gps": {"log": "sample", "Receive buffer overflows": 0},
            "selftest": {"variant": "OBS Pro v2.1", "panel": "ST7567 · SPI", "sd": True, "sdMHz": 20,
                         "displayBus": "spi", "displayFullUs": 1000, "displayFullAgeMs": 0, "displayMaxUs": 1100},
            "device?details=1": {"partitions": {"running": "app"},
                                 "HTTP": {"protocol": "HTTPS", "preHttpsMinimum": 65000, "firstTlsMinimum": 38000},
                                 "hardware": {"Chip id": "ABC"}, "buildInfo": {"DEVELOP": False, "App size (B)": 100},
                                 "spiffsFiles": [{"name": "config.json", "size": 42}],
                                 "httpsCertificate": {"Certificate SHA-256": "AB" * 32, "Public key": "EC 256 bits",
                                                      "Valid from": "2026", "Valid until": "2036"}},
            "tracks": {"files": [{"name": ".hidden.obsdata.csv", "size": 1, "dir": False}], "more": False},
            "tracks/counts": {"/": 0, "/uploaded": 2, "/trash": 0},
            "files": {"files": [{"name": "folder.obsdata.csv", "size": 0, "dir": True},
                                {"name": ".hidden.obsdata.csv", "size": 1, "dir": False}], "more": False},
            "gps?log=0": {"Receive buffer overflows": 3},
            "sensors": {"Left (cm)": 12, "Right (cm)": 34, "Left raw": 12, "Right raw": 34},
            "settings": {"wifi": []},
            "device": {"Internal free": 21000, "Internal minimum": 19000, "Largest block": 17000},
        }

        def request(method, path, **kwargs):
            key = path.removeprefix("/api/v1/").split("?path=")[0]
            self.assertEqual(method, "POST" if key == "selftest/sd" else "GET")
            return Mock(status=200, headers={"Cache-Control": "no-store"}, data=json.dumps(data[key]))

        pool.request.side_effect = request
        exercise(pool, {}, 2, False)
        self.assertEqual(sleep.call_count, 2)
        self.assertEqual(pool.request.call_count, 21)
        self.assertEqual(pool.request.call_args_list[0].args, ("GET", "/api/v1/device"))
        with patch("sys.stdout", new_callable=io.StringIO) as output:
            exercise(pool, {}, 1, False, idle_seconds=125)
        sleep.assert_called_with(125)
        self.assertIn("After idle: free 21,000 (+0)", output.getvalue())
        calls = pool.request.call_args_list
        self.assertEqual(calls[-4:], calls[-8:-4])
        with patch.dict(data["device?details=1"]["httpsCertificate"], {"Certificate SHA-256": "00" * 32}):
            with self.assertRaisesRegex(ValueError, "USB fingerprint"):
                exercise(pool, {}, 1, False)
        with patch.dict(data["device"], {"Internal minimum": 1028}), patch("obs_smoke.report") as report:
            exercise(pool, {}, 1, False)
            report.assert_called_once_with("WARN", "Internal heap low-water mark since boot below 4 KiB (1028 bytes)")
        with patch.dict(data["gps"], {"Receive buffer overflows": -1}):
            with self.assertRaisesRegex(ValueError, "GPS receive buffer overflow"):
                exercise(pool, {}, 1, False)
        data["selftest"]["i2cClock"] = 400
        with self.assertRaisesRegex(ValueError, "I²C diagnostics on SPI"):
            exercise(pool, {}, 1, False)
        data["selftest"] = {"variant": "OBS Pro v2.2/v2.3", "panel": "SSD1306 · I²C",
                            "displayBus": "shared", "displayFullUs": 35000, "displayFullAgeMs": 10, "displayMaxUs": 35000,
                            "i2cClock": 400, "i2cError": 0, "i2cTimeout": 50, "sd": True, "sdMHz": 10}
        exercise(pool, {}, 1, False)
        data["selftest"]["sdMHz"] = 4
        data["selftest/sd"] = {"bytes": 10240, "writeUs": 125000}
        exercise(pool, {}, 1, False, sd_write=True)
        self.assertEqual(sum(call.args[0] == "POST" for call in pool.request.call_args_list), 1)
        with patch.dict(data["selftest/sd"], {"writeUs": 0}):
            with self.assertRaisesRegex(ValueError, "Invalid SD write result"):
                exercise(pool, {}, 1, False, sd_write=True)
        data["tracks"]["files"][0]["size"] = 2
        with self.assertRaisesRegex(ValueError, "listings disagree"):
            exercise(pool, {}, 1, False)
        data["tracks"]["files"][0]["size"] = 1
        data["gps?log=0"]["log"] = "unexpected"
        with self.assertRaisesRegex(ValueError, "Unrequested GPS log"):
            exercise(pool, {}, 1, False)

    def test_routes(self):
        self.assertFalse(parse_args(["port"]).https_routes)
        self.assertTrue(parse_args(["port", "--https-routes"]).https_routes)

        def asset(data, media, policy):
            body = gzip.compress(data)
            fields = {"Vary": "Accept-Encoding", "Content-Type": media, "Content-Length": str(len(body)), "Content-Encoding": "gzip",
                      "Cache-Control": "private, " + policy,
                      "ETag": '"' + hashlib.sha256(body).hexdigest()[:16] + '"'}
            return [Mock(status=code, headers=fields, data=payload)
                    for code, payload in [(200, body), (200, b""), (304, b"")]]

        preview = asset(b'<script src="/ui/app.abc.js"></script>', "text/html", "no-cache")
        bundle = asset(b'["/ui/track.abc.html","/ui/gps.def.html"]', "text/javascript", "immutable")
        analyzer = asset(b"<html></html>", "text/html", "immutable")
        status = Mock(status=200, headers={"Cache-Control": "no-store"}, data=b'{"firmware":"v1"}')
        pool = Mock()
        legacy = Mock(status=200, data=b"/settings/general /updatesd")
        ui = [Mock(status=401), *preview]
        pool.request.side_effect = [
            *ui, *ui, Mock(status=401), legacy, *bundle, *analyzer, *analyzer,
            *(Mock(status=401) for _ in range(4)), Mock(status=400), status,
            Mock(status=406), Mock(status=405, headers={"Allow": "GET, HEAD"}),
            Mock(status=404), Mock(status=405, headers={"Allow": "GET"}),
            *(Mock(status=405, headers={"Allow": "GET, POST"}) for _ in range(5)),
            *(Mock(status=code) for code in (413, 400, 415, 413)),
        ]
        auth = {"authorization": "test"}
        check_routes(pool, auth)
        calls = pool.request.call_args_list
        for index, path in [(0, "/"), (4, "/ui/"), (8, "/legacy/")]:
            self.assertEqual(calls[index].args, ("GET", path))
            self.assertNotIn("authorization", calls[index].kwargs["headers"])
        for path in ("selftest/frame", "display/preview?bits=16", "selftest/display"):
            self.assertTrue(any(c.args[1] == "/api/v1/" + path and "authorization" not in c.kwargs["headers"]
                                for c in calls))
        self.assertEqual(calls[3].kwargs["headers"]["If-None-Match"], preview[0].headers["ETag"])
        for path in ("/ui/app.abc.js", "/ui/track.abc.html", "/ui/gps.def.html", "/ui-demo/"):
            self.assertIn(("GET", path), [c.args for c in calls])
        actions = {"/reboot", "/cold", "/upload", "/settings/wifi/delete", "/privacy_delete"}
        self.assertEqual([c.args[0] for c in calls if c.args[1] in actions], ["HEAD"] * 5)
        self.assertEqual(calls[-1].kwargs["headers"]["Content-Length"], "8193")
        self.assertEqual(calls[-1].kwargs["body"], b"x")
        self.assertTrue(parse_args(["port", "--ui-root"]).https_routes)
        other = asset(b"<html>different</html>", "text/html", "no-cache")
        pool.request.side_effect = [*ui, Mock(status=401), *other]
        with self.assertRaisesRegex(ValueError, "same SPA"):
            check_routes(pool, auth)
        preview[1].data = b"unexpected"
        pool.request.side_effect = ui
        with self.assertRaisesRegex(ValueError, "Incorrect HEAD"):
            check_routes(pool, auth)

    def test_response_framing(self):
        page = Mock(status=200, data=b"test", headers={"Content-Length": "4"}, chunked=False)
        details = MagicMock(status=200, chunked=True)
        details.__enter__.return_value = details
        details.read_chunked.return_value = [b'{"HTTP":{"protocol":', b'"HTTPS"}}']
        pool = Mock()
        missing = Mock(status=404, data=b"<html>404</html>")
        pool.request.side_effect = [page, details, missing, page, details, page]
        check_response_framing(pool, {})
        self.assertFalse(pool.request.call_args_list[0].kwargs["decode_content"])
        details.read_chunked.return_value = [b'{"HTTP":']
        with self.assertRaises(json.JSONDecodeError):
            check_response_framing(pool, {})
        page.headers["Content-Length"] = "5"
        with self.assertRaisesRegex(ValueError, "Incorrect Content-Length"):
            check_response_framing(pool, {})

    def test_reuse_requires_one_handshake_and_fresh_auth(self):
        class FakeConnection:
            def connect(self):
                self.sock = Mock()
                self.sock.fileno.return_value = 3
                self.sock.recv.return_value = b""

        class Pool:
            calls = 0
            reconnect = False
            accept_missing = False

            def request(self, method, path, headers):
                self.calls += 1
                if self.calls in (1, 5, 7) or self.reconnect:
                    self.ConnectionCls().connect()
                connection = "close" if self.calls in (4, 6) else "keep-alive"
                return Mock(status=200 if headers or self.accept_missing else 401,
                            headers={"Connection": connection},
                            data=b'{"Internal free":44000}')

        with patch("obs_smoke.urllib3.connection.HTTPSConnection", FakeConnection), \
                patch("sys.stdout", new_callable=io.StringIO):
            headers = {"Authorization": "test"}
            check_reuse(Pool(), headers, lambda: 0.9)
            pool = Pool()
            pool.reconnect = True
            with self.assertRaisesRegex(ValueError, "4 TLS handshakes"):
                check_reuse(pool, headers, lambda: 0.9)
            pool = Pool()
            pool.accept_missing = True
            with self.assertRaisesRegex(ValueError, "Unexpected HTTPS status"):
                check_reuse(pool, headers, lambda: 0.9)
            with self.assertRaisesRegex(ValueError, "Second client"):
                check_reuse(Pool(), headers, lambda: 4)

    @patch("obs_smoke.urllib3.util.connection.create_connection")
    def test_recovery_requires_complete_authenticated_responses(self, connect):
        pool = Mock(host="obs", port=443, conn_kw={"socket_options": []})
        pool.request.return_value = Mock(status=200, data=b'{"Internal free":44000}')
        peer = MagicMock(socket_options=[])
        peer.getresponse.return_value.__enter__.return_value = Mock(status=200)
        headers = {"authorization": "test"}
        failures = []
        check_recovery(pool, headers, lambda: peer, failures)
        self.assertFalse(failures)
        self.assertEqual(pool.request.call_count, 9)
        for call in pool.request.call_args_list:
            self.assertFalse(call.kwargs["retries"])
            self.assertEqual(call.kwargs["headers"], {**headers, "Connection": "close"})
        connect.return_value.close.assert_called_once()
        pool.request.return_value.data = b"<html>"
        with patch("sys.stdout", new_callable=io.StringIO):
            check_recovery(pool, headers, lambda: peer, failures)
        self.assertEqual(len(failures), 9)

    def test_usb_voltage(self):
        for hardware, voltage, warn in [("OBS Classic", "4.78V", False),
                                        ("OBS Classic", "5.4V", True),
                                        ("OBS Classic", "2.9V", True),
                                        ("OBS Pro v2.1", "4.78V", True),
                                        ("OBS Pro v2.1", "4.12V", False)]:
            with self.subTest(hardware=hardware, voltage=voltage), patch("obs_smoke.report") as report:
                check_voltage({"variant": hardware, "Battery (V)": float(voltage[:-1])})
                self.assertEqual(report.called, warn)

    def test_paginated_tracks(self):
        def page(start, count, more):
            return json.dumps({"files": [{"name": f"{i}.obsdata.csv", "dir": False}
                                         for i in range(start, start + count)], "more": more})

        first = page(0, 64, True)
        get = Mock(side_effect=[first, page(64, 1, False)])
        self.assertEqual(len(tracks(get)), 65)
        get.assert_called_with("/api/v1/tracks?path=%2F&offset=64")
        for bad in [page(63, 1, False), page(64, 0, True), '{"files":[],"more":false,"error":"storage"}']:
            with self.assertRaises(ValueError):
                tracks(Mock(side_effect=[first, bad]))

    def test_device_diagnostics(self):
        cert = CertificateCheck("EC")
        cert.observe_boot("ab" * 32)
        gps = iter([1, 5, 6, 9])
        overflows = iter([2, 2, 2, 4])

        def get(path):
            if path == "/api/v1/device?details=1":
                return json.dumps({"hardware": {"SD": "SDHC"}, "connection": {"MAC": "test"},
                                   "httpsCertificate": {"Certificate SHA-256": "ab" * 32,
                                                        "Public key": "EC 256 bits"}})
            if path == "/api/v1/gps?log=0":
                return json.dumps({"Messages": next(gps), "Checksum failures": 0,
                                   "Receive buffer overflows": next(overflows)})
            if path == "/api/v1/settings":
                return b'{"bluetooth":false}'
            self.assertEqual(path, "/api/v1/device")
            return b'{"Internal free":45000,"Battery (V)":4.1,"variant":"OBS Classic"}'

        failures = []
        with patch("sys.stdout", new_callable=io.StringIO) as output:
            self.assertEqual(diagnostics(get, failures, cert), "test")
        self.assertIn("GPS UART overflows 2 -> 2", output.getvalue())
        self.assertNotIn("new GPS UART", output.getvalue())
        with patch("sys.stdout", new_callable=io.StringIO) as output:
            diagnostics(get, failures, cert)
        self.assertIn("2 new GPS UART overflow(s)", output.getvalue())
        self.assertFalse(failures)
        self.assertTrue(bluetooth_disabled(get))
        with self.assertRaises(ValueError):
            bluetooth_disabled(lambda path: b'{"bluetooth":"false"}')

    def test_heap_delta(self):
        rows = [{"listenerHeap": "90000", "tlsHeap": free,
                 "Largest block": "22000", "Internal minimum": "19000"}
                for free in ("50000", "48000")]
        with patch("sys.stdout", new_callable=io.StringIO) as output:
            tls_memory(rows)
        self.assertIn("estimated median cost 41000", output.getvalue())
        rows[1]["Internal minimum"] = "1420"
        with patch("obs_smoke.report") as report, patch("sys.stdout", new_callable=io.StringIO):
            tls_memory(rows)
        report.assert_called_once_with("WARN", "Internal heap low-water mark since boot below 4 KiB (1420 bytes)")
        rows[0]["tlsHeap"] = "0"
        with self.assertRaisesRegex(ValueError, "Missing TLS"):
            tls_memory(rows)

    def test_burst_and_recovery(self):
        self.assertEqual(parse_args(["port"]).https_burst, 2)
        self.assertEqual(parse_args(["port", "--https-burst", "0"]).https_burst, 0)
        main = get_ident()
        overlap = Barrier(2, timeout=3)
        recovered = []

        def get(path):
            self.assertEqual(path, "/api/v1/device")
            if get_ident() == main:
                recovered.append(True)
            elif overlap.wait() == 0:
                raise TimeoutError("queued handshake")
            return b'{"Internal free":44000}'

        failures = []
        with patch("sys.stdout", new_callable=io.StringIO):
            concurrent_https(get, 2, failures)
        self.assertEqual(recovered, [True])
        self.assertEqual(len(failures), 1)
        self.assertIn("queued handshake", failures[0])


class DisplayTests(unittest.TestCase):
    classic = {"variant": "OBS Classic", "panel": "SSD1306 · I²C", "displayBus": "dedicated",
               "displayAck": True, "i2cClock": 400, "i2cTimeout": 50, "i2cError": 0,
               "displayFailures": 0, "displayRecoveries": 0, "displayPending": False,
               "displayFullUs": 35000, "displayFullAgeMs": 0, "displayMaxUs": 37000}

    def test_display_recovery_history(self):
        offline = dict(self.classic, displayAck=False, displayPending=True, i2cError=263, displayFailures=2,
                       displayLastError=263, displayErrorAgeMs=100, displayMaxUs=0)
        del offline["displayFullUs"], offline["displayFullAgeMs"]
        obs_smoke.check_display_values(offline)
        recovered = dict(self.classic, displayAck=False, displayFailures=3, displayRecoveries=1,
                         displayLastError=263, displayErrorAgeMs=42000)
        obs_smoke.check_display_values(recovered)
        for change in (dict(displayPending=0), dict(displayRecoveries=4), dict(displayFullAgeMs=-1),
                       dict(displayLastError=0), dict(displayErrorAgeMs=False), dict(displayFullUs=38000),
                       dict(displayFailures=False), dict(displayBus="shared"), dict(displayBus="spi")):
            with self.subTest(change=change), self.assertRaises(ValueError):
                obs_smoke.check_display_values({**recovered, **change})

    def test_display_preview_and_manual_resend(self):
        pool = Mock()
        headers = {"Cache-Control": "no-store", "Content-Type": "application/octet-stream"}
        live = Mock(status=200, data=b"sensitive".ljust(1024), headers=headers)
        simple = Mock(status=200, data=b"\x01" * 1024, headers=headers)
        detail = Mock(status=200, data=b"\x02" * 1024, headers=headers)
        result = Mock(status=200, data=b'{"transferUs":35000}')
        after = Mock(status=200, data=json.dumps(self.classic))
        pool.request.side_effect = [live, simple, detail, result, after]
        with patch("sys.stdout", new_callable=io.StringIO) as output:
            obs_smoke.check_display(pool, {"authorization": "test"})
        self.assertNotIn("sensitive", output.getvalue())
        self.assertEqual([c.args for c in pool.request.call_args_list], [
            ("GET", "/api/v1/selftest/frame"), ("GET", "/api/v1/display/preview?bits=16"),
            ("GET", "/api/v1/display/preview?bits=528"), ("POST", "/api/v1/selftest/display"),
            ("GET", "/api/v1/selftest")])
        for c in pool.request.call_args_list:
            self.assertEqual(c.kwargs["headers"]["authorization"], "test")
            self.assertFalse(c.kwargs["redirect"])
        for responses, message in (
                ([Mock(status=200, data=b"short")], "Invalid display frame"),
                ([Mock(status=200, data=live.data, headers={})], "Cacheable"),
                ([live, simple, simple], "identical"),
                ([live, simple, detail, Mock(status=503, data=b'{"error":"displayUnavailable"}')], "unavailable"),
                ([live, simple, detail, Mock(status=200, data=b'{"transferUs":true}')], "duration"),
                ([live, simple, detail, Mock(status=200, data=b'{"transferUs":12345}'), after], "missing")):
            pool.request.side_effect = responses
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                obs_smoke.check_display(pool, {})


class CertificateTests(unittest.TestCase):
    def test_legacy_survives_reboot(self):
        args = parse_args(["port", "--expect-cert", "rsa"])
        cert = CertificateCheck(args.expect_cert)
        cert.observe_boot("ab" * 32)
        cert.check_details({"Certificate SHA-256": "ab" * 32, "Public key": "RSA 2048 bits"})
        cert.observe_boot("AB" * 32)

    def test_unexpected_replacement(self):
        cert = CertificateCheck("RSA")
        cert.observe_boot("ab" * 32)
        with self.assertRaisesRegex(ValueError, "Expected RSA"):
            cert.check_details({"Certificate SHA-256": "ab" * 32, "Public key": "EC 256 bits"})
        with self.assertRaisesRegex(ValueError, "differs from USB"):
            cert.check_details({"Certificate SHA-256": "cd" * 32, "Public key": "RSA 2048 bits"})
        with self.assertRaisesRegex(ValueError, "changed between"):
            cert.observe_boot("cd" * 32)


class NotificationTests(unittest.IsolatedAsyncioTestCase):
    def test_reconnect_arguments(self):
        self.assertEqual(parse_args(["port"]).ble_reconnects, 0)
        args = parse_args(["port", "--serial-only", "--ble", "AA:BB:CC:DD:EE:FF", "--ble-reconnects", "2"])
        self.assertEqual(args.ble_reconnects, 2)
        for options in (["-1"], ["1", "--no-ble"], ["1", "--serial-only"]):
            with self.subTest(options=options), patch("sys.stderr"), self.assertRaises(SystemExit):
                parse_args(["port", "--ble-reconnects", *options])

    async def test_default_single_session(self):
        probe = AsyncMock(return_value=({}, 42))
        with patch("obs_smoke.asyncio.sleep") as sleep:
            self.assertEqual(await ble_sessions(probe, 0, True), ({}, 42))
            sleep.assert_not_awaited()
        probe.assert_awaited_once_with(True)

    async def test_reconnect_schedule_and_button(self):
        metadata = {"TrackId": "track", "OffsetLeft": "34", "OffsetRight": "33"}
        probe = AsyncMock(side_effect=[(metadata, None), (metadata.copy(), None), (metadata.copy(), 42)])
        with patch("obs_smoke.asyncio.sleep") as sleep:
            self.assertEqual(await ble_sessions(probe, 2, True), (metadata, 42))
            self.assertEqual(sleep.await_args_list, [call(1), call(65)])
        self.assertEqual(probe.await_args_list, [call(False), call(False), call(True)])

    async def test_reconnect_rejects_changed_metadata(self):
        metadata = {"TrackId": "track", "OffsetLeft": "34", "OffsetRight": "33"}
        for key in metadata:
            probe = AsyncMock(side_effect=[(metadata, None), ({**metadata, key: "changed"}, None)])
            with self.subTest(key=key), patch("obs_smoke.asyncio.sleep"), self.assertRaisesRegex(ValueError, key):
                await ble_sessions(probe, 1, False)

    async def test_stale_first_distance(self):
        packets = asyncio.Queue()
        packets.put_nowait(("distance", struct.pack("<IHH", 999, 30, 42)))
        with self.assertRaisesRegex(ValueError, "stale"):
            await asyncio.wait_for(check_measurements(packets, since=1000), 1)

    async def test_sample_gaps_across_rollover(self):
        packets = asyncio.Queue()
        for timestamp in (0xffffff00, 0xffffff64, 44, 144):
            packets.put_nowait(("heart", bytes([0, 30])))
            packets.put_nowait(("distance", struct.pack("<IHH", timestamp, 30, 42)))
        with patch("sys.stdout", new_callable=io.StringIO) as output:
            await asyncio.wait_for(check_measurements(packets, since=0xfffffeff), 1)
        self.assertIn("mean 133.3 ms, longest gap 200 ms, estimated missing samples 1", output.getvalue())

    async def test_button_ignores_stale_event(self):
        packets = asyncio.Queue()
        packets.put_nowait(("button", bytes(8)))
        loop = asyncio.get_running_loop()
        loop.call_soon(packets.put_nowait, ("distance", bytes(8)))
        loop.call_soon(packets.put_nowait, ("button", struct.pack("<IHH", 123, 10, 65535)))
        self.assertEqual(await wait_for_button(packets, 1), 123)

    async def test_button_timeout(self):
        with self.assertRaisesRegex(ValueError, "No BLE pass event"):
            await wait_for_button(asyncio.Queue(), 0.01)

    async def test_short_button_packet(self):
        packets = asyncio.Queue()
        asyncio.get_running_loop().call_soon(packets.put_nowait, ("button", bytes(7)))
        with self.assertRaisesRegex(ValueError, "Expected 8 BLE button"):
            await wait_for_button(packets, 1)

    def test_button_opt_in(self):
        self.assertFalse(parse_args(["port"]).button)
        self.assertTrue(parse_args(["port", "--button"]).button)

    def test_button_without_ble(self):
        for mode in ("--no-ble", "--serial-only"):
            args = parse_args(["port", "--button", mode])
            self.assertTrue(args.button)
            self.assertFalse(args.ble)
            self.assertEqual(args.csv, mode == "--no-ble")

    def test_usb_press_and_subsequent_write(self):
        port = Mock()
        port.readline.side_effect = [b"Writing 10000 bytes to concrete file done",
                                     b"Skipped get GPS...", b"Pass button released",
                                     b"Writing 400 bytes to concrete file done"]
        written, pending = wait_for_usb_button(port, True)
        port.reset_input_buffer.assert_called_once()
        self.assertEqual((written, pending), (10000, True))
        wait_for_recording(port, written=written, awaiting_write=pending)
        self.assertEqual(port.readline.call_count, 4)

    def test_usb_timeout_requires_csv_or_fails(self):
        with self.assertRaisesRegex(ValueError, "No USB pass"):
            wait_for_usb_button(Mock(), False, timeout=0)
        self.assertEqual(wait_for_usb_button(Mock(), True, timeout=0), (0, False))

    def test_wait_for_write_after_matching_press(self):
        log = io.BytesIO(b"Writing 10000 bytes to concrete file done\n"
                         b"BLE new pass event at 123, left: 10cm, right: 12cm\n"
                         b"Writing 400 bytes to concrete file done\n")
        log.in_waiting = len(log.getvalue())
        wait_for_recording(log, 123)
        self.assertEqual(log.tell(), len(log.getvalue()))

    def test_missing_marker_requires_a_fresh_write(self):
        queued = b"Writing 10000 bytes to concrete file done\n"
        port = Mock(in_waiting=len(queued))
        port.readline.side_effect = [queued, b"Writing 400 bytes to concrete file done\n"]
        with patch("obs_smoke.report") as report:
            wait_for_recording(port, 123)
        self.assertEqual(port.readline.call_count, 2)
        report.assert_called_once()
        self.assertEqual(report.call_args.args[0], "WARN")

    def test_csv_confirmation(self):
        def get(path):
            if path == "/api/v1/tracks?path=%2F&offset=0":
                return b'{"files":[{"name":"test.obsdata.csv","dir":false}],"more":false}'
            self.assertEqual(path, "/sd?path=%2Ftest.obsdata.csv")
            return (b"OBSDataFormat=2&TrackId=test&DataPerMeasurement=3&MaximumMeasurementsPerLine=1&"
                    b"MaximumValidFlightTimeMicroseconds=18560\n"
                    b"Date;Time;Millis;Measurements;Confirmed;Factor;Left;Right;Latitude;Longitude;Tms1;Lus1;Rus1\n"
                    b"24.12.2026;12:00:00;0;1;0;58;100;;;;10;5800;\n"
                    b"24.12.2026;12:00:01;1000;1;0;58;100;;;;10;5800;\n"
                    b"24.12.2026;12:00:02;2000;1;" + confirmed + b";58;100;;;;10;5800;\n")

        confirmed = b"0"
        with self.assertRaisesRegex(ValueError, "No confirmed pass"):
            check_recording(get, set(), None, button=True)
        confirmed = b"1"
        check_recording(get, set(), None, button=True)

    def test_csv_plausibility(self):
        fields = dict(OBSDataFormat="2", DataPerMeasurement="3", MaximumMeasurementsPerLine="2",
                      MaximumValidFlightTimeMicroseconds="34800", HardwareType="OBSPro")
        row = dict(Date="24.12.2026", Time="12:00:00", Millis="1000", Measurements="2",
                   Confirmed="1", Factor="58", Left="", Right="120", Latitude="", Longitude="",
                   Tms1="5", Lus1="", Rus1="6960", Tms2="60", Lus2="65535", Rus2="34900")
        # A second confirmation may repeat the dataset, including its timestamp.
        check_csv_measurements(fields, [row, dict(row, Confirmed="2")])
        for change in (dict(Measurements="3"), dict(Measurements="1"), dict(Tms2="4"),
                       dict(Rus2=""), dict(Right="601"), dict(Latitude="91", Longitude="1"),
                       dict(Confirmed="3"), dict(Millis="900"), dict(Time="12:00:03")):
            with self.subTest(change=change), self.assertRaises(ValueError):
                check_csv_measurements(fields, [row, {**row, **change}])

    async def test_complete_windows(self):
        packets = asyncio.Queue()
        # First window started before subscription. Include millis rollover.
        timestamp = 0xffffff00
        for minimum, samples in [(7, [88]), (15, [30, 15, 20]), (300, [310, 300]), (999, [65535] * 5)]:
            for index, left in enumerate(samples):
                if index == len(samples) - 1:
                    packet = struct.pack("<BH", 1, minimum) if minimum > 255 else bytes([0, minimum])
                    packets.put_nowait(("heart", packet))
                packets.put_nowait(("distance", struct.pack("<IHH", timestamp, left, 42)))
                timestamp = (timestamp + 100) % (1 << 32)
        await asyncio.wait_for(check_measurements(packets), 1)

    async def test_wrong_side(self):
        packets = asyncio.Queue()
        for timestamp in (1, 101):
            packets.put_nowait(("heart", bytes([0, 42])))
            packets.put_nowait(("distance", struct.pack("<IHH", timestamp, 30, 42)))
        with self.assertRaisesRegex(ValueError, "left minimum"):
            await asyncio.wait_for(check_measurements(packets), 1)

    async def test_truncated_16_bit_value(self):
        packets = asyncio.Queue()
        packets.put_nowait(("heart", bytes([1, 30])))
        with self.assertRaisesRegex(ValueError, "flags or length"):
            await asyncio.wait_for(check_measurements(packets), 1)


if __name__ == "__main__":
    unittest.main()
