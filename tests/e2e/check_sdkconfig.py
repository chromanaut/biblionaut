#!/usr/bin/env python3
"""End-to-end check of tools/check-sdkconfig.py, run by CTest.

tools/check-sdkconfig.py stops a firmware build whose ESP-IDF settings
(sdkconfig) differ from what its defaults files set. This test passes it
files that the test writes in the form that ESP-IDF writes them, and checks
what the tool promises:

  - settings that agree pass, and so do settings the defaults do not name;
  - a setting that the defaults name and that sdkconfig sets differently,
    or does not have, fails, and the tool names it with the file that set
    it; `n` is `# CONFIG_X is not set` in sdkconfig, and a setting that is
    not set where the defaults say y fails;
  - where two defaults files name a setting, the last file's value wins;
  - a sdkconfig written by another version of ESP-IDF, or one that does not
    say which version wrote it, fails.

  check_sdkconfig.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

DEFAULTS = """\
CONFIG_IDF_TARGET="esp32c3"

# A comment, which says nothing.
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
CONFIG_COMPILER_CXX_EXCEPTIONS=n
CONFIG_FATFS_FS_LOCK=8
CONFIG_PM_ENABLE=n
"""

# A second defaults file, like sdkconfig.power: its values win.
MORE = """\
CONFIG_PM_ENABLE=y
CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP=2
"""

# A sdkconfig as ESP-IDF 6.1.1 writes it from DEFAULTS alone.
AGREES = """\
#
# Automatically generated file. DO NOT EDIT.
#
CONFIG_IDF_INIT_VERSION="6.1.1"
CONFIG_IDF_TARGET="esp32c3"
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
# CONFIG_COMPILER_CXX_EXCEPTIONS is not set
CONFIG_FATFS_FS_LOCK=8
# CONFIG_PM_ENABLE is not set
CONFIG_SOMETHING_ELSE=y
"""


def run(tools: Path, sdkconfig: Path, version: str, *defaults: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(tools / "check-sdkconfig.py"), str(sdkconfig), version, *map(str, defaults)],
        capture_output=True,
        text=True,
        check=False,
    )


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: check_sdkconfig.py TOOLS_FOLDER WORK_FOLDER", file=sys.stderr)
        return 2
    tools = Path(sys.argv[1])
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    defaults = work / "sdkconfig.defaults"
    defaults.write_text(DEFAULTS, encoding="utf-8")
    more = work / "sdkconfig.more"
    more.write_text(MORE, encoding="utf-8")
    failures = []

    def expect(what: str, text: str, version: str, files: tuple[Path, ...], passes: bool, says: list[str]) -> None:
        sdkconfig = work / "sdkconfig"
        sdkconfig.write_text(text, encoding="utf-8")
        result = run(tools, sdkconfig, version, *files)
        if (result.returncode == 0) != passes:
            failures.append(f"{what}: exit status {result.returncode}\n{result.stderr}")
            return
        if passes and result.stderr:
            failures.append(f"{what}: passed, but printed\n{result.stderr}")
        for words in says:
            if words not in result.stderr:
                failures.append(f"{what}: does not say {words!r}\n{result.stderr}")

    expect("settings that agree", AGREES, "6.1.1", (defaults,), True, [])
    expect(
        "a setting given otherwise",
        AGREES.replace("CONFIG_FATFS_FS_LOCK=8", "CONFIG_FATFS_FS_LOCK=4"),
        "6.1.1",
        (defaults,),
        False,
        ["CONFIG_FATFS_FS_LOCK: sdkconfig.defaults sets 8, and sdkconfig sets 4", "Delete it"],
    )
    expect(
        "a setting not set where the defaults say y",
        AGREES.replace("CONFIG_PARTITION_TABLE_CUSTOM=y", "# CONFIG_PARTITION_TABLE_CUSTOM is not set"),
        "6.1.1",
        (defaults,),
        False,
        ["CONFIG_PARTITION_TABLE_CUSTOM: sdkconfig.defaults sets y, and sdkconfig sets n"],
    )
    expect(
        "a setting set where the defaults say n",
        AGREES.replace("# CONFIG_COMPILER_CXX_EXCEPTIONS is not set", "CONFIG_COMPILER_CXX_EXCEPTIONS=y"),
        "6.1.1",
        (defaults,),
        False,
        ["CONFIG_COMPILER_CXX_EXCEPTIONS: sdkconfig.defaults sets n, and sdkconfig sets y"],
    )
    expect(
        "a string given otherwise",
        AGREES.replace('"partitions.csv"', '"other.csv"'),
        "6.1.1",
        (defaults,),
        False,
        ['CONFIG_PARTITION_TABLE_CUSTOM_FILENAME: sdkconfig.defaults sets "partitions.csv", and sdkconfig sets "other.csv"'],
    )
    expect(
        "a setting it does not have",
        AGREES.replace("CONFIG_FATFS_FS_LOCK=8\n", ""),
        "6.1.1",
        (defaults,),
        False,
        ["CONFIG_FATFS_FS_LOCK: sdkconfig.defaults sets 8, and sdkconfig does not have it"],
    )
    expect(
        "a second file's settings, not taken up",
        AGREES,
        "6.1.1",
        (defaults, more),
        False,
        [
            "CONFIG_PM_ENABLE: sdkconfig.more sets y, and sdkconfig sets n",
            "CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP: sdkconfig.more sets 2, and sdkconfig does not have it",
        ],
    )
    expect(
        "a second file's settings, taken up",
        AGREES.replace("# CONFIG_PM_ENABLE is not set", "CONFIG_PM_ENABLE=y\nCONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP=2"),
        "6.1.1",
        (defaults, more),
        True,
        [],
    )
    expect(
        "made by another version",
        AGREES,
        "6.2.0",
        (defaults,),
        False,
        ["generated by ESP-IDF 6.1.1, and ESP-IDF 6.2.0 is building"],
    )
    expect(
        "not saying which version made it",
        AGREES.replace('CONFIG_IDF_INIT_VERSION="6.1.1"\n', ""),
        "6.1.1",
        (defaults,),
        False,
        ["generated by a version of ESP-IDF that it does not name, and ESP-IDF 6.1.1 is building"],
    )

    if failures:
        print("\n\n".join(failures), file=sys.stderr)
        return 1
    print("check-sdkconfig.py: 10 cases as promised")
    return 0


if __name__ == "__main__":
    sys.exit(main())
