#!/usr/bin/env python3
"""Resets a device that runs the tour firmware, and clears its cache over USB.
The next reset starts the tour (docs/book-viewer.md)."""

import argparse
import sys
import time


def command(book: str | None) -> bytes:
    if book is None:
        return b"BN-CACHE CLEAR ALL\n"
    if (book.startswith(".") or not book.lower().endswith(".epub")
            or any(ord(c) < 32 or ord(c) == 127 or c in '/\\:*?"<>|' for c in book)
            or len(("/books/" + book).encode()) > 255):
        raise ValueError("give one visible EPUB filename from /books, without a path")
    return b"BN-CACHE CLEAR BOOK " + book.encode() + b"\n"


def wait_for(port, prefix: bytes, seconds: int) -> bytes:
    deadline = time.monotonic() + seconds
    pending = bytearray()
    while time.monotonic() < deadline:
        chunk = port.read_until(b"\n", size=512)
        pending.extend(chunk)
        if pending.endswith(b"\n"):
            line = bytes(pending).rstrip(b"\r\n")
            if line.startswith(prefix):
                return line
            pending.clear()
        elif len(pending) > 1024:
            pending.clear()
    raise TimeoutError(f"no {prefix.decode()} reply from the tour firmware")


def clear(port, request: bytes) -> None:
    # RTS resets the chip. With DTR off, the chip then starts the application
    # and not its download mode.
    port.dtr = False
    port.rts = True
    port.dtr = False
    time.sleep(0.2)
    port.reset_input_buffer()
    port.rts = False
    port.dtr = False
    if wait_for(port, b"BN-CACHE ready", 10) != b"BN-CACHE ready":
        raise ValueError("unexpected tour firmware prompt")
    if port.write(request) != len(request):
        raise OSError("short USB write")
    result = wait_for(port, b"BN-CACHE result ", 120)
    if result != b"BN-CACHE result ok":
        raise ValueError(result.decode(errors="replace"))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="USB serial port of the idle test reader")
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--book", metavar="NAME.epub", help="one exact filename in /books")
    target.add_argument("--all", action="store_true", help="all visible EPUBs in /books")
    args = parser.parse_args()
    try:
        request = command(args.book)
        import serial

        with serial.Serial(args.port, 115200, timeout=0.25, write_timeout=2) as port:
            clear(port, request)
    except ImportError:
        print("Install pyserial or use the ESP-IDF Python environment.", file=sys.stderr)
        return 1
    except (OSError, ValueError) as error:
        print(f"Cache clear unconfirmed ({error}). Check the device before recording.", file=sys.stderr)
        return 1
    print("Cache cleared. Start a new capture to reset the reader and run the tour.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
