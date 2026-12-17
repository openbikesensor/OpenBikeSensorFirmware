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
APP_SIZE = 0x380000


# Released OBS flash layout. The production CSV remains the build input.
RELEASED_LAYOUT = (
    "nvs,data,nvs,0x9000,20K,",
    "otadata,data,ota,0xe000,8K,",
    "app,app,ota_0,0x10000,3584K,",
    "flashApp,app,ota_1,0x390000,256K,",
    "spiffs,data,spiffs,0x3d0000,192K,",
)


def check_released_layout(decoded, source):
    rows = tuple(",".join(field.strip() for field in row) for row in csv.reader(
        line for line in decoded.splitlines() if line.strip() and not line.startswith("#")
    ))
    if rows != RELEASED_LAYOUT:
        diff = "\n".join(difflib.unified_diff(
            RELEASED_LAYOUT, rows, fromfile="released OBS layout", tofile=str(source),
            lineterm="",
        ))
        raise ValueError(f"{source}: differs from the released OBS layout\n{diff}")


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
    parser.add_argument("--negative-tests", action="store_true",
                        help="also test modified layouts and oversized images")
    args = parser.parse_args()
    generator = [sys.executable, str(args.generator), "-q", "--offset", hex(TABLE_OFFSET),
                 "--flash-size", "4MB"]

    def decode(table):
        check_image(table, TABLE_SECTOR_SIZE)
        return subprocess.check_output([*generator, str(table), "-"], text=True)

    def verify(csv_path, table, bootloader, app, directory):
        reference = directory / "reference.bin"
        subprocess.run([*generator, str(csv_path), str(reference)], check=True)
        expected = decode(reference)
        actual = decode(table)
        if actual != expected or table.read_bytes() != reference.read_bytes():
            diff = "\n".join(difflib.unified_diff(expected.splitlines(), actual.splitlines(),
                                                  fromfile=str(csv_path), tofile=str(table),
                                                  lineterm=""))
            raise ValueError(f"{table}: differs from the OBS partition table\n{diff}".rstrip())
        check_released_layout(actual, table)
        check_image(bootloader, TABLE_OFFSET - BOOTLOADER_OFFSET)
        check_image(app, APP_SIZE)
        return actual

    def expect_rejection(name, reason, *inputs):
        try:
            verify(*inputs)
        except ValueError as error:
            if reason not in str(error):
                raise
            print(f"{name} rejected: {str(error).splitlines()[0]}")
        else:
            raise ValueError(f"{name} unexpectedly accepted")

    with TemporaryDirectory() as directory:
        directory = Path(directory)
        print(verify(PARTITION_CSV, args.table, args.bootloader, args.app, directory), end="")
        if args.sdkconfig:
            check_sdkconfig(args.sdkconfig)
        if args.factory_csv:
            factory = directory / "factory.bin"
            subprocess.run([*generator, str(args.factory_csv), str(factory)], check=True)
            expect_rejection("Factory layout", "differs from the OBS partition table",
                             PARTITION_CSV, factory, args.bootloader, args.app, directory)
        if args.negative_tests:
            modified_csv = directory / "modified.csv"
            modified_table = directory / "modified.bin"
            for name, changes in (
                ("Missing flashApp", {"flashApp": ""}),
                ("Moved NVS", {"nvs": "nvs,data,nvs,0xa000,16K,"}),
                ("Moved OTA metadata", {
                    "nvs": "nvs,data,nvs,0x9000,16K,",
                    "otadata": "otadata,data,ota,0xd000,8K,",
                }),
                ("Resized SPIFFS", {"spiffs": "spiffs,data,spiffs,0x3d0000,128K,"}),
                ("Encrypted NVS", {"nvs": "nvs,data,nvs,0x9000,20K,encrypted"}),
            ):
                rows = [changes.get(row.split(",", 1)[0], row) for row in RELEASED_LAYOUT]
                modified_csv.write_text("\n".join(rows) + "\n")
                subprocess.run([*generator, str(modified_csv), str(modified_table)], check=True)
                expect_rejection(name, "differs from the released OBS layout", modified_csv,
                                 modified_table, args.bootloader, args.app, directory)

            oversized = directory / "oversized.bin"
            with oversized.open("wb") as file:
                file.truncate(TABLE_OFFSET - BOOTLOADER_OFFSET + 1)
            expect_rejection("Oversized bootloader", f"expected 1–{TABLE_OFFSET - BOOTLOADER_OFFSET}",
                             PARTITION_CSV, args.table, oversized, args.app, directory)
            with oversized.open("wb") as file:
                file.truncate(APP_SIZE + 1)
            expect_rejection("Oversized app", f"expected 1–{APP_SIZE}",
                             PARTITION_CSV, args.table, args.bootloader, oversized, directory)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
