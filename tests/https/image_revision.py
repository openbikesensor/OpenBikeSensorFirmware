"""Pass the compiled ESP32 revision range to PlatformIO's image conversion."""

from pathlib import Path

from SCons.Script import COMMAND_LINE_TARGETS

Import("env")

# Espressif32 7.0.1 omits the revision flags that IDF's CMake build passes.
# Update the existing actions so both images retain PlatformIO's other flags.
def set_image_revision(image, config_header):
    build_dir = Path(env.subst("$BUILD_DIR"))
    revisions = {}
    for line in (build_dir / config_header).read_text().splitlines():
        if line.startswith(("#define CONFIG_ESP_REV_MIN_FULL ", "#define CONFIG_ESP_REV_MAX_FULL ")):
            _, name, value = line.split()
            revisions[name] = int(value)
    minimum = revisions["CONFIG_ESP_REV_MIN_FULL"]
    maximum = revisions["CONFIG_ESP_REV_MAX_FULL"]
    revision_flags = f"--min-rev {minimum // 100} --min-rev-full {minimum} --max-rev-full {maximum}"

    actions = env.File(str(build_dir / image)).get_executor().get_action_list()
    (action,) = actions
    if " elf2image " not in action.cmd_list or " -o " not in action.cmd_list:
        raise RuntimeError(f"Unexpected elf2image action for {image}: {action}")
    action.cmd_list = action.cmd_list.replace(" -o ", f" {revision_flags} -o ", 1)


set_image_revision("bootloader.bin", "bootloader/config/sdkconfig.h")
if not {"nobuild", "buildfs", "uploadfs", "uploadfsota"}.intersection(COMMAND_LINE_TARGETS):
    set_image_revision(env.subst("${PROGNAME}.bin"), "config/sdkconfig.h")
