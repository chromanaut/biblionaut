"""Tests the packer of custom reading fonts with the stock fonts, and the check
of a fonts image that the firmware build makes before it flashes the image.
"""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

PACKER, ASSETS, STOCK, CMAKE = sys.argv[1:]
ROOT = Path(__file__).resolve().parents[2]
PRESETS = ROOT / "tools/font/presets"


def run(*args, error=None):
    result = subprocess.run(args, capture_output=True, text=True)
    if error is None:
        assert result.returncode == 0, result.stdout + result.stderr
    else:
        assert result.returncode != 0 and error in result.stderr, result.stderr


def check(image, pins, output, error=None):
    run(CMAKE, f"-DIMAGE={image}", f"-DCHECKSUMS={pins}", f"-DOUT={output}",
        f"-DPYTHON={sys.executable}", "-DPARTITION_BYTES=0xe00000", "-DREQUIRE_BUILTINS=ON",
        "-P", ROOT / "app/firmware/fonts_image.cmake", error=error)


with tempfile.TemporaryDirectory(prefix="reading fonts ") as tmp:
    folder = Path(tmp)
    preset = folder / "custom.preset"
    command = [PACKER, "--reading", preset, PRESETS, ASSETS, folder]
    lines = ["family serif Test Serif"]
    # Use the four sans files as the serif family. Their checksums and the
    # family's name must change together, and every other slot must stay the
    # same.
    for style, suffix in zip(["regular", "bold", "italic", "bold-italic"], ["Regular", "Bold", "Italic", "BoldItalic"]):
        name = f"test file {suffix}.ttf"
        shutil.copyfile(Path(ASSETS) / f"noto/NotoSans-{suffix}.ttf", folder / name)
        lines.append(f"serif {style} {name}")
    preset.write_text("\n".join(lines))
    run(*command)
    image = folder / "fonts.bin"
    update = folder / "fonts-update.bin"
    pins = folder / "fonts.crc"
    default = PRESETS / "builtin.crc"
    stock = (Path(STOCK) / "fonts.bin").read_bytes()
    data = image.read_bytes()
    assert data[:13 * 1024 * 1024] == update.read_bytes()
    assert data[12 * 65536:80 * 65536] == stock[12 * 65536:80 * 65536]
    assert b"Test Serif" in data[:12 * 65536] and b"Noto Sans" in data[:12 * 65536]
    expected = default.read_text().splitlines()
    expected[0], expected[3:6] = expected[1], expected[6:9]
    assert pins.read_text().splitlines() == expected
    staged = folder / "flash.bin"
    for source in (image, update):
        check(source, pins, staged)
        assert staged.read_bytes() == source.read_bytes()
    check(image, default, staged, "does not match")
    check(Path(STOCK) / "fonts.bin", pins, staged, "does not match")
    assert staged.read_bytes() == update.read_bytes()

    damaged = folder / "damaged.bin"
    for offset, message in [(80 * 65536 + 4, "directory"), (81 * 65536 + 20, "measurements"),
                            (81 * 65536 + 28000, "does not match")]:
        changed = bytearray(data)
        changed[offset] ^= 1
        damaged.write_bytes(changed)
        check(damaged, pins, staged, message)

    for content, message in [
        (lines[:-1], "bold-italic"),
        (lines + ["family serif Another"], "only one family"),
        (lines + ["mono regular a.ttf"], "only named"),
        (lines + [lines[1]], "already"),
        (["family serif Noto Sans", *lines[1:]], "different name"),
    ]:
        preset.write_text("\n".join(content))
        run(*command, error=message)
