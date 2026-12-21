#!/usr/bin/env python3
"""Verify the flash payloads in the OpenBikeSensor release ZIPs."""

import argparse
import re
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from check_obs_partitions import BOOTLOADER_OFFSET, TABLE_OFFSET


def read_payloads(path, expected):
    with ZipFile(path) as archive:
        binaries = [name for name in archive.namelist() if name.lower().endswith(".bin")]
        if sorted(binaries) != sorted(expected):
            raise SystemExit(f"{path}: expected binary entries {expected}, found {binaries}")
        return {name: archive.read(name) for name in expected}


def check_esp32_image(esptool, path, *, application=False):
    info = subprocess.check_output(
        [str(esptool), "--chip", "esp32", "image_info", "--version", "2", str(path)],
        text=True,
    )
    # Preserve the minimum revision advertised by the 7.1.3 release build.
    expected_lines = {
        "Flash size: 4MB",
        "Minimal chip revision: v0.0, (legacy min_rev = 0)",
    }
    lines = set(info.splitlines())
    esp32_chip_ids = {"Chip ID: 0", "Chip ID: 0 (ESP32)"}
    if not (expected_lines <= lines and esp32_chip_ids & lines):
        raise SystemExit(f"{path.name}: expected ESP32, 4 MB flash and minimum revision v0.0\n{info}")
    if not re.search(r"^Checksum: 0x[0-9a-f]+ \(valid\)$", info, re.MULTILINE):
        raise SystemExit(f"{path.name}: invalid ESP32 image checksum\n{info}")
    has_digest = any(line.startswith("Validation hash:") for line in lines)
    if (application or has_digest) and not re.search(
        r"^Validation hash: [0-9a-f]{64} \(valid\)$", info, re.MULTILINE
    ):
        raise SystemExit(f"{path.name}: invalid or missing ESP32 image digest\n{info}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("esptool", type=Path, help="esptool 4 executable used for packaging")
    parser.add_argument("build_dir", type=Path, help="directory with the verified build images")
    parser.add_argument("initial_flash_zip", type=Path)
    parser.add_argument("update_zip", type=Path)
    args = parser.parse_args()

    bootloader_name = "0x01000.bin"
    partitions_name = "0x08000.bin"
    ota_data_name = "0x0e000.bin"
    app_name = "0x10000.bin"
    initial = read_payloads(
        args.initial_flash_zip, (bootloader_name, partitions_name, ota_data_name, app_name)
    )
    update = read_payloads(args.update_zip, ("firmware.bin",))
    if initial[app_name] != update["firmware.bin"]:
        raise SystemExit("Initial-flash and update ZIPs contain different applications")
    if update["firmware.bin"] != (args.build_dir / "firmware.bin").read_bytes():
        raise SystemExit("Packaged application differs from the production build")
    if initial[partitions_name] != (args.build_dir / "partitions.bin").read_bytes():
        raise SystemExit("Packaged partition table differs from the production build")
    if not 0 < len(initial[bootloader_name]) <= TABLE_OFFSET - BOOTLOADER_OFFSET:
        raise SystemExit("Packaged bootloader does not fit before the partition table")
    if len(initial[ota_data_name]) != 0x2000:
        raise SystemExit("Packaged OTA data must fill the 8 KiB OTA data partition")

    with TemporaryDirectory() as directory:
        bootloader = Path(directory) / bootloader_name
        bootloader.write_bytes(initial[bootloader_name])
        check_esp32_image(args.esptool, bootloader)
        check_esp32_image(args.esptool, args.build_dir / "firmware.bin", application=True)

    print(f"Verified flash payloads in {args.initial_flash_zip.name} and {args.update_zip.name}")


if __name__ == "__main__":
    main()
