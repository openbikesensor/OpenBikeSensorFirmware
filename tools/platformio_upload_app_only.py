"""Register the OBS application-only upload in PlatformIO."""

import os
from pathlib import Path
import subprocess

from SCons.Script import COMMAND_LINE_TARGETS

Import("env")

if "upload-app-only" in COMMAND_LINE_TARGETS and COMMAND_LINE_TARGETS != ["upload-app-only"]:
    raise ValueError("Run upload-app-only as the sole PlatformIO target.")

script = next(Path(item).with_name("upload_app_only.py") for item in env.GetExtraScripts("post")
              if Path(item).name == "platformio_upload_app_only.py")
firmware = env.subst("$BUILD_DIR/${PROGNAME}.bin")
partitions = env.subst("$BUILD_DIR/partitions.bin")


def upload_app_only(target, source, env):
    port = env.subst("$UPLOAD_PORT")
    bootloader = os.environ.get("OBS_APP_ONLY_BOOTLOADER")
    if not port or not bootloader:
        print("Supply --upload-port and OBS_APP_ONLY_BOOTLOADER (the known installed bootloader).")
        return 1
    python = os.environ.get("OBS_APP_ONLY_PYTHON", env.subst("$PYTHONEXE"))
    return subprocess.call([
        python, str(script), "--port", port, "--bootloader", bootloader,
        "--partitions", partitions, "--app", firmware,
    ])


env.AddCustomTarget(
    "upload-app-only",
    [firmware, partitions],
    upload_app_only,
    title="Upload OBS application only",
    description="Verify the OBS layout and ota_0 selection, back up flash, and write only ota_0.",
)
