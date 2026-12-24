#!/usr/bin/env python3
"""Run a firmware build's FatFS on the host.

Usage: tools/check-fatfs.py [BUILD]

The SDK targets the device. The first test compiles just dir_clear with a
simulated disk and allocator, using the same patched source file the
firmware compiles. The second compiles the whole of that file, ESP-IDF's SD
commands and the card's driver (hw/esp32/sd_storage.cpp) over a simulated
card, and fails its writes in every way that a card can.
"""

import argparse
import json
import os
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


SANITIZERS = ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]

# ESP-IDF's headers that the card's driver and the SD commands include, and
# that tests/firmware/esp_idf.h stands in for.
STAND_INS = [
    "driver/gpio.h",
    "driver/spi_master.h",
    "esp_check.h",
    "esp_heap_caps.h",
    "esp_log.h",
    "esp_rom_sys.h",
    "esp_timer.h",
    "freertos/FreeRTOS.h",
    "freertos/semphr.h",
    "soc/soc_caps.h",
    "soc/soc_memory_layout.h",
]


def check_dir_clear(source: Path, folder: Path) -> None:
    text = source.read_text(encoding="utf-8")
    # FatFS ends this function with a closing brace in the first column.
    functions = re.findall(r"^static FRESULT dir_clear\b.*?^}", text, re.MULTILINE | re.DOTALL)
    if len(functions) != 1:
        raise SystemExit(f"expected one dir_clear definition in {source}")
    (folder / "dir_clear.inc").write_text(functions[0] + "\n", encoding="utf-8")
    program = folder / "dir_clear"
    subprocess.run([
        "cc", "-std=c11", "-O1", "-Wall", "-Wextra", "-Werror", *SANITIZERS,
        "-I", folder, ROOT / "tests/firmware/fatfs_directory.c", "-o", program,
    ], check=True)
    subprocess.run([program], check=True)


def check_card_storage(source: Path, components: Path, build: Path, folder: Path) -> None:
    for name in STAND_INS:
        header = folder / "include" / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "esp_idf.h"\n', encoding="utf-8")
    options = ["-O1", *SANITIZERS, "-DBN_TRACE_LEVEL=0"]
    for path in [folder / "include", ROOT / "tests/firmware", build / "config", ROOT / "core/include", ROOT / "hw",
                 ROOT / "hw/include"]:
        options += ["-I", path]
    # Not ours to mend, so without their warnings.
    for name in ["esp_blockdev/include", "esp_common/include", "esp_driver_sdspi/include", "esp_hal_sd/include",
                 "fatfs/diskio", "fatfs/src", "sdmmc/include"]:
        options += ["-isystem", components / name]
    sources = [
        source,
        components / "fatfs/diskio/diskio.c",
        components / "fatfs/diskio/diskio_sdmmc.c",
        components / "fatfs/src/ffunicode.c",
        components / "sdmmc/sdmmc_cmd.c",
        ROOT / "core/src/checksum.cpp",
        ROOT / "core/src/metrics.cpp",
        ROOT / "core/src/storage.cpp",
        ROOT / "hw/esp32/sd_storage.cpp",
        ROOT / "tests/firmware/card_storage.cpp",
    ]
    cxx = os.environ.get("CXX", "c++")
    objects = []
    compiling = []
    for file in sources:
        objects.append(folder / (file.name + ".o"))
        language = ["cc", "-std=gnu17", "-w"] if file.suffix == ".c" else [cxx, "-std=c++23", "-Wall", "-Wextra"]
        compiling.append(subprocess.Popen([*language, *options, "-c", file, "-o", objects[-1]]))
    if any([process.wait() for process in compiling]):
        raise SystemExit("the card's driver does not compile on the host")
    program = folder / "card_storage"
    subprocess.run([cxx, *SANITIZERS, *objects, "-o", program], check=True)
    subprocess.run([program], check=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", nargs="?", type=Path, default=ROOT / "app/firmware/build")
    build = parser.parse_args().build.resolve()
    source = build / "fatfs/ff.c"
    try:
        commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
        paths = [(Path(item["directory"]) / item["file"]).resolve() for item in commands]
        files = [path for path in paths if path.name == "ff.c"]
        if files != [source] or not source.is_file():
            parser.error(f"expected the firmware to compile {source}, found {files}")
        commands_of_sd = [path for path in paths if path.name == "sdmmc_cmd.c"]
        if len(commands_of_sd) != 1:
            parser.error(f"expected the firmware to compile one sdmmc_cmd.c, found {commands_of_sd}")
    except OSError as error:
        parser.error(f"{error}. Build the firmware first.")

    with tempfile.TemporaryDirectory(prefix="bn-fatfs-") as folder:
        check_dir_clear(source, Path(folder))
        check_card_storage(source, commands_of_sd[0].parent.parent, build, Path(folder))


if __name__ == "__main__":
    main()
