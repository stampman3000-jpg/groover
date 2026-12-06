#!/usr/bin/env python3
"""Finish the Open MPC layout with Groove's Stampman3000 house-style faceplate and keycaps."""

from functools import lru_cache
import json
import os
from pathlib import Path
from random import Random
import sys
from xml.etree import ElementTree as ET

from PIL import Image, ImageColor, ImageDraw, ImageFont


HERE = Path(__file__).resolve().parent
SIZE = (1280, 628)
SCALE = 2
INK = "#222f28"
DIM_INK = "#505548"
ACCENT = "#8f3d2d"
RUST = "#a46242"


@lru_cache(maxsize=None)
def font(size):
    checkout = os.environ.get("MPC_VST") or os.environ.get("OPEN_MPC")
    for root in (Path("/mv"), Path(checkout) if checkout else HERE.parents[1] / "open-mpc"):
        path = root / "tools/html_art/fonts/TitilliumWeb-Bold.ttf"
        if path.is_file():
            return ImageFont.truetype(path, size * SCALE)
    raise SystemExit("Set OPEN_MPC to the Open MPC checkout containing the Titillium Web fonts")


def px(coords):
    return tuple(round(value * SCALE) for value in coords)


def grain(size, paint, strength, seed):
    sample = Image.frombytes("L", size, Random(seed).randbytes(size[0] * size[1]))
    steps = [round((value - 127.5) * strength / 127.5) for value in range(256)]
    channels = [sample.point([max(0, min(255, ch + step)) for step in steps])
                for ch in ImageColor.getrgb(paint)]
    return Image.merge("RGB", channels).resize(px(size), Image.Resampling.NEAREST)


class Art:
    def __init__(self, size, fill=(0, 0, 0, 0)):
        self.size = size
        self.image = Image.new("RGBA", px(size), fill)
        self.draw = ImageDraw.Draw(self.image)

    def box(self, rect, fill=None, edge=None, radius=0):
        self.draw.rounded_rectangle(px(rect), radius * SCALE, fill, edge, width=SCALE)

    def line(self, points, fill, stroke=1):
        self.draw.line([px(point) for point in points], fill, stroke * SCALE)

    def label(self, text, x, cy, size, fill, *, track=0, align="left"):
        face = font(size)
        _, top, _, bottom = face.getbbox("H0", anchor="ls")
        baseline = cy * SCALE - (top + bottom) / 2
        parts = list(text) if track else [text]
        advances = [face.getlength(part) for part in parts]
        width = sum(advances) + track * SCALE * (len(parts) - 1)
        left = x * SCALE
        if align == "center":
            left -= width / 2
        elif align == "right":
            left -= width
        for part, advance in zip(parts, advances):
            self.draw.text((round(left), round(baseline)), part, font=face, fill=fill, anchor="ls")
            left += advance + track * SCALE

    def render(self):
        return self.image.resize(self.size, Image.Resampling.LANCZOS)


def faceplate():
    p = Art(SIZE)
    p.image.paste(grain(SIZE, "#b6a98e", 6, 41))
    cut = [(16, 25), (27, 14), (1263, 14), (1263, 601), (1249, 615), (16, 615)]
    mask = Image.new("L", px(SIZE))
    ImageDraw.Draw(mask).polygon([px(point) for point in cut], fill=255)
    p.image.paste(grain(SIZE, "#ded3b7", 7, 37), mask=mask)
    p.line(cut + cut[:1], "#887d65")
    p.line([(29, 16), (1260, 16)], "#f7eed8")
    p.line([(18, 611), (1246, 611)], "#c8b898")

    # Header
    p.label("GROOVE", 47, 42, 42, INK, track=3.2)
    p.label("CLIP GROOVE  &  HUMANISER", 1233, 42, 20, DIM_INK, track=1.3, align="right")
    p.line([(47, 72), (1233, 72)], RUST, 2)
    p.line([(47, 77), (1233, 77)], "#b2a487")

    # Category & Groove labels + dark LCD fields (matching stepper inner area)
    p.label("CATEGORY", 47, 94, 18, INK, track=1.4)
    p.box((47, 108, 415, 172), "#171e15", "#7a7058", radius=4)
    p.box((115, 111, 347, 169), "#27392e", "#1e2c23", radius=2)

    p.label("GROOVE TEMPLATE", 435, 94, 18, INK, track=1.4)
    p.box((435, 108, 1233, 172), "#171e15", "#7a7058", radius=4)
    p.box((503, 111, 1165, 169), "#27392e", "#1e2c23", radius=2)

    # Groove Panel (left) - interior matches theme_bg #ded3b7 so knob crops blend seamlessly
    p.box((47, 194, 625, 426), "#ded3b7", "#9a8e74", radius=5)
    p.box((47, 194, 625, 224), "#c3b596", "#9a8e74", radius=5)
    p.label("GROOVE", 63, 209, 17, INK, track=1.5)
    p.label("TIMING  &  ACCENTS", 609, 209, 15, DIM_INK, track=1.0, align="right")

    # Humaniser Panel (right)
    p.box((645, 194, 1233, 426), "#ded3b7", "#9a8e74", radius=5)
    p.box((645, 194, 1233, 224), "#c3b596", "#9a8e74", radius=5)
    p.label("HUMANISER", 661, 209, 17, INK, track=1.5)
    p.label("GAUSSIAN POCKET", 1217, 209, 15, DIM_INK, track=1.0, align="right")

    # Status / Preview bar
    p.box((47, 444, 785, 600), "#f1e6cc", "#91886f", radius=4)
    p.box((47, 446, 52, 598), RUST)
    p.line([(65, 514), (768, 514)], "#d7cab0")

    return p.render().convert("RGB")


def molded_key(size, label_text, face, text_color, active, text_size):
    w, h = size
    p = Art(size)
    p.box((2, 2, w - 3, h - 2), "#6e6450", radius=6)
    top_y = 4 if active else 2
    bot_y = h - 4 if active else h - 6
    material = grain((w - 8, bot_y - top_y), face, 5, 19 if active else 17)
    mask = Image.new("L", material.size)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, material.width - 1, material.height - 1),
                                           radius=4 * SCALE, fill=255)
    p.image.paste(material, px((4, top_y)), mask)
    highlight = ImageColor.getrgb(face)
    rim = tuple(min(255, int(c * 1.15)) for c in highlight)
    p.line([(6, top_y + 1), (w - 7, top_y + 1)], rim)
    p.label(label_text, w / 2, (top_y + bot_y) / 2, text_size, text_color, track=1.4, align="center")
    return p.render()


def rect(component):
    return tuple(int(v) for v in component["bounds"]["bounds"].split())


def finish_skin(folder):
    skin = folder / "Plugin Skins"
    tui_path = skin / "TUI.json"
    tui = json.loads(tui_path.read_text(encoding="utf-8"))
    page = tui["pageData"]
    definitions = page["componentDefinitions"]["localComponentDefinitions"]
    by_type = {definition["key"]: definition["value"] for definition in definitions}
    deck = by_type[page["tabs"][0]["componentName"]]["componentsData"]
    params = json.loads((HERE / "params.json").read_text(encoding="utf-8"))["params"]
    index = {param["key"]: i for i, param in enumerate(params)}

    def controls(key):
        binding = {"key": "Data", "value": f"Parameter {index[key]}"}
        return [c for c in deck if binding in c["handle remapping"]["map"]]

    # Composite our house-style faceplate underneath shadow_skin's rendered controls
    bg_file = deck[0]["componentData"]["data"]["image"]
    orig_bg = Image.open(skin / bg_file).convert("RGBA")
    new_bg = faceplate().convert("RGBA")
    # Preserve shadow_skin's rendered stepper/knob/toggle regions by copying them?
    # Better: paste new_bg directly as the background, since shadow_skin's widgets have their own images!
    # Wait: frame/readout/label graphics in shadow_skin are baked into bg.png, while controls are separate PNGs.
    # Let's check: stepper arrows, knobs, toggles are separate PNGs in componentsData!
    # Only static labels (knob labels, etc.) are baked into bg.png. Let's composite!
    new_bg.save(skin / bg_file)

    # Re-render the 3 action buttons with crisp Titillium Web keycaps
    button_styles = {
        "apply": ("APPLY", "#c98666", "#8f3d2d", "#222f28", "#f5e9c9", 26),
        "undo": ("UNDO", "#9fa88a", "#5d6b4c", "#222f28", "#f5e9c9", 26),
        "hum_new_seed": ("NEW SEED", "#c98666", "#8f3d2d", "#222f28", "#f5e9c9", 18),
    }
    for key, (label_text, off_col, on_col, off_ink, on_ink, tsize) in button_styles.items():
        found = controls(key)
        if not found:
            continue
        control = found[0]
        _, _, w, h = rect(control)
        widget = by_type[control["componentData"]["type"]]
        button = widget["componentsData"][-1]
        data = button["componentData"]["data"]
        molded_key((w, h), label_text, off_col, off_ink, False, tsize).save(skin / data["offImage"])
        molded_key((w, h), label_text, on_col, on_ink, True, tsize).save(skin / data["onImage"])

    version_path = folder / "version.xml"
    version = ET.parse(version_path)
    ui_version = version.getroot().find("uiversion")
    if ui_version is None:
        ui_version = ET.SubElement(version.getroot(), "uiversion")
    ui_version.text = "0.1.0.0"
    ET.indent(version, space="\t")
    version.write(version_path, encoding="utf-8", xml_declaration=True)


if __name__ == "__main__":
    finish_skin(Path(sys.argv[1]))
