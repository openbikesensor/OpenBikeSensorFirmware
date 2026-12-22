"""Check OBS and Heart Rate notification pairing without Bluetooth hardware."""
import asyncio
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from obs_smoke import check_measurements


class NotificationTests(unittest.IsolatedAsyncioTestCase):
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
