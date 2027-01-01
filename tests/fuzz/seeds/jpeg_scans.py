"""The seeds of the fuzz target jpeg_scans (tests/fuzz/jpeg_scans_fuzz.cpp).

Its input: byte 0 (the reduction requested, whether the target reads a
progressive picture by its first scan alone, whether the room for rows is a byte
short, and the room for scans), then a JPEG file.
"""

from __future__ import annotations

import random
import sys

from .registry import E2E, write


def make() -> None:
    """Makes seeds from progressive pictures that the encoder in
    tests/e2e/jpeg_tool.py writes: small ones with their coefficients divided
    among scans in every way that the JPEG reader decodes, corrupted ones, and a
    baseline picture. The end-to-end test uses the same encoder."""
    sys.path.insert(0, str(E2E))
    import jpeg_tool  # noqa: E402  (found through the path set just above)
    from reference.jpeg import MOST_SCANS, read_jpeg  # noqa: E402

    reductions = {1: 0, 2: 1, 4: 2, 8: 3}

    def seed(name: str, file: bytes, *, reduction: int = 1, first: bool = False, short: bool = False,
             scan_room: int = 0) -> None:
        """`scan_room` is 0 for ample room, 1 for a byte less than the reader
        needs, and 2 to 7 for more."""
        write("jpeg_scans", name, bytes([reductions[reduction] | (int(first) << 2) | (int(short) << 3) |
                                         (scan_room << 4)]) + file)

    def plane(width: int, height: int, number: int) -> list[bytes]:
        """Returns a gradient with a dark bar across it and a fine pattern in
        one corner, so that some blocks have only one gray, some a few
        coefficients, and some many."""
        rows = []
        for y in range(height):
            row = bytearray((x * 7 + y * 3 + number * 40) & 255 for x in range(width))
            if height // 3 <= y < height // 2:
                row[width // 4:width // 2] = bytes(width // 2 - width // 4)
            if y < 8:
                row[:8] = bytes(((x * 97 + y * 61) ^ (x * y * 13)) & 255 for x in range(min(8, width)))[:len(row[:8])]
            rows.append(bytes(row))
        return rows

    def usual(every: list[int], low: int = 1) -> list:
        """Returns scans as libjpeg's default script divides a picture: the
        averages without their lowest bit, Y's other coefficients in two ranges
        without their two lowest bits, the color's other coefficients, and then
        a scan for each bit that is left."""
        scans = [(every, 0, 0, 0, low), ([0], 1, 5, 0, 2)]
        scans += [([index], 1, 63, 0, 1) for index in every[1:]]
        scans += [([0], 6, 63, 0, 2), ([0], 1, 63, 2, 1)]
        if low:
            scans.append((every, 0, 0, 1, 0))
        scans += [([index], 1, 63, 1, 0) for index in every[1:]]
        scans.append(([0], 1, 63, 1, 0))
        return scans

    def picture(width: int, height: int, sampling: tuple[int, int] | None, scans=None, *, restart: int = 0,
                made: bool = True, runs: bool = True, fill: int = 0, quality: int = 75, end: bool = True,
                marker: int = 0xC2, past: bool = False) -> bytes:
        """Returns a picture: gray if `sampling` is None, and otherwise YCbCr
        with Y sampled at that rate. `scans` is a list of scans, or a function
        that makes one from the indices of the picture's components."""
        rng = random.Random(width * 1000 + height)
        scale = 5000 // quality if quality < 50 else 200 - 2 * quality
        steps = {which: tuple(min(255, max(1, (base * scale + 50) // 100)) for base in jpeg_tool.STANDARD_STEPS[which])
                 for which in (0, 1)}
        if sampling is None:
            components = [(1, 1, 1, 0)]
            planes = [plane(width, height, 0)]
        else:
            across, down = sampling
            components = [(1, across, down, 0), (2, 1, 1, 1), (3, 1, 1, 1)]
            planes = [plane(width, height, 0)] + [plane((width + across - 1) // across, (height + down - 1) // down,
                                                        number) for number in (1, 2)]
        every = list(range(len(components)))
        if scans is None:
            scans = usual(every) if marker == 0xC2 else [(every, 0, 63, 0, 0)]
        elif callable(scans):
            scans = scans(every)
        plan = jpeg_tool.Plan(width, height, marker, components, planes, {k: steps[k] for k in range(len(components[:2]))},
                              made_tables=made, restart=restart, scans=scans, fill_before_restarts=fill, end=end,
                              block_runs=runs, run_past_restart=past)
        return jpeg_tool.encode(plan, rng, extras=False)

    def sound(name: str, file: bytes, decoded: int, left_out: int = 0, **how) -> bytes:
        """Writes a seed that the second implementation
        (tests/e2e/reference/jpeg.py) reads whole, by `decoded` scans."""
        reading = read_jpeg(file, how.get("reduction", 1))
        assert (reading.status, reading.decoded, reading.left_out) == ("ok", decoded, left_out), (name, reading.status,
                                                                                                   reading.decoded)
        seed(name, file, **how)
        return file

    # Scans as an encoder usually divides a picture, with every sampling.
    sound("gray", picture(24, 17, None), 6)
    for across, down in ((1, 1), (2, 1), (2, 2), (1, 2), (4, 1)):
        sound(f"ycbcr-{across}x{down}", picture(35, 18, (across, down)), 6, reduction=2 if across == 2 else 1)
    colour = sound("at-a-quarter", picture(48, 32, (2, 2), quality=90), 6, reduction=4)
    sound("at-an-eighth-the-averages-alone", colour, 2, reduction=8)
    seed("by-its-first-scan", colour, first=True)
    # Other ways to divide a picture into scans.
    sound("the-standard-tables-and-no-runs-of-blocks",
          picture(40, 24, (2, 2), lambda every: [(every, 0, 0, 0, 0), ([0], 1, 5, 0, 0), ([1], 1, 63, 0, 0),
                                                 ([2], 1, 63, 0, 0), ([0], 6, 63, 0, 0)], made=False, runs=False), 3)
    sound("a-coefficient-to-a-scan",
          picture(16, 16, None, lambda every: [([0], 0, 0, 0, 0)] + [([0], k, k, 0, 0) for k in range(1, 9)] +
                  [([0], 9, 63, 0, 0)]), 10)
    sound("a-bit-to-a-scan",
          picture(24, 16, None, lambda every: [([0], 0, 0, 0, 3), ([0], 1, 63, 0, 4)] +
                  [([0], 1, 63, bit, bit - 1) for bit in range(4, 0, -1)] +
                  [([0], 0, 0, bit, bit - 1) for bit in range(3, 0, -1)], quality=95), 9)
    sound("the-averages-of-each-component-apart",
          picture(33, 16, (2, 2), lambda every: [([2], 0, 0, 0, 1), ([0], 0, 0, 0, 1), ([1], 0, 0, 0, 1),
                                                 ([0], 1, 63, 0, 1), ([0], 0, 0, 1, 0), ([1], 0, 0, 1, 0),
                                                 ([0], 1, 63, 1, 0), ([2], 0, 0, 1, 0)]), 4)
    # Rows whose scans take the JPEG reader several steps to decode: many blocks
    # across, in many scans, and in two scans of averages of several components.
    # Then scans of averages alone. The target cannot tell the steps for the
    # first rows from the steps that find the scans, so each picture has more
    # rows than the reader decodes together.
    sound("a-wide-picture-in-many-scans",
          picture(480, 24, None, lambda every: [([0], 0, 0, 0, 0)] + [([0], k, k, 0, 0) for k in range(1, 9)] +
                  [([0], 9, 63, 0, 0)], quality=10), 10)
    sound("a-wide-picture-in-color", picture(640, 40, (2, 2), quality=5), 6, reduction=2)
    sound("a-wide-picture-of-averages-alone",
          picture(1280, 24, None, lambda every: [([0], 0, 0, 0, 11)] +
                  [([0], 0, 0, bit, bit - 1) for bit in range(11, 0, -1)], quality=10), 12)
    sound("the-averages-last",
          picture(32, 16, (2, 1), lambda every: [([0], 1, 63, 0, 1), ([0], 1, 63, 1, 0), (every, 0, 0, 0, 0)]), 3)
    sound("restarts", picture(40, 24, (2, 2), restart=2), 6)
    sound("restarts-with-fill-bytes", picture(40, 16, None, restart=1, fill=16), 6)
    sound("restarts-in-runs-of-blocks", picture(64, 16, None, restart=3, quality=30), 6, reduction=2)
    # Damage that changes nothing: each run of blocks counts a block more than its restart interval has.
    past = sound("a-run-of-blocks-past-a-restart", picture(64, 16, None, restart=3, quality=30, past=True), 6)
    assert past != picture(64, 16, None, restart=3, quality=30)
    sound("no-end", picture(17, 9, None, end=False), 6)
    seed("a-byte-short-of-room-for-rows", colour, short=True)
    seed("a-byte-short-of-room-for-scans", colour, scan_room=1)
    seed("room-for-a-scan", colour, scan_room=2)
    seed("room-for-some-scans", colour, scan_room=4)
    seed("room-for-more-scans", colour, scan_room=7)
    many = picture(16, 8, None, lambda every: [([0], 0, 0, 0, 0)] + [([0], k, k, 0, 0) for k in range(1, 20)] +
                   [([0], 20, 63, 0, 0)])
    sound("more-scans-than-are-decoded", many, MOST_SCANS, 21 - MOST_SCANS)
    # A baseline picture, which the JPEG reader reads from a file as it does
    # from a source.
    seed("baseline", picture(35, 18, (2, 2), marker=0xC0, made=False), reduction=2)
    # Corrupted files.
    places = jpeg_tool.segments_of(colour)
    scans = [place for place in places if place[1] == 0xDA]
    last = scans[-1][0] + 2 + scans[-1][2]
    seed("cut-short-in-its-last-scan", colour[:last + (len(colour) - last) // 2])
    seed("cut-short-in-its-first-scan", colour[:scans[0][0] + 2 + scans[0][2] + 3])
    seed("cut-short-in-a-scan-s-header", colour[:scans[2][0] + 5])
    seed("without-its-last-scans", colour[:scans[4][0]] + b"\xff\xd9")
    restarted = picture(40, 24, (2, 2), restart=2)
    marker_at = restarted.rindex(b"\xff\xd1")
    seed("a-wrong-restart-marker", restarted[:marker_at + 1] + b"\xd5" + restarted[marker_at + 2:])
    seed("a-restart-marker-left-out", restarted[:marker_at] + restarted[marker_at + 2:])
    tables = [place for place in places if place[1] == 0xC4]
    seed("a-table-left-out", colour[:tables[1][0]] + colour[tables[1][0] + 2 + tables[1][2]:])
    # Inverts the first byte of the last scan's data whose inversion makes the
    # picture unreadable after some rows.
    for offset in range(last, len(colour) - 2):
        changed = bytearray(colour)
        changed[offset] ^= 0xFF
        reading = read_jpeg(bytes(changed))
        if reading.status != "ok" and reading.rows:
            break
    else:
        raise AssertionError("no byte of the last scan spoils the picture when inverted")
    seed("a-byte-of-data-changed", bytes(changed))
    # A scan that refines a coefficient before any scan has given the
    # coefficient its first bits.
    seed("refined-before-its-first-bits",
         picture(16, 16, None, lambda every: [([0], 0, 0, 0, 0), ([0], 1, 63, 1, 0)]))
