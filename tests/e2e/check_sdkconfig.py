#!/usr/bin/env python3
"""Tests tools/check-sdkconfig.py. CTest runs it.

tools/check-sdkconfig.py stops a firmware build if its ESP-IDF settings
(sdkconfig) differ from the values in its defaults files, or if another version
of ESP-IDF wrote them. This script writes both kinds of file in ESP-IDF's
format, and passes them to the tool.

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

# A second defaults file, such as sdkconfig.power. Its values override those of
# the first file.
MORE = """\
CONFIG_PM_ENABLE=y
CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP=2
"""

# An sdkconfig that agrees with DEFAULTS, in the form in which ESP-IDF 6.1.1
# writes it. DEFAULTS does not name its last setting.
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
    print("check-sdkconfig.py: 10 cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
