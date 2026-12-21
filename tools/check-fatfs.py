#!/usr/bin/env python3
"""Run a firmware build's FatFS directory clearing code on the host.

Usage: tools/check-fatfs.py [BUILD]

The SDK targets the device. Compile just dir_clear with a simulated disk
and allocator, using the same patched source file the firmware compiles.
"""

import argparse
import json
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", nargs="?", type=Path, default=ROOT / "app/firmware/build")
    build = parser.parse_args().build.resolve()
    source = build / "fatfs/ff.c"
    try:
        commands = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
        files = [Path(item["directory"]) / item["file"] for item in commands if Path(item["file"]).name == "ff.c"]
        if [path.resolve() for path in files] != [source]:
            parser.error(f"expected the firmware to compile {source}, found {files}")
        text = source.read_text(encoding="utf-8")
    except OSError as error:
        parser.error(f"{error}. Build the firmware first.")

    # FatFS ends this function with a closing brace in the first column.
    functions = re.findall(r"^static FRESULT dir_clear\b.*?^}", text, re.MULTILINE | re.DOTALL)
    if len(functions) != 1:
        parser.error(f"expected one dir_clear definition in {source}")

    with tempfile.TemporaryDirectory(prefix="bn-fatfs-") as folder:
        (Path(folder) / "dir_clear.inc").write_text(functions[0] + "\n", encoding="utf-8")
        program = Path(folder) / "test"
        subprocess.run([
            "cc", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
            "-I", folder, ROOT / "tests/firmware/fatfs_directory.c", "-o", program,
        ], check=True)
        raise SystemExit(subprocess.run([program]).returncode)


if __name__ == "__main__":
    main()
