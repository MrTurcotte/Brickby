#!/usr/bin/env python3
"""Check generated geometry, Transfer markup and the static framebuffer asset."""
from html.parser import HTMLParser
from pathlib import Path
import runpy
import unittest
import xml.etree.ElementTree as ET
import zlib

B = runpy.run_path(str(Path(__file__).resolve().parents[1] / "generate.py"))


class Images(HTMLParser):
    def __init__(self, page):
        super().__init__()
        self.brand = []
        self.feed(page)

    def handle_starttag(self, tag, attrs):
        item = dict(attrs)
        if tag == "img" and item.get("src") == "/web/mark.svg":
            self.brand.append(item)


class Atomic(unittest.TestCase):
    def test_web_derivations_and_geometry(self):
        master = B["master"]()
        assets = B["web"](master)
        for path, data in assets.items():
            self.assertEqual(path.read_bytes(), data)
            derived = ET.fromstring(data)
            actual = [(node.get("id"), node.get("d"), node.get("transform"), node.get("fill-rule"))
                      for node in derived.iter() if node.tag.endswith("path")]
            base = master if path.name == "mark.svg" else master.find(".//*[@id='atomic-dpad']")
            expected = [(node.get("id"), node.get("d"), node.get("transform"), node.get("fill-rule"))
                        for node in base.iter() if node.tag.endswith("path")]
            self.assertEqual(actual, expected)
            color = B["PURPLE"] if path.name == "watermark.svg" else B["GOLD"]
            self.assertIn(color.encode(), data)
            self.assertNotIn(b"ChaOS", data)
        self.assertEqual(ET.fromstring(assets[B["WEB"] / "mark.svg"]).get("viewBox"), "0 0 450 150")

    def test_web_entry_points_and_protocol(self):
        web = B["WEB"]
        page = (web / "index.html").read_text()
        logos = Images(page).brand
        self.assertEqual(len(logos), 2)
        self.assertTrue(all(int(i["width"]) == 3 * int(i["height"]) for i in logos))
        css = (web / "app.css").read_text()
        self.assertIn("url(/web/watermark.svg)", css)
        self.assertIn("--ground: #000", css)
        js = (web / "app.js").read_text()
        self.assertIn("confirm('Brickby uses '", js)
        self.assertIn("e.chaos", js)
        self.assertNotIn("confirm('ChaOS", js)

    def test_static_render(self):
        packed, panel = B["splash"](B["master"]())
        self.assertEqual(B["SPLASH"].read_bytes(), packed)
        width, height = B["ART"]
        pixels = zlib.decompress(packed)
        self.assertEqual(len(pixels), width * height * 4)
        self.assertEqual(set(pixels[3::4]), {255})
        self.assertEqual(panel.size, (1024, 768))
        self.assertEqual(panel.getpixel((0, 0)), (0, 0, 0))
        self.assertIn((243, 182, 31), {rgb for _, rgb in panel.getcolors(panel.width * panel.height)})


if __name__ == "__main__":
    unittest.main(verbosity=2)
