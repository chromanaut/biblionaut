#!/usr/bin/env python3
"""End-to-end check of tools/device-port, and of tools/idf's use of it, run by
CTest.

tools/device-port finds the serial port that a device is attached at by the
device's name, from a list of names and MAC addresses, so that a firmware for
one device is not flashed to another device attached beside it. This test
passes it a list and, in place of the computer's own USB devices, a registry
or a folder of names that the test writes in the forms that macOS and Linux
use, and checks what the tool promises:

  - it finds a device by its name, in either form, and counts only
    Espressif's USB serial devices whose serial number is a MAC address;
  - `--list` and `--count` report what is attached, named or not;
  - a name that is not attached, or not in the list, fails, and the tool
    reports what is attached; it refuses a line of the list that is not a
    name and a MAC address, and a list that does not exist names nothing;
  - tools/idf refuses a command that would reach a device while two are
    attached and neither is named, refuses a device and a port given
    together, and refuses a name that is not in the list; and it leaves alone
    a command that reaches no device;
  - a port, named by --device or given with -p in any of its forms, goes to
    idf.py in ESPPORT as well as -p, because ESP-IDF's serial targets read
    only ESPPORT and idf.py sets it only for its own actions: given -p alone,
    the project's fonts-flash let esptool search for a port, and it took the
    wrong device. tools/idf refuses a -p and an ESPPORT that disagree.

The test flashes nothing and opens no port: in every case here, tools/idf
refuses before it calls ESP-IDF.

  device_port.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

failures = 0

X4 = "02:00:00:00:00:04"
X3 = "02:00:00:00:00:03"


def check(condition: bool, what: str) -> None:
    global failures
    if not condition:
        failures += 1
        print(f"FAILED: {what}")


def device(location: str, vendor: int, serial: str, port: str) -> str:
    """One device as `ioreg -r -c IOUSBHostDevice -l` prints it, with the
    entries under it cut down to the lines that matter."""
    return (
        f"+-o USB JTAG/serial debug unit@{location}  <class IOUSBHostDevice, id 0x1, registered>\n"
        f'  |   "USB Serial Number" = "{serial}"\n'
        f'  |   "idVendor" = {vendor}\n'
        f"  +-o IOUSBHostInterface@0  <class IOUSBHostInterface, id 0x2>\n"
        f'  | |   "idVendor" = {vendor}\n'
        f"  |   +-o IOSerialBSDClient  <class IOSerialBSDClient, id 0x3>\n"
        f'  |         "IOCalloutDevice" = "{port}"\n'
    )


class Bench:
    def __init__(self, work: Path, name: str):
        self.folder = work / name
        self.folder.mkdir(parents=True, exist_ok=True)
        self.devices = self.folder / "devices"
        self.registry = self.folder / "registry"
        self.devices.write_text(f"# the test's devices\nx4 {X4.upper()}\nx3 {X3}  # beside it\n\n")
        self.registry.write_text("")

    def attach(self, *devices: str) -> None:
        self.registry.write_text("".join(devices))

    def run(self, tool: Path, *arguments: str, env: dict | None = None) -> subprocess.CompletedProcess:
        environment = dict(os.environ)
        environment.pop("ESPPORT", None)
        environment["BN_DEVICES"] = str(self.devices)
        environment["BN_DEVICE_REGISTRY"] = str(self.registry)
        environment.pop("BN_SERIAL_BY_ID", None)
        environment.update(env or {})
        return subprocess.run([str(tool), *arguments], capture_output=True, text=True, env=environment, timeout=60)


ESPRESSIF = 12346


def finds_a_device_by_name_as_macos_gives_them(tools: Path, work: Path) -> None:
    bench = Bench(work, "macos")
    bench.attach(device("00100000", ESPRESSIF, X4.upper(), "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3.upper(), "/dev/cu.usbmodem1101"))
    x4 = bench.run(tools / "device-port", "x4")
    check(x4.returncode == 0 and x4.stdout.strip() == "/dev/cu.usbmodem101",
          f"x4 is found: {x4.stdout!r} {x4.stderr!r}")
    x3 = bench.run(tools / "device-port", "x3")
    check(x3.returncode == 0 and x3.stdout.strip() == "/dev/cu.usbmodem1101", f"x3 is found: {x3.stdout!r}")


def finds_a_device_by_name_as_linux_gives_them(tools: Path, work: Path) -> None:
    bench = Bench(work, "linux")
    by_id = bench.folder / "by-id"
    by_id.mkdir(exist_ok=True)
    (bench.folder / "ttyACM0").write_text("")
    (bench.folder / "ttyACM1").write_text("")
    for name, target in ((f"usb-Espressif_USB_JTAG_serial_debug_unit_{X4.upper()}-if00", "ttyACM0"),
                         (f"usb-Espressif_USB_JTAG_serial_debug_unit_{X3.upper()}-if00", "ttyACM1"),
                         ("usb-Other_Serial_12:34:56:78:9a:bc-if00", "ttyACM1")):
        link = by_id / name
        if not link.is_symlink():
            link.symlink_to(Path("..") / target)
    env = {"BN_SERIAL_BY_ID": str(by_id)}
    bench.registry.unlink()
    environment_without_registry = {"BN_DEVICE_REGISTRY": ""}
    x3 = bench.run(tools / "device-port", "x3", env={**env, **environment_without_registry})
    check(x3.returncode == 0 and Path(x3.stdout.strip()) == (bench.folder / "ttyACM1").resolve(),
          f"x3 is found by its name in by-id: {x3.stdout!r} {x3.stderr!r}")
    count = bench.run(tools / "device-port", "--count", env={**env, **environment_without_registry})
    check(count.stdout.strip() == "2", f"only Espressif's devices are counted in by-id: {count.stdout!r}")


def counts_and_lists_only_espressif_devices(tools: Path, work: Path) -> None:
    bench = Bench(work, "list")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("00200000", 1234, "12:34:56:78:9a:bc", "/dev/cu.usbserial1"),
                 device("00300000", ESPRESSIF, "not-a-mac", "/dev/cu.usbmodem301"),
                 device("00400000", ESPRESSIF, "aa:bb:cc:dd:ee:ff", "/dev/cu.usbmodem401"))
    count = bench.run(tools / "device-port", "--count")
    check(count.returncode == 0 and count.stdout.strip() == "2", f"two are counted: {count.stdout!r}")
    listed = bench.run(tools / "device-port", "--list").stdout.splitlines()
    check(listed == [f"x4 {X4} /dev/cu.usbmodem101", "? aa:bb:cc:dd:ee:ff /dev/cu.usbmodem401"],
          f"the list names what it knows and marks what it does not: {listed!r}")


def fails_for_a_device_not_attached_and_says_what_is(tools: Path, work: Path) -> None:
    bench = Bench(work, "absent")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    x3 = bench.run(tools / "device-port", "x3")
    check(x3.returncode == 1 and x3.stdout == "", "a device not attached fails, and prints no port")
    check("not attached" in x3.stderr and "/dev/cu.usbmodem101" in x3.stderr,
          f"and reports what is attached: {x3.stderr!r}")
    bench.attach()
    nothing = bench.run(tools / "device-port", "x4")
    check(nothing.returncode == 1 and "(nothing)" in nothing.stderr,
          f"with nothing attached it reports that: {nothing.stderr!r}")


def fails_for_a_name_not_in_the_list(tools: Path, work: Path) -> None:
    bench = Bench(work, "unknown")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    x5 = bench.run(tools / "device-port", "x5")
    check(x5.returncode == 1 and "x3, x4" in x5.stderr,
          f"an unknown name fails and the known ones are listed: {x5.stderr!r}")
    missing = bench.run(tools / "device-port", "x4", env={"BN_DEVICES": str(bench.folder / "no-such-list")})
    check(missing.returncode == 1 and "lists no devices" in missing.stderr,
          f"without a list no name is known: {missing.stderr!r}")


def refuses_a_line_that_is_not_a_name_and_a_mac(tools: Path, work: Path) -> None:
    bench = Bench(work, "malformed")
    bench.devices.write_text("x4 02:00:00:00:00:04\nx3\n")
    result = bench.run(tools / "device-port", "--list")
    check(result.returncode != 0 and "line 2" in result.stderr, f"the bad line is named: {result.stderr!r}")


def idf_refuses_to_reach_a_device_with_two_attached_and_none_named(tools: Path, work: Path) -> None:
    bench = Bench(work, "idf-two")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    for words in (["flash"], ["-DBN_BOOK_CHECK=ON", "build", "flash"], ["monitor"], ["erase-flash"], ["fonts-flash"]):
        result = bench.run(tools / "idf", *words)
        check(result.returncode == 1 and "2 devices are attached" in result.stderr and "x3" in result.stderr,
              f"tools/idf {' '.join(words)} is rejected: {result.stderr!r}")


def idf_refuses_a_device_and_a_port_together(tools: Path, work: Path) -> None:
    bench = Bench(work, "idf-both")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    for words in (["--device", "x4", "-p", "/dev/cu.usbmodem101", "flash"], ["--device=x4", "--port=/dev/x", "flash"]):
        result = bench.run(tools / "idf", *words)
        check(result.returncode == 1 and "not both" in result.stderr,
              f"tools/idf {' '.join(words)} is rejected: {result.stderr!r}")
    with_espport = bench.run(tools / "idf", "--device", "x4", "flash", env={"ESPPORT": "/dev/x"})
    check(with_espport.returncode == 1 and "not both" in with_espport.stderr,
          "a device and ESPPORT together are rejected")


def idf_refuses_a_name_not_in_the_list(tools: Path, work: Path) -> None:
    bench = Bench(work, "idf-unknown")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    result = bench.run(tools / "idf", "--device", "x5", "flash")
    check(result.returncode == 1 and "no device named 'x5'" in result.stderr,
          f"tools/idf --device x5 is rejected: {result.stderr!r}")
    absent = bench.run(tools / "idf", "--device", "x3", "flash")
    check(absent.returncode == 1 and "not attached" in absent.stderr,
          f"tools/idf --device x3 is rejected as not attached: {absent.stderr!r}")


def idf_gives_the_port_to_every_target_as_espport(tools: Path, work: Path) -> None:
    bench = Bench(work, "idf-espport")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    show = {"BN_IDF_SHOW": "1"}
    for words, port in ((["--device", "x3", "-B", "/a/build", "fonts-flash"], "/dev/cu.usbmodem1101"),
                        (["--device=x4", "flash"], "/dev/cu.usbmodem101"),
                        (["-p", "/dev/cu.usbmodem101", "fonts-flash"], "/dev/cu.usbmodem101"),
                        (["-p/dev/cu.usbmodem101", "fonts-flash"], "/dev/cu.usbmodem101"),
                        (["--port=/dev/cu.usbmodem1101", "flash"], "/dev/cu.usbmodem1101"),
                        (["--port", "/dev/cu.usbmodem1101", "monitor"], "/dev/cu.usbmodem1101")):
        result = bench.run(tools / "idf", *words, env=show)
        lines = result.stdout.splitlines()
        check(result.returncode == 0 and lines[:1] == [f"ESPPORT={port}"],
              f"tools/idf {' '.join(words)} sets ESPPORT={port}: {result.stdout!r} {result.stderr!r}")
        check(len(lines) == 2 and port in lines[1], f"and passes the port to idf.py: {lines!r}")
    agrees = bench.run(tools / "idf", "-p", "/dev/cu.usbmodem101", "flash", env={**show, "ESPPORT": "/dev/cu.usbmodem101"})
    check(agrees.returncode == 0, f"a -p and an ESPPORT that agree are accepted: {agrees.stderr!r}")
    disagrees = bench.run(tools / "idf", "-p", "/dev/cu.usbmodem101", "flash", env={**show, "ESPPORT": "/dev/cu.usbmodem1101"})
    check(disagrees.returncode == 1 and "use only one" in disagrees.stderr,
          f"a -p and an ESPPORT that disagree are rejected: {disagrees.stderr!r}")
    build = bench.run(tools / "idf", "build", env=show)
    check(build.returncode == 0 and build.stdout.splitlines()[:1] == ["ESPPORT="],
          f"tools/idf passes no port to a build: {build.stdout!r}")


def idf_builds_another_board_in_a_directory_of_its_own(tools: Path, work: Path) -> None:
    bench = Bench(work, "idf-board")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    show = {"BN_IDF_SHOW": "1"}
    for words in (["--board", "t5", "build"], ["--board=t5", "--device", "x4", "flash"]):
        result = bench.run(tools / "idf", *words, env=show)
        command = result.stdout.splitlines()[1:2]
        build = str(tools.parent / "app" / "firmware" / "build-t5")
        check(result.returncode == 0 and len(command) == 1, f"tools/idf {' '.join(words)} runs: {result.stderr!r}")
        if command:
            check(f"-B {build} -DBN_BOARD=t5 -DSDKCONFIG={build}/sdkconfig" in command[0],
                  f"and builds in {build}, with its settings there: {command[0]!r}")
            check(command[0].endswith(words[-1]), f"and passes the remaining arguments to idf.py: {command[0]!r}")
    for words in (["--board", "xteink", "build"], ["build"]):
        result = bench.run(tools / "idf", *words, env=show)
        check(result.returncode == 0 and "-B" not in result.stdout and "BN_BOARD" not in result.stdout,
              f"tools/idf {' '.join(words)} builds the X4 and the X3 where it always has: {result.stdout!r}")
    elsewhere = bench.run(tools / "idf", "--board", "t5", "-B", "/a/light", "-DBN_T5_FIRST_LIGHT=ON", "build", env=show)
    check(elsewhere.returncode == 0 and "-DBN_BOARD=t5 -DSDKCONFIG=/a/light/sdkconfig -B /a/light" in elsewhere.stdout
          and "build-t5" not in elsewhere.stdout,
          f"tools/idf uses a build directory given with -B and keeps its settings there: {elsewhere.stdout!r}")
    missing = bench.run(tools / "idf", "--board", env=show)
    check(missing.returncode == 1 and "--board requires a name" in missing.stderr,
          f"--board without a name is rejected: {missing.stderr!r}")


def idf_leaves_alone_what_reaches_no_device(tools: Path, work: Path) -> None:
    # With two devices attached, tools/idf does not reject a command that
    # reaches no device: it passes the command on to ESP-IDF, which the
    # test's copy of the tools lacks, so that nothing is built.
    bench = Bench(work, "idf-build")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    copy = bench.folder / "tree" / "tools"
    copy.mkdir(parents=True, exist_ok=True)
    for name in ("idf", "device-port"):
        target = copy / name
        target.write_text((tools / name).read_text())
        target.chmod(0o755)
    result = bench.run(copy / "idf", "-DBN_FONTS_IMAGE=/a/flash/fonts.bnfn", "build")
    check(result.returncode == 1 and "ESP-IDF is not installed" in result.stderr and "attached" not in result.stderr,
          f"a build is not rejected because devices are attached: {result.stderr!r}")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tools = Path(sys.argv[1]).resolve()
    work = Path(sys.argv[2]).resolve()
    work.mkdir(parents=True, exist_ok=True)
    for test in (
        finds_a_device_by_name_as_macos_gives_them,
        finds_a_device_by_name_as_linux_gives_them,
        counts_and_lists_only_espressif_devices,
        fails_for_a_device_not_attached_and_says_what_is,
        fails_for_a_name_not_in_the_list,
        refuses_a_line_that_is_not_a_name_and_a_mac,
        idf_refuses_to_reach_a_device_with_two_attached_and_none_named,
        idf_refuses_a_device_and_a_port_together,
        idf_refuses_a_name_not_in_the_list,
        idf_gives_the_port_to_every_target_as_espport,
        idf_builds_another_board_in_a_directory_of_its_own,
        idf_leaves_alone_what_reaches_no_device,
    ):
        before = failures
        test(tools, work)
        print(f"{'ok' if failures == before else 'FAILED'}: {test.__name__.replace('_', ' ')}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
