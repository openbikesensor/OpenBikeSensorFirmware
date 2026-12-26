#!/usr/bin/env python3
"""Exercise the application-only uploader with real images and simulated flash."""

import argparse
import hashlib
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import Mock, call, patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import upload_app_only as uploader


def ota_record(sequence, state=2, *, valid_crc=True):
    crc = zlib.crc32(struct.pack("<I", sequence), 0xFFFFFFFF)
    return struct.pack("<I20xII", sequence, state, crc if valid_crc else crc ^ 1)


# Sequence, state and CRC from the Pro preflight. The unused label is zeroed.
PRO_OTA_RECORDS = (
    struct.pack("<I20xII", 1, 0xFFFFFFFF, 0x4743989A),
    struct.pack("<I20xII", 0, 0xFFFFFFFF, 0xFFFFFFFF),
)


class ApplicationOnlyUploadTests(unittest.TestCase):
    def setUp(self):
        directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.args = argparse.Namespace(
            port="simulated-flash",
            app=images.firmware / "firmware.bin",
            bootloader=images.installed / "bootloader.bin",
            partitions=directory / "partitions.bin",
        )
        self.table = (images.firmware / "partitions.bin").read_bytes()
        self.args.partitions.write_bytes(self.table)
        self.original = (images.installed / "firmware.bin").read_bytes()
        self.candidate = self.args.app.read_bytes()
        self.assertNotEqual(self.original, self.candidate)
        # Designate one of the real ESP32 images as the known Pro bootloader
        # in simulated flash, while exercising the uploader's digest check.
        self.known_bootloader = images.firmware / "bootloader.bin"
        digest = hashlib.sha256(self.known_bootloader.read_bytes()).hexdigest()
        self.assertNotEqual(digest, hashlib.sha256(self.args.bootloader.read_bytes()).hexdigest())
        self.enterContext(patch.object(uploader, "PRO_BOOTLOADER_SHA256", digest))
        self.enterContext(patch.dict("os.environ", {"OBS_APP_ONLY_BACKUP_DIR": str(directory)}))

        self.rom = Mock(spec=uploader.ESP32ROM)
        self.rom.get_secure_boot_enabled.return_value = False
        self.rom.get_flash_encryption_enabled.return_value = False
        self.rom.get_chip_revision.return_value = 100
        self.stub = Mock()
        self.transport = self.enterContext(patch.object(uploader, "esptool"))
        self.transport.detect_chip.return_value.__enter__.return_value = self.rom
        self.transport.run_stub.return_value = self.stub
        self.transport.detect_flash_size.return_value = "4MB"

    def simulate_flash(self, *, table=None, records=None):
        before = bytearray(b"\xff" * uploader.FLASH_SIZE)
        bootloader = self.args.bootloader.read_bytes()
        table = self.table if table is None else table
        if records is None:
            records = (ota_record(11),)
        for offset, data in (
            (uploader.BOOTLOADER_OFFSET, bootloader),
            (uploader.TABLE_OFFSET, table),
            (uploader.APP_OFFSET, self.original),
        ):
            before[offset:offset + len(data)] = data
        for index, record in enumerate(records):
            offset = uploader.OTADATA_OFFSET + index * uploader.SECTOR_SIZE
            before[offset:offset + len(record)] = record
        self.before = bytes(before)
        self.prefix = self.before[:uploader.APP_OFFSET]
        self.suffix = self.before[uploader.APP_END:]
        self.transport.read_flash.side_effect = [self.before, self.prefix, self.suffix]

    def assert_rejected(self, reason):
        with self.assertRaisesRegex(ValueError, reason):
            uploader.upload(self.args)
        self.transport.write_flash.assert_not_called()
        self.transport.reset_chip.assert_not_called()

    def test_changed_build_table(self):
        self.args.partitions.write_bytes(bytes(len(self.table)))
        self.assert_rejected("Build partition image differs")
        self.transport.detect_chip.assert_not_called()

    def test_changed_installed_table(self):
        self.simulate_flash(table=bytes(len(self.table)))
        self.assert_rejected("Installed partition table differs")

    def test_invalid_ota_crc(self):
        self.simulate_flash(records=(ota_record(11, valid_crc=False),))
        self.assert_rejected("invalid sequence or CRC")

    def test_ota_1(self):
        self.simulate_flash(records=(ota_record(11), ota_record(12)))
        self.assert_rejected("Expected a stable ota_0 selection")

    def test_obs9_stock_metadata(self):
        self.check_stock_metadata("OBS9_BOOTLOADER_SHA256")

    def test_pro_no_digest_stock_metadata(self):
        self.check_stock_metadata("PRO_NO_DIGEST_BOOTLOADER_SHA256")

    def check_stock_metadata(self, bootloader):
        # Stock records have erased labels, unlike the zero-filled simulator labels.
        records = tuple(r[:4] + b"\xff" * 20 + r[24:] for r in PRO_OTA_RECORDS)
        self.simulate_flash(records=records)
        self.assert_rejected("invalid sequence or CRC")
        digest = hashlib.sha256(self.args.bootloader.read_bytes()).hexdigest()
        with patch.object(uploader, bootloader, digest):
            self.simulate_flash(records=PRO_OTA_RECORDS)
            self.assert_rejected("invalid sequence or CRC")
            self.simulate_flash(records=records)
            uploader.upload(self.args)
            self.transport.write_flash.assert_called_once_with(
                self.stub, [(uploader.APP_OFFSET, self.candidate)]
            )

    def test_pro_preflight_accepts_older_zero_for_known_bootloader(self):
        self.args.bootloader = self.known_bootloader
        self.simulate_flash(records=PRO_OTA_RECORDS)
        uploader.upload(self.args)
        self.transport.write_flash.assert_called_once_with(
            self.stub, [(uploader.APP_OFFSET, self.candidate)]
        )
        self.transport.reset_chip.assert_called_once_with(self.stub)

    def test_pro_preflight_rejects_zero_for_other_bootloader(self):
        self.simulate_flash(records=PRO_OTA_RECORDS)
        self.assert_rejected("invalid sequence or CRC")

    def test_pro_preflight_rejects_zero_as_the_only_valid_sequence(self):
        self.args.bootloader = self.known_bootloader
        self.simulate_flash(records=(PRO_OTA_RECORDS[1], ota_record(1, state=3)))
        self.assert_rejected("Expected a stable ota_0 selection")

    def test_pro_preflight_rejects_zero_with_corrupt_crc(self):
        self.args.bootloader = self.known_bootloader
        self.simulate_flash(records=(PRO_OTA_RECORDS[0], ota_record(0, 0xFFFFFFFF, valid_crc=False)))
        self.assert_rejected("invalid sequence or CRC")

    def test_pro_preflight_rejects_zero_with_unverified_state(self):
        self.args.bootloader = self.known_bootloader
        self.simulate_flash(records=(PRO_OTA_RECORDS[0], ota_record(0, state=2)))
        self.assert_rejected("invalid sequence or CRC")

    def test_equal_ota_sequences_are_ambiguous(self):
        self.simulate_flash(records=(ota_record(11), ota_record(11, state=0)))
        self.assert_rejected("Cannot determine a unique boot slot")

    def test_valid_upload_checks_protected_regions_before_reset(self):
        self.simulate_flash(records=(ota_record(10), ota_record(11)))
        uploader.upload(self.args)
        payload = [(uploader.APP_OFFSET, self.candidate)]
        backup = Path(self.transport.verify_flash.call_args_list[0].args[1][0][1])
        self.assertEqual(backup.read_bytes(), self.before)
        self.assertEqual((backup.parent / "original-app.bin").read_bytes(),
                         self.before[uploader.APP_OFFSET:uploader.APP_END])
        self.transport.write_flash.assert_called_once_with(self.stub, payload)
        self.assertEqual(self.transport.mock_calls[-6:], [
            call.write_flash(self.stub, payload),
            call.verify_flash(self.stub, payload),
            call.read_flash(self.stub, 0, uploader.APP_OFFSET, no_progress=True),
            call.read_flash(self.stub, uploader.APP_END, len(self.suffix), no_progress=True),
            call.reset_chip(self.stub),
            call.detect_chip().__exit__(None, None, None),
        ])

    def test_changed_protected_region_prevents_reset(self):
        self.simulate_flash()
        self.transport.read_flash.side_effect = [self.before, self.prefix, bytes(len(self.suffix))]
        with self.assertRaisesRegex(ValueError, "Flash outside ota_0 changed"):
            uploader.upload(self.args)
        self.transport.write_flash.assert_called_once()
        self.transport.reset_chip.assert_not_called()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path, help="directory with the Arduino probe artifacts")
    parser.add_argument("installed", type=Path, help="directory with the ESP-IDF probe artifacts")
    images = parser.parse_args()
    unittest.main(argv=[sys.argv[0]])
