#!/usr/bin/env python3
"""Rasterize the native shelf masters with Brickby's theme colors."""

import argparse
from pathlib import Path
import re
import subprocess
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "branding/shelves"
CARDS = ROOT / "frontend/res/cards"
NS = "{http://www.w3.org/2000/svg}"
SIZE = "384"
RENDERER_VERSION = "2.63.4"
THEMES = {
    "brickby-signature": ("BRICKBY_GOLD", "BRICKBY_PURPLE"),
    "brickby-light": ("BRICKBY_LIGHT_GOLD", "BRICKBY_LIGHT_PURPLE"),
    "space-hunter": ("SPACE_HUNTER_ORANGE", "SPACE_HUNTER_RED"),
}
PAINT_ATTRIBUTES = ("fill", "stroke")
SVG_SHAPES = {"svg", "title", "g", "path", "rect", "circle"}


def artwork_names():
    config = ROOT / "frontend/config/systems.cfg"
    records = [line.split("|") for line in config.read_text().splitlines() if line.startswith("sys|")]
    return [row[5] for row in records] + ["FAVORITES.png", "RECENT.png", "MUSE.png"]


def palette():
    header = (ROOT / "frontend/src/theme.h").read_text()
    colors = dict(re.findall(r"(?m)^#define\s+(\w+)\s+0x([0-9A-F]{6})u\s*$", header))
    return {theme: tuple("#" + colors[token] for token in tokens) for theme, tokens in THEMES.items()}


def raster(source, colors, signature):
    root = ET.fromstring(source)
    if root.tag != NS + "svg" or root.get("viewBox") != f"0 0 {SIZE} {SIZE}":
        raise ValueError("invalid master viewBox")
    paints = dict(zip(signature, colors))
    for element in root.iter():
        if not element.tag.startswith(NS) or element.tag[len(NS):] not in SVG_SHAPES:
            raise ValueError("expected a self-contained SVG shape")
        for attr, value in element.attrib.items():
            if attr in PAINT_ATTRIBUTES:
                if value != "none" and value not in paints:
                    raise ValueError(f"paint outside Signature palette: {value}")
                element.set(attr, paints.get(value, value))
            elif attr not in {
                "viewBox", "fill-rule", "stroke-width", "stroke-linecap",
                "stroke-linejoin", "d", "transform", "x", "y", "width",
                "height", "rx", "ry", "cx", "cy", "r",
            }:
                raise ValueError(f"unsupported SVG attribute: {attr}")
    return subprocess.run(
        ["rsvg-convert", "--width", SIZE, "--height", SIZE],
        input=ET.tostring(root, encoding="utf-8"), capture_output=True, check=True,
    ).stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify existing assets without changing them")
    args = parser.parse_args()
    version = subprocess.check_output(["rsvg-convert", "--version"], text=True).splitlines()[0]
    if version != f"rsvg-convert version {RENDERER_VERSION}":
        raise SystemExit(f"expected rsvg-convert {RENDERER_VERSION}, got {version}")
    pngs = artwork_names()
    if len(set(pngs)) != 17:
        raise SystemExit("expected 17 unique shelf entries")
    masters = {name: (SOURCE / Path(name).with_suffix(".svg")) for name in pngs}
    if set(SOURCE.glob("*.svg")) != set(masters.values()):
        raise SystemExit("shelf master inventory differs from shelf configuration")
    colors = palette()
    signature = colors["brickby-signature"]
    for theme, paints in colors.items():
        directory = CARDS / theme
        if args.check and (
            not directory.is_dir() or {entry.name for entry in directory.iterdir()} != set(pngs)
        ):
            raise SystemExit(f"unexpected derivative inventory: {directory.relative_to(ROOT)}")
        if not args.check:
            directory.mkdir(parents=True, exist_ok=True)
        size = 0
        for name, master in masters.items():
            target = directory / name
            data = raster(master.read_bytes(), paints, signature)
            if args.check:
                if target.read_bytes() != data:
                    raise SystemExit(f"stale shelf PNG: {target.relative_to(ROOT)}")
            else:
                target.write_bytes(data)
            size += len(data)
        print(f"{theme}: {len(pngs)} PNGs, {size} bytes")


if __name__ == "__main__":
    ET.register_namespace("", NS[1:-1])
    main()
