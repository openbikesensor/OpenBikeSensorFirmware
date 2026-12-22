"""Check OBS and Heart Rate notification pairing without Bluetooth hardware."""
import asyncio
import io
from pathlib import Path
from unittest.mock import Mock, patch
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from obs_smoke import (CertificateCheck, check_measurements, check_recording, parse_args, wait_for_button,
                       wait_for_recording, wait_for_usb_button)


class CertificateTests(unittest.TestCase):
    def test_legacy_survives_reboot(self):
        args = parse_args(["port", "--expect-cert", "rsa"])
        cert = CertificateCheck(args.expect_cert)
        cert.observe_boot("ab" * 32)
        cert.check_about({"Certificate SHA-256": "ab" * 32, "Public key": "RSA 2048 bits"})
        cert.observe_boot("AB" * 32)

    def test_unexpected_replacement(self):
        cert = CertificateCheck("RSA")
        cert.observe_boot("ab" * 32)
        with self.assertRaisesRegex(ValueError, "Expected RSA"):
            cert.check_about({"Certificate SHA-256": "ab" * 32, "Public key": "EC 256 bits"})
        with self.assertRaisesRegex(ValueError, "differs from USB"):
            cert.check_about({"Certificate SHA-256": "cd" * 32, "Public key": "RSA 2048 bits"})
        with self.assertRaisesRegex(ValueError, "changed between"):
            cert.observe_boot("cd" * 32)


class NotificationTests(unittest.IsolatedAsyncioTestCase):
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
            if path == "/sd":
                return b'directory-listing<a href="/sd?path=/test.obsdata.csv"></ul>'
            return (b"TrackId=test&\nMillis;Measurements;Confirmed\n0;1;0\n1000;1;0\n2000;1;" + confirmed)

        confirmed = b"0\n"
        with self.assertRaisesRegex(ValueError, "No confirmed pass"):
            check_recording(get, set(), None, button=True)
        confirmed = b"1\n"
        check_recording(get, set(), None, button=True)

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
