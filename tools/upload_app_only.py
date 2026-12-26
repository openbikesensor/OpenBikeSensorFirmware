#!/usr/bin/env python3
"""Write an OBS application into ota_0 after verifying the installed layout."""

import argparse
import hashlib
import os
from pathlib import Path
import struct
import sys
import tempfile
import zlib

import esptool
from esptool.bin_image import LoadFirmwareImage
from esptool.targets import ESP32ROM
from serial import SerialException

from check_obs_partitions import APP_SIZE, BOOTLOADER_OFFSET, TABLE_OFFSET


FLASH_SIZE = 0x400000
OTADATA_OFFSET = 0xE000
SECTOR_SIZE = 0x1000
APP_OFFSET = 0x10000
APP_END = APP_OFFSET + APP_SIZE
TABLE_SIZE = 3072
# Exact partition image shipped with OBS, including the partition table's MD5.
TABLE_SHA256 = "de21d7594719a129d527a16d37e4747f63d48b24590e265a6c4f1d758b243ac9"
# Arduino ESP32 2.0.17 DIO/40 MHz bootloader verified against the Pro backup.
PRO_BOOTLOADER_SHA256 = "3d234a7471f67b013686dabd4dee7c1fa915c9928463616a94bc9297acf1abf8"


# Same Arduino ESP32 2.0.17 Pro ELF built with --dont-append-digest.
PRO_NO_DIGEST_BOOTLOADER_SHA256 = "ab38d52a092f752e7c2cdf42fefe8f8c086847e9f1379cea75aaaa652230d9ec"
# Espressif32 9.0.0 OBS bootloader and complete stock boot_app0.bin.
# Both boards booted ota_0 with this exact pair, including the unused zero record.
OBS9_BOOTLOADER_SHA256 = "5ec0756f2ef2b3c921799e02d9df74613eb7a3ae37b4c7f668c13390e41433c1"
STOCK_OTADATA_SHA256 = "f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0"


def check_boot_selection(otadata, *, allow_undefined_zero=False):
    selections = []
    for offset in (0, SECTOR_SIZE):
        record = otadata[offset:offset + 32]
        if record == b"\xff" * 32:
            continue
        sequence, state, crc = struct.unpack("<I20xII", record)
        if sequence == 0xFFFFFFFF or crc != zlib.crc32(record[:4], 0xFFFFFFFF):
            raise ValueError("OTA metadata has an invalid sequence or CRC")
        if sequence == 0 and not (allow_undefined_zero and state == 0xFFFFFFFF):
            raise ValueError("OTA metadata has an invalid sequence or CRC")
        if state not in (3, 4):  # Invalid and aborted entries are not bootable.
            selections.append((sequence, state))
    if not selections or len({seq for seq, _ in selections}) != len(selections):
        raise ValueError("Cannot determine a unique boot slot from OTA metadata")
    sequence, state = max(selections)
    # The bootloader can rank zero below another valid sequence. A winning
    # zero is never accepted: unsigned subtraction would select ota_1.
    if sequence == 0 or (sequence - 1) % 2 != 0 or state not in (2, 0xFFFFFFFF):
        raise ValueError(f"Expected a stable ota_0 selection, got sequence {sequence}, state {state:#x}")
    return sequence


def check_image(data, *, application, exact=True):
    image = LoadFirmwareImage("esp32", data)
    if image.chip_id != ESP32ROM.IMAGE_CHIP_ID or image.checksum != image.calculate_checksum():
        raise ValueError("Expected an ESP32 image with a valid checksum")
    if image.append_digest and image.stored_digest != image.calc_digest:
        raise ValueError("Image SHA-256 digest mismatch")
    if application:
        if data[32:36] != struct.pack("<I", 0xABCD5432) or not image.append_digest:
            raise ValueError("Expected a complete ESP32 application image")
        if exact and len(data) != image.data_length + 32:
            raise ValueError("Unexpected data after the application image")
    return image


def upload(args):
    firmware = args.app.read_bytes()
    partitions = args.partitions.read_bytes()
    bootloader = args.bootloader.read_bytes()
    if not 0 < len(firmware) <= APP_SIZE or not 0 < len(bootloader) <= TABLE_OFFSET - BOOTLOADER_OFFSET:
        raise ValueError("Application or bootloader exceeds the released partition layout")
    candidate = check_image(firmware, application=True)
    check_image(bootloader, application=False)
    if len(partitions) != TABLE_SIZE or hashlib.sha256(partitions).hexdigest() != TABLE_SHA256:
        raise ValueError("Build partition image differs from the released OBS layout")

    with esptool.detect_chip(port=args.port) as rom:
        if not isinstance(rom, ESP32ROM):
            raise ValueError("Expected an ESP32")
        if rom.get_secure_boot_enabled() or rom.get_flash_encryption_enabled():
            raise ValueError("Application-only uploads require unsecured, unencrypted flash")
        revision = rom.get_chip_revision()
        minimum = candidate.min_rev_full or candidate.min_rev * 100
        if revision < minimum or (candidate.max_rev_full and revision > candidate.max_rev_full):
            raise ValueError(f"Candidate does not support ESP32 revision {revision // 100}.{revision % 100}")

        esp = esptool.run_stub(rom)
        esptool.attach_flash(esp)
        if esptool.detect_flash_size(esp) != "4MB":
            raise ValueError("Expected 4 MiB of flash")
        esp.change_baud(460800)

        backup_dir = Path(tempfile.mkdtemp(prefix="obs-app-only-", dir=os.environ.get("OBS_APP_ONLY_BACKUP_DIR")))
        backup = backup_dir / "before.bin"
        print(f"Private flash backup directory: {backup_dir}", flush=True)
        before = esptool.read_flash(esp, 0, FLASH_SIZE, no_progress=True)
        if len(before) != FLASH_SIZE:
            raise ValueError("Incomplete flash backup")
        with backup.open("wb") as file:
            file.write(before)
            file.flush()
            os.fsync(file.fileno())
        esptool.verify_flash(esp, [(0, str(backup))])

        if before[TABLE_OFFSET:TABLE_OFFSET + TABLE_SIZE] != partitions:
            raise ValueError("Installed partition table differs from the released OBS layout")
        if before[BOOTLOADER_OFFSET:BOOTLOADER_OFFSET + len(bootloader)] != bootloader:
            raise ValueError("Installed bootloader differs from the supplied known OBS bootloader")
        otadata = before[OTADATA_OFFSET:APP_OFFSET]
        digest = hashlib.sha256(bootloader).hexdigest()
        stock_pair = (digest in (OBS9_BOOTLOADER_SHA256, PRO_NO_DIGEST_BOOTLOADER_SHA256) and
                      hashlib.sha256(otadata).hexdigest() == STOCK_OTADATA_SHA256)
        sequence = check_boot_selection(
            otadata, allow_undefined_zero=digest == PRO_BOOTLOADER_SHA256 or stock_pair,
        )
        original_app = before[APP_OFFSET:APP_END]
        check_image(original_app, application=True, exact=False)
        (backup_dir / "original-app.bin").write_bytes(original_app)
        print(f"Verified OBS layout, bootloader and ota_0 selection (sequence {sequence})", flush=True)

        if original_app.startswith(firmware):
            print("This application is already installed. No flash write needed.")
        else:
            esptool.write_flash(esp, [(APP_OFFSET, firmware)])
            esptool.verify_flash(esp, [(APP_OFFSET, firmware)])
            prefix = esptool.read_flash(esp, 0, APP_OFFSET, no_progress=True)
            suffix = esptool.read_flash(esp, APP_END, FLASH_SIZE - APP_END, no_progress=True)
            if prefix != before[:APP_OFFSET] or suffix != before[APP_END:]:
                raise ValueError("Flash outside ota_0 changed. Inspect the backup before resetting.")
            print(f"Verified {FLASH_SIZE - APP_SIZE:,} bytes outside ota_0 are identical to the backup.")
        esptool.reset_chip(esp)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--bootloader", type=Path, required=True)
    parser.add_argument("--partitions", type=Path, required=True)
    args = parser.parse_args()
    if esptool.__version__ != "5.3.0":
        parser.error("Use esptool 5.3.0 via OBS_APP_ONLY_PYTHON")
    try:
        upload(args)
    except (esptool.FatalError, SerialException, OSError, ValueError, struct.error) as error:
        sys.exit(f"Application-only upload failed: {error}")


if __name__ == "__main__":
    main()
