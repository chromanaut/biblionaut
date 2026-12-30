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
    name, a MAC address and optionally a board, and a list that gives a name
    or an address twice; a list that does not exist names nothing;
  - it fails, and does not report that nothing is attached, when the computer
    does not say what is;
  - tools/idf refuses a command that would reach a device while two are
    attached and neither is named, or while device-port cannot list them,
    refuses a device and a port given together, and refuses a name that is
    not in the list; and it leaves alone a command that reaches no device;
  - tools/idf refuses a device whose line gives another board than the one
    the command is for, however the device is selected, and a debugger while
    two devices are attached, whichever is named;
  - a port, named by --device or given with -p in any of its forms, goes to
    idf.py in ESPPORT as well as -p, because ESP-IDF's serial targets read
    only ESPPORT and idf.py sets it only for its own actions: given -p alone,
    the project's fonts-flash let esptool search for a port, and it took the
    wrong device. tools/idf refuses a -p and an ESPPORT that disagree.

The test flashes nothing and opens no port, even if tools/idf fails to refuse
a command that it should. Two things see to that, and neither needs the
refusals to work: every command that names an action which reaches a
device runs with BN_IDF_SHOW=1, with which tools/idf prints what it would run
and runs nothing; and the test runs a copy of the scripts in a folder of its
own that has no ESP-IDF, so that there is nothing for the copy to start.

  device_port.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

failures = 0

X4 = "02:00:00:00:00:04"
X3 = "02:00:00:00:00:03"
T5 = "02:00:00:00:00:05"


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
    """A list of devices, a registry of what is attached, and a copy of the
    two scripts in a tree with no ESP-IDF."""

    def __init__(self, tools: Path, work: Path, name: str):
        self.folder = work / name
        shutil.rmtree(self.folder, ignore_errors=True)
        self.tree = self.folder / "tree"
        (self.tree / "tools").mkdir(parents=True)
        for script in ("idf", "device-port"):
            shutil.copy(tools / script, self.tree / "tools" / script)
        self.devices = self.folder / "devices"
        self.registry = self.folder / "registry"
        self.devices.write_text(f"# the test's devices\nx4 {X4.upper()}\nx3 {X3}  # beside it\n\n")
        self.registry.write_text("")

    def attach(self, *devices: str) -> None:
        self.registry.write_text("".join(devices))

    def run(self, script: str, *arguments: str, env: dict | None = None) -> subprocess.CompletedProcess:
        if (self.tree / ".esp").exists():
            sys.exit(f"{self.tree} has an ESP-IDF, which a command of this test could start: nothing was run")
        environment = dict(os.environ)
        environment.pop("ESPPORT", None)
        environment.pop("BN_SERIAL_BY_ID", None)
        environment["BN_IDF_SHOW"] = "1"
        environment["BN_DEVICES"] = str(self.devices)
        environment["BN_DEVICE_REGISTRY"] = str(self.registry)
        environment.update(env or {})
        return subprocess.run([str(self.tree / "tools" / script), *arguments], capture_output=True, text=True,
                              env=environment, timeout=60)

    def device_port(self, *arguments: str, env: dict | None = None) -> subprocess.CompletedProcess:
        return self.run("device-port", *arguments, env=env)

    def idf(self, *arguments: str, env: dict | None = None) -> subprocess.CompletedProcess:
        return self.run("idf", *arguments, env=env)


ESPRESSIF = 12346


def finds_a_device_by_name_as_macos_gives_them(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "macos")
    bench.attach(device("00100000", ESPRESSIF, X4.upper(), "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3.upper(), "/dev/cu.usbmodem1101"))
    x4 = bench.device_port("x4")
    check(x4.returncode == 0 and x4.stdout.strip() == "/dev/cu.usbmodem101",
          f"x4 is found: {x4.stdout!r} {x4.stderr!r}")
    x3 = bench.device_port("x3")
    check(x3.returncode == 0 and x3.stdout.strip() == "/dev/cu.usbmodem1101", f"x3 is found: {x3.stdout!r}")


def linux(bench: Bench) -> tuple[Path, dict]:
    """The folder that stands in for /dev/serial/by-id, not made yet, and the
    environment in which device-port reads it."""
    by_id = bench.folder / "dev" / "serial" / "by-id"
    by_id.parent.mkdir(parents=True)
    return by_id, {"BN_SERIAL_BY_ID": str(by_id), "BN_DEVICE_REGISTRY": ""}


def finds_a_device_by_name_as_linux_gives_them(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "linux")
    by_id, env = linux(bench)
    by_id.mkdir()
    dev = by_id.parent.parent
    x3_name = f"usb-Espressif_USB_JTAG_serial_debug_unit_{X3.upper()}-if00"
    for name, target in ((f"usb-Espressif_USB_JTAG_serial_debug_unit_{X4.upper()}-if00", "ttyACM0"),
                         (x3_name, "ttyACM1"),
                         ("usb-Other_Serial_12:34:56:78:9a:bc-if00", "ttyACM2")):
        (dev / target).write_text("")
        (by_id / name).symlink_to(Path("..") / ".." / target)
    x3 = bench.device_port("x3", env=env)
    check(x3.returncode == 0 and x3.stdout.strip() == str(by_id / x3_name),
          f"x3 is found by its name in by-id, which stays with the device: {x3.stdout!r} {x3.stderr!r}")
    count = bench.device_port("--count", env=env)
    check(count.stdout.strip() == "2", f"only Espressif's devices are counted in by-id: {count.stdout!r}")
    bench.devices.write_text(f"x3 {X3} xteink\n")
    for port in (str(by_id / x3_name), str(dev / "ttyACM1")):
        fits = bench.device_port("--fits", port, "t5", env=env)
        check(fits.returncode == 1 and "'xteink'" in fits.stderr, f"the device at {port} is known: {fits.stderr!r}")


def fails_when_linux_has_a_serial_device_and_no_names(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "linux-no-names")
    by_id, env = linux(bench)
    nothing = bench.device_port("--count", env=env)
    check(nothing.returncode == 0 and nothing.stdout.strip() == "0",
          f"without names and without a serial device, nothing is attached: {nothing.stdout!r} {nothing.stderr!r}")
    for port in ("ttyACM0", "ttyUSB0"):
        node = by_id.parent.parent / port
        node.write_text("")
        for words in (["--count"], ["--list"], ["x4"]):
            result = bench.device_port(*words, env=env)
            check(result.returncode == 1 and result.stdout == "" and "cannot list" in result.stderr
                  and str(node) in result.stderr, f"device-port {words[0]} fails with {port} attached: {result!r}")
        node.unlink()


def fails_when_the_computer_does_not_list_its_devices(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "no-list")
    cases = [("a registry that cannot be read", {"BN_DEVICE_REGISTRY": str(bench.folder / "no-such-registry")})]
    if platform.system() == "Darwin":
        programs = bench.folder / "bin"
        programs.mkdir()
        (programs / "ioreg").write_text("#!/bin/sh\necho 'no registry' >&2\nexit 1\n")
        (programs / "ioreg").chmod(0o755)
        cases.append(("an ioreg that fails",
                      {"BN_DEVICE_REGISTRY": "", "PATH": f"{programs}{os.pathsep}{os.environ['PATH']}"}))
    for what, env in cases:
        for words in (["--count"], ["--list"], ["x4"]):
            result = bench.device_port(*words, env=env)
            check(result.returncode == 1 and result.stdout == "" and "cannot list" in result.stderr
                  and "Traceback" not in result.stderr, f"device-port {words[0]} fails with {what}: {result!r}")
        for words in (["flash"], ["erase-flash"], ["monitor"], ["--device", "x4", "flash"]):
            result = bench.idf(*words, env=env)
            check(result.returncode == 1 and result.stdout == "" and "cannot list" in result.stderr,
                  f"tools/idf {' '.join(words)} is rejected with {what}: {result!r}")
        for words in (["-p", "/dev/cu.usbmodem101", "flash"], ["build"]):
            result = bench.idf(*words, env=env)
            check(result.returncode == 0, f"tools/idf {' '.join(words)} is accepted with {what}: {result!r}")


def counts_and_lists_only_espressif_devices(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "list")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("00200000", 1234, "12:34:56:78:9a:bc", "/dev/cu.usbserial1"),
                 device("00300000", ESPRESSIF, "not-a-mac", "/dev/cu.usbmodem301"),
                 device("00400000", ESPRESSIF, "aa:bb:cc:dd:ee:ff", "/dev/cu.usbmodem401"))
    count = bench.device_port("--count")
    check(count.returncode == 0 and count.stdout.strip() == "2", f"two are counted: {count.stdout!r}")
    listed = bench.device_port("--list").stdout.splitlines()
    check(listed == [f"x4 {X4} /dev/cu.usbmodem101", "? aa:bb:cc:dd:ee:ff /dev/cu.usbmodem401"],
          f"the list names what it knows and marks what it does not: {listed!r}")
    bench.devices.write_text(f"x4 {X4} xteink\n")
    listed = bench.device_port("--list").stdout.splitlines()
    check(listed[:1] == [f"x4 {X4} /dev/cu.usbmodem101 xteink"], f"and gives the board of a device last: {listed!r}")


def fails_for_a_device_not_attached_and_says_what_is(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "absent")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    x3 = bench.device_port("x3")
    check(x3.returncode == 1 and x3.stdout == "", "a device not attached fails, and prints no port")
    check("not attached" in x3.stderr and "/dev/cu.usbmodem101" in x3.stderr,
          f"and reports what is attached: {x3.stderr!r}")
    bench.attach()
    nothing = bench.device_port("x4")
    check(nothing.returncode == 1 and "(nothing)" in nothing.stderr,
          f"with nothing attached it reports that: {nothing.stderr!r}")


def fails_for_a_name_not_in_the_list(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "unknown")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    x5 = bench.device_port("x5")
    check(x5.returncode == 1 and "x3, x4" in x5.stderr,
          f"an unknown name fails and the known ones are listed: {x5.stderr!r}")
    missing = bench.device_port("x4", env={"BN_DEVICES": str(bench.folder / "no-such-list")})
    check(missing.returncode == 1 and "lists no devices" in missing.stderr,
          f"without a list no name is known: {missing.stderr!r}")


def refuses_a_line_that_is_not_a_name_and_a_mac(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "malformed")
    bench.devices.write_text("x4 02:00:00:00:00:04\nx3\n")
    result = bench.device_port("--list")
    check(result.returncode != 0 and "line 2" in result.stderr, f"the bad line is named: {result.stderr!r}")
    bench.devices.write_text(f"x4 {X4} xteink t5\n")
    result = bench.device_port("--list")
    check(result.returncode != 0 and "line 1" in result.stderr, f"a line with two boards is named: {result.stderr!r}")


def refuses_a_list_that_repeats_a_name_or_an_address(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "repeated")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    for what, lines in (("one name for two devices", f"x4 {X4}\nx4 {X3}\n"),
                        ("two names for one device", f"x4 {X4}\nx3 {X4.upper()}\n")):
        bench.devices.write_text(lines)
        for words in (["x4"], ["--list"], ["--count"], ["--fits", "/dev/cu.usbmodem101", "xteink"]):
            result = bench.device_port(*words)
            check(result.returncode == 1 and result.stdout == "" and "line 2" in result.stderr,
                  f"device-port {words[0]} rejects {what}: {result!r}")
        for words in (["--device", "x4", "flash"], ["-p", "/dev/cu.usbmodem101", "flash"]):
            result = bench.idf(*words)
            check(result.returncode == 1 and result.stdout == "", f"tools/idf {' '.join(words)} rejects {what}: {result!r}")


def refuses_a_device_at_two_ports(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "two-ports")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X4, "/dev/cu.usbmodem1101"))
    x4 = bench.device_port("x4")
    check(x4.returncode == 1 and x4.stdout == "" and "/dev/cu.usbmodem1101" in x4.stderr,
          f"an address at two ports selects neither: {x4!r}")


def idf_refuses_to_reach_a_device_with_two_attached_and_none_named(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-two")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    # A project's own target can have any name, such as erase-fonts here.
    for words in (["flash"], ["-DBN_BOOK_CHECK=ON", "build", "flash"], ["monitor"], ["erase-flash"], ["fonts-flash"],
                  ["erase-fonts"], ["read-otadata"], ["efuse-burn", "A", "1"], ["efuse-summary"], ["coredump-info"],
                  ["coredump-debug"]):
        result = bench.idf(*words)
        check(result.returncode == 1 and "2 devices are attached" in result.stderr and "x3" in result.stderr,
              f"tools/idf {' '.join(words)} is rejected: {result.stderr!r}")


def idf_refuses_a_debugger_with_two_attached(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-debugger")
    x4 = device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101")
    bench.attach(x4, device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    for action in ("openocd", "gdb", "gdbtui", "gdbgui"):
        for words in ([action], ["--device", "x4", action], ["-p", "/dev/cu.usbmodem101", action]):
            result = bench.idf(*words)
            check(result.returncode == 1 and result.stdout == "" and "leave only one attached" in result.stderr,
                  f"tools/idf {' '.join(words)} is rejected: {result!r}")
    bench.attach(x4)
    alone = bench.idf("openocd")
    check(alone.returncode == 0, f"a debugger is accepted with one device attached: {alone.stderr!r}")


def idf_refuses_a_device_of_another_board(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-other-board")
    bench.devices.write_text(f"x4 {X4} xteink\nt5 {T5} t5\nx3 {X3}\n")
    port = "/dev/cu.usbmodem101"
    t5 = device("00100000", ESPRESSIF, T5, port)
    bench.attach(t5)
    # The builds of two boards, as CMake records them.
    for board in ("t5", "papers3"):
        build = bench.folder / f"build-{board}"
        build.mkdir()
        (build / "CMakeCache.txt").write_text(f"//The board\nBN_BOARD:STRING={board}\nBN_BOARD-STRINGS:INTERNAL=xteink;t5\n")

    t5_build, papers3_build = str(bench.folder / "build-t5"), str(bench.folder / "build-papers3")

    def refused(built_for: str, *words: str) -> None:
        result = bench.idf(*words)
        check(result.returncode == 1 and result.stdout == "" and f"the board 't5', not '{built_for}'" in result.stderr,
              f"tools/idf {' '.join(words)} does not reach a T5: {result!r}")

    def accepted(*words: str) -> None:
        result = bench.idf(*words)
        check(result.returncode == 0, f"tools/idf {' '.join(words)} reaches a T5: {result.stderr!r}")

    # Each way to name the board of a command.
    for built_for, board in (("xteink", []), ("xteink", ["--board", "xteink"]), ("papers3", ["--board", "papers3"]),
                             ("papers3", ["-DBN_BOARD=papers3"]), ("papers3", ["-D", "BN_BOARD=papers3"]),
                             ("papers3", ["-B", papers3_build]), ("papers3", ["--board", "papers3", "-B", t5_build])):
        refused(built_for, *board, "flash")
    for board in (["--board", "t5"], ["-DBN_BOARD=t5"], ["-D", "BN_BOARD=t5"], ["-B", t5_build],
                  ["--board", "t5", "-B", papers3_build]):
        accepted(*board, "flash")
    # Each way to select the device.
    for select in (["--device", "t5"], ["-p", port], ["-p", port.replace("cu.", "tty.")]):
        refused("papers3", *select, "--board", "papers3", "flash")
        accepted(*select, "--board", "t5", "flash")
    for action in ("fonts-flash", "erase-flash", "monitor", "efuse-burn", "openocd"):
        refused("papers3", "--board", "papers3", action)
        accepted("--board", "t5", action)
    built = bench.idf("--board", "papers3", "build")
    check(built.returncode == 0, f"another board's firmware is built all the same: {built.stderr!r}")
    bench.attach(device("00100000", ESPRESSIF, X4, port))
    both = bench.idf("--device", "x4", "flash")
    check(both.returncode == 0, f"a build with no board named is one for the X4 and the X3: {both.stderr!r}")
    for who in (X3, "aa:bb:cc:dd:ee:ff"):
        bench.attach(device("00100000", ESPRESSIF, who, port))
        for words in (["--board", "t5", "flash"], ["-p", port, "--board", "t5", "flash"]):
            result = bench.idf(*words)
            check(result.returncode == 0, f"a device whose board the list does not give is accepted: {result.stderr!r}")


def idf_gives_the_port_of_the_one_device_attached(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-one")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    for action in ("flash", "fonts-flash", "monitor"):
        lines = bench.idf(action).stdout.splitlines()
        check(lines[:1] == ["ESPPORT=/dev/cu.usbmodem101"] and "-p /dev/cu.usbmodem101" in lines[-1],
              f"tools/idf {action} names the port of the device whose board it checked: {lines!r}")


def idf_refuses_an_empty_device_or_port(tools: Path, work: Path) -> None:
    # What a shell passes for "$PORT" when PORT is not set.
    bench = Bench(tools, work, "idf-empty")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    for words in (["-p", "", "flash"], ["--port=", "flash"], ["--device", "", "flash"], ["--device=", "flash"]):
        result = bench.idf(*words)
        check(result.returncode == 1 and result.stdout == "" and "requires" in result.stderr,
              f"tools/idf {words!r} is rejected: {result!r}")


def idf_refuses_a_device_and_a_port_together(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-both")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    for words in (["--device", "x4", "-p", "/dev/cu.usbmodem101", "flash"], ["--device=x4", "--port=/dev/x", "flash"]):
        result = bench.idf(*words)
        check(result.returncode == 1 and "not both" in result.stderr,
              f"tools/idf {' '.join(words)} is rejected: {result.stderr!r}")
    with_espport = bench.idf("--device", "x4", "flash", env={"ESPPORT": "/dev/x"})
    check(with_espport.returncode == 1 and "not both" in with_espport.stderr,
          "a device and ESPPORT together are rejected")


def idf_refuses_a_name_not_in_the_list(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-unknown")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    result = bench.idf("--device", "x5", "flash")
    check(result.returncode == 1 and "no device named 'x5'" in result.stderr,
          f"tools/idf --device x5 is rejected: {result.stderr!r}")
    absent = bench.idf("--device", "x3", "flash")
    check(absent.returncode == 1 and "not attached" in absent.stderr,
          f"tools/idf --device x3 is rejected as not attached: {absent.stderr!r}")


def idf_gives_the_port_to_every_target_as_espport(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-espport")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    for words, port in ((["--device", "x3", "-B", "/a/build", "fonts-flash"], "/dev/cu.usbmodem1101"),
                        (["--device=x4", "flash"], "/dev/cu.usbmodem101"),
                        (["-p", "/dev/cu.usbmodem101", "fonts-flash"], "/dev/cu.usbmodem101"),
                        (["-p/dev/cu.usbmodem101", "fonts-flash"], "/dev/cu.usbmodem101"),
                        (["--port=/dev/cu.usbmodem1101", "flash"], "/dev/cu.usbmodem1101"),
                        (["--port", "/dev/cu.usbmodem1101", "monitor"], "/dev/cu.usbmodem1101")):
        result = bench.idf(*words)
        lines = result.stdout.splitlines()
        check(result.returncode == 0 and lines[:1] == [f"ESPPORT={port}"],
              f"tools/idf {' '.join(words)} sets ESPPORT={port}: {result.stdout!r} {result.stderr!r}")
        check(len(lines) == 2 and port in lines[1], f"and passes the port to idf.py: {lines!r}")
    agrees = bench.idf("-p", "/dev/cu.usbmodem101", "flash", env={"ESPPORT": "/dev/cu.usbmodem101"})
    check(agrees.returncode == 0, f"a -p and an ESPPORT that agree are accepted: {agrees.stderr!r}")
    disagrees = bench.idf("-p", "/dev/cu.usbmodem101", "flash", env={"ESPPORT": "/dev/cu.usbmodem1101"})
    check(disagrees.returncode == 1 and "use only one" in disagrees.stderr,
          f"a -p and an ESPPORT that disagree are rejected: {disagrees.stderr!r}")
    build = bench.idf("build")
    check(build.returncode == 0 and build.stdout.splitlines()[:1] == ["ESPPORT="],
          f"tools/idf passes no port to a build: {build.stdout!r}")


def idf_builds_another_board_in_a_directory_of_its_own(tools: Path, work: Path) -> None:
    bench = Bench(tools, work, "idf-board")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"))
    for words in (["--board", "t5", "build"], ["--board=t5", "--device", "x4", "flash"]):
        result = bench.idf(*words)
        command = result.stdout.splitlines()[1:2]
        build = str(bench.tree / "app" / "firmware" / "build-t5")
        check(result.returncode == 0 and len(command) == 1, f"tools/idf {' '.join(words)} runs: {result.stderr!r}")
        if command:
            check(f"-B {build} -DBN_BOARD=t5 -DSDKCONFIG={build}/sdkconfig" in command[0],
                  f"and builds in {build}, with its settings there: {command[0]!r}")
            check(command[0].endswith(words[-1]), f"and passes the remaining arguments to idf.py: {command[0]!r}")
    for words in (["--board", "xteink", "build"], ["build"]):
        result = bench.idf(*words)
        check(result.returncode == 0 and "-B" not in result.stdout and "BN_BOARD" not in result.stdout,
              f"tools/idf {' '.join(words)} builds the X4 and the X3 where it always has: {result.stdout!r}")
    elsewhere = bench.idf("--board", "t5", "-B", "/a/light", "-DBN_T5_FIRST_LIGHT=ON", "build")
    check(elsewhere.returncode == 0 and "-DBN_BOARD=t5 -DSDKCONFIG=/a/light/sdkconfig -B /a/light" in elsewhere.stdout
          and "build-t5" not in elsewhere.stdout,
          f"tools/idf uses a build directory given with -B and keeps its settings there: {elsewhere.stdout!r}")
    missing = bench.idf("--board")
    check(missing.returncode == 1 and "--board requires a name" in missing.stderr,
          f"--board without a name is rejected: {missing.stderr!r}")


def idf_leaves_alone_what_reaches_no_device(tools: Path, work: Path) -> None:
    # With two devices attached, tools/idf does not reject a command that
    # reaches no device, even if a path or a setting in it has a word such as
    # flash: it passes the command on to ESP-IDF, which the test's tree lacks.
    bench = Bench(tools, work, "idf-build")
    bench.attach(device("00100000", ESPRESSIF, X4, "/dev/cu.usbmodem101"),
                 device("01100000", ESPRESSIF, X3, "/dev/cu.usbmodem1101"))
    for words in (["-DBN_FONTS_IMAGE=/a/flash/fonts.bnfn", "build"], ["-D", "BN_FONTS_IMAGE=/a/flash.bnfn", "build"],
                  ["-B", "/a/flash/build", "size"]):
        result = bench.idf(*words, env={"BN_IDF_SHOW": ""})
        check(result.returncode == 1 and "ESP-IDF is not installed" in result.stderr and "attached" not in result.stderr,
              f"tools/idf {' '.join(words)} is not rejected because devices are attached: {result.stderr!r}")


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
        fails_when_linux_has_a_serial_device_and_no_names,
        fails_when_the_computer_does_not_list_its_devices,
        counts_and_lists_only_espressif_devices,
        fails_for_a_device_not_attached_and_says_what_is,
        fails_for_a_name_not_in_the_list,
        refuses_a_line_that_is_not_a_name_and_a_mac,
        refuses_a_list_that_repeats_a_name_or_an_address,
        refuses_a_device_at_two_ports,
        idf_refuses_to_reach_a_device_with_two_attached_and_none_named,
        idf_refuses_a_debugger_with_two_attached,
        idf_refuses_a_device_of_another_board,
        idf_gives_the_port_of_the_one_device_attached,
        idf_refuses_an_empty_device_or_port,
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
