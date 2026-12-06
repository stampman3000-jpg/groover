#!/usr/bin/env python3
"""Render Groover's sleek night-mode hardware skin, machined encoders, LED toggles, and backlit keys."""

from functools import lru_cache
import json
import math
import os
from pathlib import Path
from random import Random
import sys
from xml.etree import ElementTree as ET

from PIL import Image, ImageColor, ImageDraw, ImageFont


HERE = Path(__file__).resolve().parent
SIZE = (1280, 628)
SCALE = 2

CHASSIS = "#0c0e12"
DECK = "#13161b"
PANEL = "#181c22"
PANEL_HEAD = "#1e232b"
BORDER_DARK = "#090b0e"
BORDER_HI = "#29303b"
LCD_BG = "#0b1015"
LCD_BORDER = "#06080b"
INK = "#e6ecf2"
DIM_INK = "#7c8796"
CYAN = "#68dcff"
CYAN_DIM = "#2b5e70"


@lru_cache(maxsize=None)
def font(size, weight="Bold"):
    checkout = os.environ.get("MPC_VST") or os.environ.get("OPEN_MPC")
    for root in (Path("/mv"), Path(checkout) if checkout else HERE.parents[1] / "open-mpc"):
        path = root / f"tools/html_art/fonts/TitilliumWeb-{weight}.ttf"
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

    def box(self, rect, fill=None, edge=None, radius=0, width=1):
        self.draw.rounded_rectangle(px(rect), radius * SCALE, fill, edge, width=width * SCALE)

    def line(self, points, fill, stroke=1):
        self.draw.line([px(point) for point in points], fill, stroke * SCALE)

    def label(self, text, x, cy, size, fill, *, track=0, align="left", weight="Bold"):
        face = font(size, weight)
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


def draw_oled_well(p, rect):
    x0, y0, x1, y1 = rect
    # Recessed dark bezel with subtle bottom-lip light catch
    p.box((x0, y0, x1, y1), LCD_BORDER, "#252c36", radius=4)
    p.box((x0 + 2, y0 + 2, x1 - 2, y1 - 2), LCD_BG, "#141d26", radius=3)
    # Subtle OLED scanlines
    for y in range(y0 + 5, y1 - 3, 3):
        p.line([(x0 + 4, y), (x1 - 4, y)], "#0e151c", 1)
    # Top inner shadow
    p.line([(x0 + 4, y0 + 3), (x1 - 4, y0 + 3)], "#05070a", 1)


def faceplate():
    p = Art(SIZE)
    # Outer obsidian frame
    p.image.paste(grain(SIZE, CHASSIS, 3, 11))

    # Main anodized dark graphite deck
    deck_rect = (12, 12, 1268, 616)
    mask = Image.new("L", px(SIZE))
    ImageDraw.Draw(mask).rounded_rectangle(px(deck_rect), 8 * SCALE, fill=255)
    p.image.paste(grain(SIZE, DECK, 4, 23), mask=mask)
    p.box(deck_rect, None, "#232933", radius=8)
    p.line([(20, 13), (1260, 13)], "#2d3440")

    # Header bar
    p.box((47, 30, 52, 54), CYAN)
    p.label("GROOVER", 64, 42, 34, INK, track=4.0)
    p.label("TIMING  &  HUMANISE  ENGINE", 1233, 42, 17, DIM_INK, track=1.8, align="right", weight="SemiBold")
    p.line([(47, 70), (1233, 70)], "#232933", 1)
    p.line([(47, 71), (1233, 71)], "#090b0e", 1)

    # Category & Groove OLED wells
    p.label("CATEGORY", 47, 92, 15, DIM_INK, track=2.0, weight="SemiBold")
    draw_oled_well(p, (47, 108, 415, 172))

    p.label("GROOVE TEMPLATE", 435, 92, 15, DIM_INK, track=2.0, weight="SemiBold")
    draw_oled_well(p, (435, 108, 1095, 172))
    p.label("LIBRARY", 1171, 92, 15, DIM_INK, track=2.0, align="center", weight="SemiBold")

    # Groove Panel (left) — interior exact PANEL (#181c22) so encoder frames blend seamlessly
    for rect, title, sub in (
        ((47, 192, 625, 426), "GROOVE", "TEMPLATE DEPTH"),
        ((645, 192, 1233, 426), "HUMANISER", "GAUSSIAN POCKET"),
    ):
        x0, y0, x1, y1 = rect
        p.box((x0, y0 + 2, x1, y1 + 2), "#080a0d", radius=6)
        p.box(rect, PANEL, "#262d38", radius=6)
        # Subtle top header band
        p.box((x0 + 1, y0 + 1, x1 - 1, y0 + 30), PANEL_HEAD, radius=5)
        p.line([(x0 + 1, y0 + 30), (x1 - 1, y0 + 30)], "#262d38", 1)
        p.line([(x0 + 6, y0 + 1), (x1 - 6, y0 + 1)], "#313946", 1)
        p.box((x0 + 14, y0 + 10, x0 + 17, y0 + 21), CYAN)
        p.label(title, x0 + 26, y0 + 15, 15, INK, track=2.2)
        p.label(sub, x1 - 16, y0 + 15, 13, DIM_INK, track=1.4, align="right", weight="SemiBold")

    # Status / Preview OLED bar (bottom left)
    draw_oled_well(p, (47, 446, 785, 600))
    p.box((50, 452, 52, 594), CYAN)
    p.line([(65, 514), (770, 514)], "#16202a", 1)

    # Subtle recessed transport deck behind APPLY / UNDO
    p.box((801, 446, 1233, 600), PANEL, "#262d38", radius=6)
    p.line([(807, 447), (1227, 447)], "#313946", 1)

    return p.render().convert("RGB")


def faceplate_wav():
    p = Art(SIZE)
    p.image.paste(grain(SIZE, CHASSIS, 3, 11))

    deck_rect = (12, 12, 1268, 616)
    mask = Image.new("L", px(SIZE))
    ImageDraw.Draw(mask).rounded_rectangle(px(deck_rect), 8 * SCALE, fill=255)
    p.image.paste(grain(SIZE, DECK, 4, 23), mask=mask)
    p.box(deck_rect, None, "#232933", radius=8)
    p.line([(20, 13), (1260, 13)], "#2d3440")

    # Header bar
    p.box((47, 30, 52, 54), CYAN)
    p.label("GROOVER", 64, 42, 34, INK, track=4.0)
    p.label("WAV  BREAK  EXTRACTOR", 1233, 42, 17, DIM_INK, track=1.8, align="right", weight="SemiBold")
    p.line([(47, 70), (1233, 70)], "#232933", 1)
    p.line([(47, 71), (1233, 71)], "#090b0e", 1)

    # Folder & WAV file OLED wells
    p.label("FOLDER", 47, 92, 15, DIM_INK, track=2.0, weight="SemiBold")
    draw_oled_well(p, (47, 108, 415, 172))
    p.label("WAV FILE", 435, 92, 15, DIM_INK, track=2.0, weight="SemiBold")
    draw_oled_well(p, (435, 108, 1095, 172))
    p.label("LIBRARY", 1171, 92, 15, DIM_INK, track=2.0, align="center", weight="SemiBold")

    # Left Panel: Tempo & Bars; Right Panel: Extract Action
    for rect_box, title, sub in (
        ((47, 192, 625, 426), "TEMPO & LENGTH", "AUTO OR OVERRIDE"),
        ((645, 192, 1233, 426), "EXTRACT GROOVE", "SAVES TO GROOVER/"),
    ):
        x0, y0, x1, y1 = rect_box
        p.box((x0, y0 + 2, x1, y1 + 2), "#080a0d", radius=6)
        p.box(rect_box, PANEL, "#262d38", radius=6)
        p.box((x0 + 1, y0 + 1, x1 - 1, y0 + 30), PANEL_HEAD, radius=5)
        p.line([(x0 + 1, y0 + 30), (x1 - 1, y0 + 30)], "#262d38", 1)
        p.line([(x0 + 6, y0 + 1), (x1 - 6, y0 + 1)], "#313946", 1)
        p.box((x0 + 14, y0 + 10, x0 + 17, y0 + 21), CYAN)
        p.label(title, x0 + 26, y0 + 15, 15, INK, track=2.2)
        p.label(sub, x1 - 16, y0 + 15, 13, DIM_INK, track=1.4, align="right", weight="SemiBold")

    p.label("EXTRACTED TEMPLATE APPEARS UNDER  OTHER/USER", 939, 396, 13, DIM_INK, track=1.2, align="center", weight="SemiBold")

    # Full-width Status / Detail OLED bar (bottom)
    draw_oled_well(p, (47, 446, 1233, 600))
    p.box((50, 452, 52, 594), CYAN)
    p.line([(65, 514), (1216, 514)], "#16202a", 1)

    return p.render().convert("RGB")


def render_encoder_strip(frame_size, frames=128):
    """Render a machined dark hardware encoder filmstrip with knurled edge, white indicator, and pale cyan LED ring."""
    s = frame_size
    ss = 2  # 2x supersampling
    S = s * ss
    cx = cy = S / 2.0
    r_outer = S * 0.455
    r_cap = S * 0.345
    r_top = S * 0.285

    bg_rgb = ImageColor.getrgb(PANEL)

    # Pre-render static base (panel bg + unlit LED track + tick marks + drop shadow)
    base = Image.new("RGBA", (S, S), bg_rgb + (255,))
    bd = ImageDraw.Draw(base)

    # Tick marks at min (135 deg), center (270 deg), max (45 deg) in PIL arc coords (0=3 o'clock, CW)
    for deg in (135, 270, 405):
        rad = math.radians(deg)
        p0 = (cx + math.cos(rad) * (r_outer + 1), cy + math.sin(rad) * (r_outer + 1))
        p1 = (cx + math.cos(rad) * (r_outer + 5), cy + math.sin(rad) * (r_outer + 5))
        bd.line([p0, p1], fill="#4b5565", width=2)

    # Unlit LED ring track (135° to 405° CW = 270° sweep)
    arc_box = [cx - r_outer, cy - r_outer, cx + r_outer, cy + r_outer]
    bd.arc(arc_box, start=135, end=405, fill="#242b35", width=5)

    # Drop shadow under machined knob cap
    sh_box = [cx - r_cap - 2, cy - r_cap + 4, cx + r_cap + 2, cy + r_cap + 8]
    bd.ellipse(sh_box, fill=(6, 8, 11, 210))

    # Knurled outer rim (36 subtle flutes)
    knurl_box = [cx - r_cap, cy - r_cap, cx + r_cap, cy + r_cap]
    bd.ellipse(knurl_box, fill="#191d23", outline="#0c0e12", width=2)
    for k in range(36):
        a = math.radians(k * 10)
        x0 = cx + math.cos(a) * (r_top + 1)
        y0 = cy + math.sin(a) * (r_top + 1)
        x1 = cx + math.cos(a) * (r_cap - 1)
        y1 = cy + math.sin(a) * (r_cap - 1)
        col = "#2b323d" if k % 2 == 0 else "#101318"
        bd.line([(x0, y0), (x1, y1)], fill=col, width=2)

    # Brushed top cap with subtle top-lit shading
    top_box = [cx - r_top, cy - r_top, cx + r_top, cy + r_top]
    bd.ellipse(top_box, fill="#252b34", outline="#3c4553", width=2)
    inner_box = [cx - r_top + 4, cy - r_top + 4, cx + r_top - 4, cy + r_top - 4]
    bd.ellipse(inner_box, fill="#1f242c")
    # Subtle top specular arc on cap
    bd.arc([cx - r_top + 2, cy - r_top + 2, cx + r_top - 2, cy + r_top - 2],
           start=205, end=335, fill="#495464", width=2)

    strip = Image.new("RGB", (s, s * frames), bg_rgb)
    for f in range(frames):
        t = f / (frames - 1)
        angle_deg = 135.0 + t * 270.0
        frame = base.copy()
        d = ImageDraw.Draw(frame)

        # Pale cyan LED value arc + soft glow
        if t > 0.005:
            d.arc([cx - r_outer - 1, cy - r_outer - 1, cx + r_outer + 1, cy + r_outer + 1],
                  start=135, end=angle_deg, fill=(38, 102, 124, 150), width=9)
            d.arc(arc_box, start=135, end=angle_deg, fill=CYAN, width=5)

        # Fine white indicator line on the machined cap
        rad = math.radians(angle_deg)
        ix0 = cx + math.cos(rad) * (r_top * 0.25)
        iy0 = cy + math.sin(rad) * (r_top * 0.25)
        ix1 = cx + math.cos(rad) * (r_top * 0.90)
        iy1 = cy + math.sin(rad) * (r_top * 0.90)
        d.line([(ix0, iy0), (ix1, iy1)], fill="#f4f8fc", width=4)

        small = frame.resize((s, s), Image.Resampling.LANCZOS).convert("RGB")
        strip.paste(small, (0, f * s))
    return strip


def hardware_button(size, label_text, led_off, led_on, active, text_size, bg=PANEL):
    """Render a matte tactile hardware rubber keycap with backlit LED bar."""
    w, h = size
    p = Art(size, fill=ImageColor.getrgb(bg) + (255,))
    # Recessed housing well
    p.box((1, 1, w - 2, h - 2), "#090b0e", "#262d38", radius=6)
    top_y = 5 if active else 3
    bot_y = h - 4 if active else h - 6
    body_col = "#242b35" if active else "#1b2028"
    edge_col = "#3a4454" if active else "#2e3643"
    p.box((4, top_y, w - 5, bot_y), body_col, edge_col, radius=5)
    # Top specular edge
    p.line([(8, top_y + 1), (w - 9, top_y + 1)], "#434e60" if active else "#353e4c", 1)

    # Horizontal backlit LED bar near top of keycap
    bar_w = min(46, w // 3)
    bx0 = (w - bar_w) / 2
    by0 = top_y + 7
    led_col = led_on if active else led_off
    if active:
        p.box((bx0 - 3, by0 - 2, bx0 + bar_w + 3, by0 + 5), "#1c4a5c", radius=3)
    p.box((bx0, by0, bx0 + bar_w, by0 + 3), led_col, radius=2)

    text_col = "#ffffff" if active else INK
    p.label(label_text, w / 2, (top_y + bot_y) / 2 + 5, text_size, text_col, track=2.0, align="center")
    return p.render().convert("RGB")


def hardware_arrow(size, direction, active):
    """Render a sleek dark tactile stepper arrow button with a crisp chevron."""
    w, h = size
    p = Art(size, fill=ImageColor.getrgb(LCD_BORDER) + (255,))
    p.box((2, 2, w - 3, h - 3), "#232a34" if active else "#181d24",
          "#3c4859" if active else "#2a313d", radius=4)
    p.line([(6, 3), (w - 7, 3)], "#3c4859" if active else "#2d3542", 1)
    cx, cy = w / 2, h / 2
    dx = 6 if direction == "next" else -6
    pts = [(cx - dx, cy - 10), (cx + dx, cy), (cx - dx, cy + 10)]
    p.line(pts, CYAN if active else "#cfd8e3", stroke=3)
    return p.render().convert("RGB")


def hardware_led_toggle(size, active):
    """Render a machined recessed LED toggle indicator (53x29)."""
    w, h = size
    p = Art(size, fill=ImageColor.getrgb(PANEL) + (255,))
    # Recessed dark bezel
    p.box((1, 1, w - 2, h - 2), "#0a0c10", "#2d3542", radius=5)
    p.box((4, 4, w - 5, h - 5), "#151920", "#1f252f", radius=3)
    # LED pill in center
    lx0, ly0, lx1, ly1 = 11, 9, w - 12, h - 10
    if active:
        p.box((lx0 - 3, ly0 - 2, lx1 + 3, ly1 + 2), "#1e566b", radius=4)
        p.box((lx0, ly0, lx1, ly1), CYAN, "#a8eeff", radius=3)
    else:
        p.box((lx0, ly0, lx1, ly1), "#242c36", "#313b47", radius=3)
    return p.render().convert("RGB")


def rect(component):
    return tuple(int(v) for v in component["bounds"]["bounds"].split())


def finish_skin(folder):
    skin = folder / "Plugin Skins"
    tui_path = skin / "TUI.json"
    tui = json.loads(tui_path.read_text(encoding="utf-8"))
    page = tui["pageData"]
    definitions = page["componentDefinitions"]["localComponentDefinitions"]
    by_type = {definition["key"]: definition["value"] for definition in definitions}
    decks = [by_type[tab["componentName"]]["componentsData"] for tab in page["tabs"]]
    params = json.loads((HERE / "params.json").read_text(encoding="utf-8"))["params"]
    index = {param["key"]: i for i, param in enumerate(params)}

    def controls(key):
        binding = {"key": "Data", "value": f"Parameter {index[key]}"}
        return [c for d in decks for c in d if binding in c["handle remapping"]["map"]]

    # 1. Night-mode hardware faceplates (Tab 0 = GROOVER, Tab 1 = WAV)
    faceplate().save(skin / decks[0][0]["componentData"]["data"]["image"])
    if len(decks) > 1:
        faceplate_wav().save(skin / decks[1][0]["componentData"]["data"]["image"])

    # 2. Machined hardware encoder filmstrips (matching exact pixel dimensions)
    for strip_name in ("sh_knob_r48.png", "sh_knob_r44.png"):
        strip_path = skin / strip_name
        if strip_path.is_file():
            orig = Image.open(strip_path)
            frame_w = orig.width
            frames = orig.height // frame_w
            render_encoder_strip(frame_w, frames).save(strip_path)

    # 3. Hardware LED toggle (Tight Beats)
    for pill_name, active in (("sh_pill_off.png", False), ("sh_pill_on.png", True)):
        pill_path = skin / pill_name
        if pill_path.is_file():
            size = Image.open(pill_path).size
            hardware_led_toggle(size, active).save(pill_path)

    # 4. Sleek stepper arrow buttons (both tabs)
    for key, direction in (
        ("category_prev", "prev"), ("category_next", "next"),
        ("groove_prev", "prev"), ("groove_next", "next"),
        ("wav_folder_prev", "prev"), ("wav_folder_next", "next"),
        ("wav_file_prev", "prev"), ("wav_file_next", "next"),
    ):
        for control in controls(key):
            _, _, w, h = rect(control)
            widget = by_type[control["componentData"]["type"]]
            button = widget["componentsData"][-1]
            data = button["componentData"]["data"]
            hardware_arrow((w, h), direction, False).save(skin / data["offImage"])
            if data.get("onImage") and data["onImage"] != data["offImage"]:
                hardware_arrow((w, h), direction, True).save(skin / data["onImage"])

    # 5. Backlit hardware buttons (APPLY, UNDO, NEW SEED, RESCAN, EXTRACT)
    button_styles = {
        "apply": ("APPLY", CYAN_DIM, CYAN, 24, PANEL),
        "undo": ("UNDO", "#4a5462", "#d8e2ec", 24, PANEL),
        "hum_new_seed": ("NEW SEED", CYAN_DIM, CYAN, 15, PANEL),
        "rescan": ("RESCAN", CYAN_DIM, CYAN, 16, DECK),
        "wav_extract": ("EXTRACT GROOVE", CYAN_DIM, CYAN, 22, PANEL),
    }
    for key, (label_text, led_off, led_on, tsize, bg_col) in button_styles.items():
        for control in controls(key):
            _, _, w, h = rect(control)
            widget = by_type[control["componentData"]["type"]]
            button = widget["componentsData"][-1]
            data = button["componentData"]["data"]
            hardware_button((w, h), label_text, led_off, led_on, False, tsize, bg=bg_col).save(skin / data["offImage"])
            hardware_button((w, h), label_text, led_off, led_on, True, tsize, bg=bg_col).save(skin / data["onImage"])

    # 6. Tighten Q-Link column highlight boxes to frame each spatial group with even padding
    page["tabs"][0]["qlinkBoundsData"] = [
        "41 102 1198 76",   # Col 1: Category + Groove Template + Rescan
        "63 244 547 174",   # Col 2: Groove panel (Amount, Velocity, Target)
        "654 244 564 174",  # Col 3: Humaniser panel (Timing, Vel %, Seed, Tight Beats)
        "803 464 428 116",  # Col 4: Transport deck (Apply, Undo)
    ]
    if len(page["tabs"]) > 1:
        page["tabs"][1]["qlinkBoundsData"] = [
            "41 102 1198 76",   # Col 1: Folder + WAV File + Rescan
            "110 244 452 174",  # Col 2: Tempo & Length (BPM, Bars)
            "773 262 332 116",  # Col 3: Extract Groove button
        ]
    tui_path.write_text(json.dumps(tui, indent=4) + "\n", encoding="utf-8")

    # Keep SDK uiversion at 0.1.0.0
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
