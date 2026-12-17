#!/usr/bin/env python3
"""Verify OBS flash artifacts with Espressif's partition table decoder."""

import argparse
import csv
import difflib
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


REPO = Path(__file__).resolve().parents[1]
PARTITION_CSV = REPO / "src/sd-partition-table.csv"
BOOTLOADER_OFFSET = 0x1000
TABLE_OFFSET = 0x8000
TABLE_SECTOR_SIZE = 0x1000
APP_OFFSET = 0x10000
APP_SIZE = 0x380000


def check_image(image, capacity):
    size = image.stat().st_size
    if not 0 < size <= capacity:
        raise ValueError(f"{image}: {size} bytes, expected 1–{capacity}")
    print(f"{image}: {size}/{capacity} bytes")


def check_sdkconfig(path):
    config = dict(line.split("=", 1) for line in path.read_text().splitlines()
                  if line.startswith("CONFIG_") and "=" in line)
    expected = {
        "CONFIG_PARTITION_TABLE_CUSTOM": "y",
        "CONFIG_PARTITION_TABLE_FILENAME": '"../../src/sd-partition-table.csv"',
        "CONFIG_PARTITION_TABLE_OFFSET": hex(TABLE_OFFSET),
        "CONFIG_ESPTOOLPY_FLASHSIZE": '"4MB"',
    }
    for key, value in expected.items():
        if config.get(key) != value:
            raise ValueError(f"{path}: expected {key}={value}, got {config.get(key)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("generator", type=Path, help="Espressif gen_esp32part.py")
    parser.add_argument("table", type=Path)
    parser.add_argument("bootloader", type=Path)
    parser.add_argument("app", type=Path)
    parser.add_argument("--sdkconfig", type=Path)
    parser.add_argument("--factory-csv", type=Path, help="also test rejection of the factory layout")
    args = parser.parse_args()
    generator = [sys.executable, str(args.generator), "-q", "--offset", hex(TABLE_OFFSET),
                 "--flash-size", "4MB"]

    def decode(table):
        check_image(table, TABLE_SECTOR_SIZE)
        return subprocess.check_output([*generator, str(table), "-"], text=True)

    with TemporaryDirectory() as directory:
        reference = Path(directory) / "obs.bin"
        subprocess.run([*generator, str(PARTITION_CSV), str(reference)], check=True)
        expected = decode(reference)
        rows = csv.reader((line for line in PARTITION_CSV.read_text().splitlines()
                           if not line.startswith("#")),
                          skipinitialspace=True)
        rows = ([field.strip() for field in row] for row in rows)
        app = next((row for row in rows if row[:3] == ["app", "app", "ota_0"]), None)
        if app is None or int(app[3], 0) != APP_OFFSET or int(app[4], 0) != APP_SIZE:
            raise ValueError("Production CSV must reserve app/ota_0 at 0x10000 with size 0x380000")

        def verify(table):
            actual = decode(table)
            if actual != expected or table.read_bytes() != reference.read_bytes():
                diff = "\n".join(difflib.unified_diff(expected.splitlines(), actual.splitlines(),
                                                      fromfile=str(PARTITION_CSV), tofile=str(table),
                                                      lineterm=""))
                raise ValueError(f"{table}: differs from the OBS partition table\n{diff}".rstrip())

        verify(args.table)
        print(expected, end="")
        check_image(args.bootloader, TABLE_OFFSET - BOOTLOADER_OFFSET)
        check_image(args.app, APP_SIZE)
        if args.sdkconfig:
            check_sdkconfig(args.sdkconfig)
        if args.factory_csv:
            factory = Path(directory) / "factory.bin"
            subprocess.run([*generator, str(args.factory_csv), str(factory)], check=True)
            try:
                verify(factory)
            except ValueError as error:
                print(f"Factory layout rejected: {error}")
            else:
                raise ValueError("Factory layout unexpectedly accepted")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
