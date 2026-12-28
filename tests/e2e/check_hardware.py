"""Exercise the hardware include check on a small source tree."""

import subprocess
import sys
import tempfile
from pathlib import Path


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
        for files, status in [(allowed, 0), (rejected, 1)]:
            for name, text in files.items():
                path = Path(temp) / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8")
            result = subprocess.run([sys.executable, str(tool), temp], capture_output=True, text=True)
            errors = {line.split(":")[0] for line in result.stdout.splitlines()}
            if result.returncode != status or errors != (set(rejected) if status else set()):
                raise AssertionError(f"unexpected findings: {result.stdout}\n{result.stderr}")


if __name__ == "__main__":
    main()
