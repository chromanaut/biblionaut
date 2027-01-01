"""The code that every target's module shares: the collection of seeds, the
format versions that seeds carry, and the zlib that compresses some seeds."""

from __future__ import annotations

import hashlib
import random
import re
import zlib
from pathlib import Path

# The repository, whose headers declare the format versions that seeds carry,
# and the folder of the end-to-end tests, whose tools build the files in some
# seeds.
REPOSITORY = Path(__file__).resolve().parents[3]
E2E = REPOSITORY / "tests" / "e2e"


def declared(header: str, name: str) -> int:
    """Returns the value that a header in the repository declares for a constant
    (`inline constexpr std::uint16_t kName = 3;`). A seed that uses it always
    carries the version that the code reads."""
    match = re.search(r"\b" + name + r"\s*=\s*(\d+)\s*;", (REPOSITORY / header).read_text(encoding="utf-8"))
    assert match, f"{header} declares no {name}"
    return int(match.group(1))


TEXT = (
    "The lamp was lit before anyone had asked for it, and the harbour went on with its evening. "
    "Nobody on the quay looked up. The lamp was lit, and the harbour went on, and the evening with it. "
) * 3


# Every seed made so far: target, then name, then bytes.
SEEDS: dict[str, dict[str, bytes]] = {}


# The targets that have a compressed seed, or a seed made from a compressed one.
COMPRESSED: set[str] = set()


# Whether the target whose seeds are being made belongs in COMPRESSED.
usesZlib = False


def compressor(level: int = 9, strategy: int = zlib.Z_DEFAULT_STRATEGY, window: int = -15):
    """Returns a zlib compressor that writes a raw DEFLATE stream, or, with a
    window of 15, a stream with zlib's header and trailer. Compress seeds only
    with this function, because it also records which targets have compressed
    seeds."""
    global usesZlib
    usesZlib = True
    return zlib.compressobj(level, zlib.DEFLATED, window, 8, strategy)


def deflate(data: bytes, level: int = 9, strategy: int = zlib.Z_DEFAULT_STRATEGY, window: int = -15) -> bytes:
    """Returns `data`, compressed with compressor()."""
    made = compressor(level, strategy, window)
    return made.compress(data) + made.flush()


# The result of sample_streams() with the zlib that compressed the kept seeds:
# version 1.2.12, as macOS has it. To change to another zlib, for example when
# macOS has one that compresses differently, set this to the result of
# sample_streams() with that zlib, run make_seeds.py with it, and commit the
# seeds that the script writes.
SAMPLE = "909487a53e31720528cdaf8e9e1c5a06e8de309e7dc67047c60208da489d60fa"


def sample_streams() -> str:
    """Returns a checksum of a few samples that this Python's zlib compressed:
    text, runs of one byte, and bytes that do not compress. It compresses each
    sample with each level and strategy that the seeds use."""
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
    """Returns the seeds made for `target` so far, sorted by name, so that
    another target's module can make seeds from them."""
    global usesZlib
    assert target in SEEDS, f"tests/fuzz/targets.txt must list {target} before a target whose seeds are made from its"
    usesZlib = usesZlib or target in COMPRESSED
    return sorted(SEEDS[target].items())
