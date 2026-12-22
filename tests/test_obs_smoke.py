"""Check OBS and Heart Rate notification pairing without Bluetooth hardware."""
import asyncio
import io
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from obs_smoke import check_measurements, check_recording, parse_args, wait_for_button, wait_for_recording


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

    def test_wait_for_write_after_matching_press(self):
        log = io.BytesIO(b"Writing 10000 bytes to concrete file done\n"
                         b"BLE new pass event at 123, left: 10cm, right: 12cm\n"
                         b"Writing 400 bytes to concrete file done\n")
        wait_for_recording(log, 123)
        self.assertEqual(log.tell(), len(log.getvalue()))

    def test_csv_confirmation(self):
        def get(path):
            if path == "/sd":
                return b'directory-listing<a href="/sd?path=/test.obsdata.csv"></ul>'
            return (b"TrackId=test&\nMillis;Measurements;Confirmed\n0;1;0\n1000;1;0\n2000;1;" + confirmed)

        confirmed = b"0\n"
        with self.assertRaisesRegex(ValueError, "No confirmed pass"):
            check_recording(get, set(), None, 123)
        confirmed = b"1\n"
        check_recording(get, set(), None, 123)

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
