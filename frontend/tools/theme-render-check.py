#!/usr/bin/env python3
"""Check the real launcher renderer and startup settings in a sandbox shelf."""

import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from PIL import Image


FRONTEND = Path(__file__).resolve().parents[1]
THEMES = {
    "brickby-signature": ((243, 182, 31), (54, 1, 63)),
    "brickby-light": ((214, 188, 133), (127, 90, 131)),
    "space-hunter": ((98, 230, 107), (166, 33, 40)),
}


def setting(root, key, value):
    db = sqlite3.connect(root / "userdata/tortos.db")
    try:
        with db:
            db.execute("INSERT OR REPLACE INTO settings VALUES (?, ?)", (key, value))
    finally:
        db.close()


def capture(binary, root, screen="systems", shelf=0):
    png = root / "shelf.png"
    env = os.environ | {
        "TORTOS_ROOT": str(root),
        "TORTOS_CARD": str(root / "card"),
        "TORTOS_ROMS": str(root / "roms"),
        "TORTOS_USERDATA": str(root / "userdata"),
        "TORTOS_SHARED": str(root / "shared"),
        "TORTOS_FONT": str(FRONTEND / "res/fonts/menu.ttf"),
        "SDL_VIDEODRIVER": "offscreen",
        "SDL_AUDIODRIVER": "dummy",
    }
    run = subprocess.run(
        [binary, "--shot", png, "--screen", screen, "--sys", str(shelf)],
        env=env, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, timeout=20,
    )
    assert run.returncode == 0 and f"[{screen}]" in run.stdout, run.stdout
    with Image.open(png) as image:
        assert image.size == (1024, 768), image.size
        return image.convert("RGB")


def check_console(image, vertical, palette, selected=0):
    column = [(54, y) for y in (300, 328, 356)]
    row = [(x, 688) for x in (484, 512, 540)]
    active, inactive = (column, row) if vertical else (row, column)
    assert [image.getpixel(point) for point in active] == [
        palette[0 if i == selected else 1] for i in range(3)
    ]
    assert all(image.getpixel(point) == (0, 0, 0) for point in inactive)


def check_artwork_lookup(binary, root):
    center = (512, 328)
    classic = (15, 116, 219)
    fancy = (231, 65, 168)
    colors = {
        "classic": classic,
        "fancy": fancy,
        "brickby-signature": (44, 160, 90),
        "brickby-light": (80, 152, 222),
        "space-hunter": (235, 115, 44),
    }
    for theme, color in colors.items():
        asset = root / "cards" / theme / "NES.png"
        asset.parent.mkdir(parents=True)
        Image.new("RGB", (384, 384), color).save(asset)

    for theme in THEMES:
        setting(root, "cards", theme)
        assert capture(binary, root).getpixel(center) == colors[theme]
        asset = root / "cards" / theme / "NES.png"
        asset.unlink()
        assert capture(binary, root).getpixel(center) == fancy

    fancy_asset = root / "cards/fancy/NES.png"
    fancy_asset.unlink()
    for theme in THEMES:
        setting(root, "cards", theme)
        assert capture(binary, root).getpixel(center) == classic

    setting(root, "cards", "brickby-signature")
    (root / "cards/classic/NES.png").unlink()
    fallback = capture(binary, root)
    assert fallback.crop((118, 118, 906, 538)).getbbox(), "expected generated artwork"


def main(binary):
    with tempfile.TemporaryDirectory(prefix="brickby-theme-render-") as scratch:
        root = Path(scratch)
        for path in ("roms/NES/Fixture.nes", "roms/Game Boy/Fixture.gb",
                     "card/Music/Fixture/First/Track.wav", "card/Music/Fixture/Second/Track.wav"):
            file = root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.touch()
        for name in ("userdata", "shared"):
            (root / name).mkdir()
        (root / "systems.cfg").write_bytes((FRONTEND / "config/systems.cfg").read_bytes())

        signature = THEMES["brickby-signature"]
        check_console(capture(binary, root), True, signature)
        check_console(capture(binary, root, shelf=1), True, signature, selected=1)

        for name, palette in THEMES.items():
            setting(root, "cards", name)
            for direction in ("horizontal", "vertical"):
                setting(root, "brickby.cards_dir", direction)
                check_console(capture(binary, root), direction == "vertical", palette)

        setting(root, "cards", "brickby-signature")
        for direction in ("vertical", "horizontal"):
            setting(root, "brickby.cards_dir", direction)
            split = capture(binary, root, "games")
            assert split.getpixel((34, 145)) == signature[0]
            assert split.getpixel((484, 688)) == (0, 0, 0)
            muse = capture(binary, root, "games", shelf=2)
            assert muse.getpixel((34, 145)) != signature[0]
            # Existing rails are translucent. Compare the gold active segment
            # with an inactive point rather than relying on blended pixels.
            rail = ((25, 180), (25, 640)) if direction == "vertical" else ((400, 741), (800, 741))
            assert muse.getpixel(rail[0])[0] > muse.getpixel(rail[1])[0] + 80

        setting(root, "cards", "classic")
        setting(root, "cards_dir", "vertical")
        legacy = capture(binary, root)
        assert legacy.getpixel((25, 640))[0] > legacy.getpixel((25, 180))[0] + 80
        check_artwork_lookup(binary, root)
    print("PASS: fresh and saved directions, split games, Muse rails, legacy rails, native artwork and fallbacks")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(strict=True))
