"""Tests tools/check-hardware.py on a small source tree that it writes."""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


PARTS = (
    "app",
    "books",
    "checks",
    "core",
    "draw",
    "epub",
    "hw",
    "layout",
    "library",
    "reader",
    "settings",
    "tools",
    "trials",
    "ui",
)


def run(tool: Path, root: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run([sys.executable, str(tool), str(root)], capture_output=True, text=True, check=False)


def write(root: Path, name: str, text: str) -> None:
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def check_missing_parts(tool: Path, root: Path) -> None:
    """Checks that the tool fails, and names the part, if a part has no source
    files.
    """
    # Each case is a part without source files, and the other file that it has,
    # if any. The last file is a header, but not one of the project's.
    cases: list[tuple[str, str | None]] = [(part, None) for part in PARTS]
    cases += [("reader", "reader/README.md"), ("app", "app/firmware/managed_components/other/source.h")]
    for part, left in cases:
        shutil.rmtree(root, ignore_errors=True)
        for other in PARTS:
            if other != part:
                write(root, f"{other}/one/source.h", '#include "core/input.h"\n')
        if left:
            write(root, left, "")
        result = run(tool, root)
        if result.returncode != 2 or f"no source files in {root / part}\n" not in result.stderr:
            raise AssertionError(f"{part} with {left}: {result.returncode} {result.stdout}\n{result.stderr}")
    # The same tree passes once the part has a source file.
    write(root, f"{part}/one/source.h", "")
    result = run(tool, root)
    if result.returncode != 0 or result.stdout != f"{len(PARTS)} files checked, every hardware include is allowed.\n":
        raise AssertionError(f"a tree with every part: {result.returncode} {result.stdout}\n{result.stderr}")
    shutil.rmtree(root)
    result = run(tool, root)
    if result.returncode != 2 or "no source files in" not in result.stderr:
        raise AssertionError(f"a folder that does not exist: {result.returncode} {result.stdout}\n{result.stderr}")


def main() -> None:
    tool = Path(__file__).resolve().parents[2] / "tools/check-hardware.py"
    allowed = {
        "app/desktop/main.cpp": '#include "hw/desktop.h"',
        "hw/include/hw/desktop.h": '#include "core/input.h"',
        "hw/xteink/platform.cpp": '#include "x3/wall_clock.h"\n#include "devices.h"',
        "hw/x4/display.cpp": '#include "xteink/board.h"',
        "hw/x3/power.cpp": '#include "parts/gauge.h"',
        "hw/other/board.h": '#include "other/pins.h"',
        "hw/desktop/device_profile.cpp": '#include "devices.h"',
        "hw/devices.h": '#include "device_config.h"',
        "hw/parts/gauge.h": '// #include "other/board.h"',
        "tests/unit/hw/test.cpp": '#include "other/board.h"',
        "tools/pages/main.cpp": '#include "desktop/device_profile.h"',
    }
    rejected = {
        "app/desktop/main.cpp": '#include "desktop/sim_power.h"',
        "app/firmware/main/app.cpp": '#include "../../../hw/other/board.h"',
        "app/include/app/services.h": '#include "../other/board.h"',
        "reader/src/view.cpp": "# include <hw/platform.h>",
        "hw/include/hw/desktop.h": '#include "desktop/input.h"',
        "hw/x4/display.cpp": '#include "x3/wall_clock.h"',
        "hw/parts/gauge.h": '#include "../other/board.h"',
        "hw/desktop/input.cpp": '#include "devices.h"',
        "hw/other/power.cpp": '#include "hw/x4/board.h"',
        "hw/panel/panel.cpp": '#include "other/board.h"',
        "tools/pages/main.cpp": '#include "other/board.h"',
    }
    with tempfile.TemporaryDirectory() as temp:
        check_missing_parts(tool, Path(temp) / "missing")
        root = Path(temp) / "includes"
        for part in PARTS:
            write(root, f"{part}/include/{part}/none.h", "")
        for files, status in [(allowed, 0), (rejected, 1)]:
            for name, text in files.items():
                write(root, name, text)
            result = run(tool, root)
            errors = {line.split(":")[0] for line in result.stdout.splitlines() if ": " in line}
            if result.returncode != status or errors != (set(rejected) if status else set()):
                raise AssertionError(f"unexpected findings: {result.stdout}\n{result.stderr}")


if __name__ == "__main__":
    main()
