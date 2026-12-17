"""The seeds that the makers write, the versions they carry, and the zlib that compresses some of
them, shared by every target's module."""

from __future__ import annotations

import hashlib
import random
import re
import zlib
from pathlib import Path

# The repository, whose headers declare the versions that seeds carry; and the
# folder of the end-to-end tests, whose second readings some makers use.
REPOSITORY = Path(__file__).resolve().parents[3]
E2E = REPOSITORY / "tests" / "e2e"


def declared(header: str, name: str) -> int:
    """The value that a header in the repository declares for a constant
    (`inline constexpr std::uint16_t kName = 3;`), so that a seed carries
    the version that the code currently reads, not an older one."""
    match = re.search(r"\b" + name + r"\s*=\s*(\d+)\s*;", (REPOSITORY / header).read_text(encoding="utf-8"))
    assert match, f"{header} declares no {name}"
    return int(match.group(1))


TEXT = (
    "The lamp was lit before anyone had asked for it, and the harbour went on with its evening. "
    "Nobody on the quay looked up. The lamp was lit, and the harbour went on, and the evening with it. "
) * 3


# Every seed made so far: target, then name, then bytes.
SEEDS: dict[str, dict[str, bytes]] = {}


# The targets with a seed that zlib compressed, or that was made from such a
# seed, and whether the target whose seeds are being made is one.
COMPRESSED: set[str] = set()


usesZlib = False


def compressor(level: int = 9, strategy: int = zlib.Z_DEFAULT_STRATEGY, window: int = -15):
    """A compressor of zlib's: of a raw DEFLATE stream, or, with a window of 15, of one with zlib's header and
    trailer. Seeds are compressed with this and nothing else, so that the script knows which are."""
    global usesZlib
    usesZlib = True
    return zlib.compressobj(level, zlib.DEFLATED, window, 8, strategy)


def deflate(data: bytes, level: int = 9, strategy: int = zlib.Z_DEFAULT_STRATEGY, window: int = -15) -> bytes:
    """`data` as a raw DEFLATE stream, with no header or trailer."""
    made = compressor(level, strategy, window)
    return made.compress(data) + made.flush()


# What sample_streams() returns with the zlib that the kept seeds were
# compressed with, which is version 1.2.12 as macOS has it. To move the seeds
# to another zlib, for example once macOS has a newer one that compresses in
# another way, set this to what sample_streams() returns with that zlib, run
# the script with it, and commit the seeds that it writes.
SAMPLE = "909487a53e31720528cdaf8e9e1c5a06e8de309e7dc67047c60208da489d60fa"


def sample_streams() -> str:
    """A checksum of what this Python's zlib compresses a few samples to: text, runs of one byte, and bytes that do
    not compress, with each way of compressing that the seeds use."""
    noise = random.Random(1).randbytes(40000)
    samples = [TEXT.encode() * 20, b"".join(bytes([i % 7]) * (i % 300) for i in range(400)), noise,
               bytes(byte & 15 for byte in noise)]
    digest = hashlib.sha256()
    for sample in samples:
        for level, strategy in ((9, zlib.Z_DEFAULT_STRATEGY), (9, zlib.Z_FIXED), (0, zlib.Z_DEFAULT_STRATEGY)):
            digest.update(deflate(sample, level, strategy))
    return digest.hexdigest()


def write(target: str, name: str, data: bytes) -> None:
    seeds = SEEDS.setdefault(target, {})
    assert name not in seeds, f"two seeds of {target} have the name {name}"
    seeds[name] = data
    if usesZlib:
        COMPRESSED.add(target)


def made_for(target: str) -> list[tuple[str, bytes]]:
    """The seeds made for a target so far, in the order of their names, to make another target's from."""
    global usesZlib
    assert target in SEEDS, f"tests/fuzz/targets.txt must list {target} before a target whose seeds are made from its"
    usesZlib = usesZlib or target in COMPRESSED
    return sorted(SEEDS[target].items())
