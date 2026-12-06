#!/usr/bin/env python3
"""Render Groover's brushed champagne & walnut vintage hardware skin with fluted ivory shell knobs."""

from functools import lru_cache
import json
import math
import os
from pathlib import Path
from random import Random
import sys
from xml.etree import ElementTree as ET

from PIL import Image, ImageColor, ImageDraw, ImageFilter, ImageFont


HERE = Path(__file__).resolve().parent
ASSETS = HERE / "assets"
SIZE = (1280, 628)
SCALE = 2

# Warm bead-blasted champagne aluminium & dark espresso silkscreen palette
DECK = "#cac3b3"
PANEL = "#cac3b3"
PANEL_HEAD = "#bfb7a5"
BORDER_DARK = "#7c7466"
BORDER_HI = "#e6e0d3"
LCD_BG = "#101215"
LCD_BORDER = "#24272c"
INK = "#241f19"
DIM_INK = "#5d5549"
ACCENT = "#d95b26"
ACCENT_BRIGHT = "#ff7e3d"
ACCENT_DIM = "#8f4222"
KEY_TEXT = "#f2ede4"


@lru_cache(maxsize=None)
def font(size, weight="Bold"):
    # Prefer authentic 1980s DIN hardware silkscreen font on macOS, falling back to Open MPC Titillium Web
    din_candidates = [
        Path("/System/Library/Fonts/Supplemental/DIN Alternate Bold.ttf"),
        Path("/Library/Fonts/DIN Alternate Bold.ttf"),
    ]
    if weight == "Condensed":
        din_candidates.insert(0, Path("/System/Library/Fonts/Supplemental/DIN Condensed Bold.ttf"))
    for path in din_candidates:
        if path.is_file():
            return ImageFont.truetype(str(path), size * SCALE)

    checkout = os.environ.get("MPC_VST") or os.environ.get("OPEN_MPC")
    for root in (Path("/mv"), Path(checkout) if checkout else HERE.parents[1] / "open-mpc"):
        path = root / f"tools/html_art/fonts/TitilliumWeb-{weight}.ttf"
        if path.is_file():
            return ImageFont.truetype(str(path), size * SCALE)
    raise SystemExit("Set OPEN_MPC to the Open MPC checkout containing the Titillium Web fonts")


def px(coords):
    return tuple(round(value * SCALE) for value in coords)


def brushed_aluminium(size, base_hex, seed=23):
    """Subtle bead-blasted / finely brushed warm champagne aluminium with gentle top-lit studio sheen."""
    w, h = size
    r0, g0, b0 = ImageColor.getrgb(base_hex)
    rng = Random(seed)
    # Fine horizontal brush streaks + gentle sandblast micro-grain
    raw = bytearray(w * h * 3)
    row_bias = [rng.uniform(-2.2, 2.2) for _ in range(h)]
    # Very gentle top highlight fading to neutral in the knob zones
    for y in range(h):
        # Top header bar (y < 72) gets a subtle vintage champagne sheen
        sheen = max(0.0, (72 - y) / 72.0) * 10.0
        rb = row_bias[y] + sheen
        idx = y * w * 3
        for x in range(w):
            n = rng.uniform(-2.4, 2.4) + rb
            raw[idx] = max(0, min(255, int(r0 + n)))
            raw[idx + 1] = max(0, min(255, int(g0 + n)))
            raw[idx + 2] = max(0, min(255, int(b0 + n)))
            idx += 3
    img = Image.frombytes("RGB", size, bytes(raw))
    return img.resize(px(size), Image.Resampling.BILINEAR)


class Art:
    def __init__(self, size, fill=(0, 0, 0, 0)):
        self.size = size
        self.image = Image.new("RGBA", px(size), fill)
        self.draw = ImageDraw.Draw(self.image)

    def box(self, rect, fill=None, edge=None, radius=0, width=1):
        self.draw.rounded_rectangle(px(rect), radius * SCALE, fill, edge, width=width * SCALE)

    def line(self, points, fill, stroke=1):
        self.draw.line([px(point) for point in points], fill, round(stroke * SCALE))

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


def draw_screw(p, cx, cy, r=7):
    """Draw a recessed countersunk slotted steel hardware screw."""
    # Countersunk shadow ring
    p.draw.ellipse(px((cx - r - 1.5, cy - r - 1.5, cx + r + 1.5, cy + r + 1.5)), fill="#8c8374")
    p.draw.ellipse(px((cx - r, cy - r, cx + r, cy + r)), fill="#c9c2b4", outline="#5c554a", width=SCALE)
    # Inner metallic highlight arc
    p.draw.arc(px((cx - r + 1.5, cy - r + 1.5, cx + r - 1.5, cy + r - 1.5)),
               start=200, end=340, fill="#f3eee4", width=SCALE)
    # Angled screw slot
    ang = math.radians(-35)
    dx, dy = math.cos(ang) * (r * 0.68), math.sin(ang) * (r * 0.68)
    p.line([(cx - dx, cy - dy), (cx + dx, cy + dy)], "#4a4339", stroke=1.5)


def draw_oled_well(p, rect):
    """Draw a deep recessed smoked-glass OLED readout well with chamfered aluminium bezel."""
    x0, y0, x1, y1 = rect
    # Outer milled bevel into champagne faceplate (top dark shadow, bottom bright catchlight)
    p.box((x0 - 2, y0 - 2, x1 + 2, y1 + 2), "#9f9687", radius=6)
    p.line([(x0 + 4, y1 + 2), (x1 - 4, y1 + 2)], BORDER_HI, 1)
    p.box((x0, y0, x1, y1), "#0a0c0e", "#2b2f36", radius=4)
    p.box((x0 + 2, y0 + 2, x1 - 2, y1 - 2), LCD_BG, "#1c2026", radius=3)
    # Subtle smoked-glass diagonal sheen in upper-left
    sheen = Image.new("RGBA", px(SIZE), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sheen)
    w = x1 - x0
    poly = [
        (x0 + 3, y0 + 3),
        (x0 + min(w * 0.42, 220), y0 + 3),
        (x0 + min(w * 0.24, 130), y1 - 3),
        (x0 + 3, y1 - 3),
    ]
    sd.polygon([px(pt) for pt in poly], fill=(255, 250, 240, 11))
    p.image.alpha_composite(sheen)
    # Top inner recess shadow
    p.line([(x0 + 4, y0 + 3), (x1 - 4, y0 + 3)], "#050608", 1)


def tinted_metal_panel(p, rect, tint_hex, header_h=0, title=None, sub=None, pip_hex=ACCENT):
    """Fill a recessed panel with a textured dark-pastel Moog-style enamel tint over the brushed metal grain."""
    x0, y0, x1, y1 = rect
    r_px = px(rect)
    w_px, h_px = r_px[2] - r_px[0], r_px[3] - r_px[1]

    # Sample the underlying brushed metal texture and blend with rich matte dark-pastel enamel
    crop = p.image.crop(r_px).convert("RGB")
    tr, tg, tb = ImageColor.getrgb(tint_hex)
    # Multiply-blend + matte enamel pigment so real metal grain & subtle micro-texture breathe through
    rng = Random(x0 * 31 + y0 * 17)
    raw = bytearray(w_px * h_px * 3)
    src = crop.tobytes()
    for i in range(0, len(src), 3):
        # Center metal brightness around 1.0 (champagne avg ~198)
        m = ((src[i] + src[i + 1] + src[i + 2]) / 3.0) / 198.0
        grain_n = rng.uniform(-3.0, 3.0)
        factor = 0.72 + 0.28 * m
        raw[i] = max(0, min(255, int(tr * factor + grain_n)))
        raw[i + 1] = max(0, min(255, int(tg * factor + grain_n)))
        raw[i + 2] = max(0, min(255, int(tb * factor + grain_n)))
    panel_img = Image.frombytes("RGB", (w_px, h_px), bytes(raw)).convert("RGBA")

    # Rounded mask for clean panel corners
    mask = Image.new("L", (w_px, h_px), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, w_px - 1, h_px - 1), radius=6 * SCALE, fill=255)

    # Outer recessed bezel catchlight + dark chamfer shadow
    p.box((x0 + 1, y0 + 1, x1 + 1, y1 + 1), None, BORDER_HI, radius=6)
    p.image.paste(panel_img, (r_px[0], r_px[1]), mask)

    if header_h and title:
        # Slightly deeper top header band
        band = Image.new("RGBA", px(SIZE), (0, 0, 0, 0))
        ImageDraw.Draw(band).rounded_rectangle(px((x0 + 1, y0 + 1, x1 - 1, y0 + header_h)), 5 * SCALE, fill=(10, 12, 14, 58))
        p.image.alpha_composite(band)
        p.line([(x0 + 1, y0 + header_h), (x1 - 1, y0 + header_h)], "#1c1f22", 1)
        p.line([(x0 + 1, y0 + header_h + 1), (x1 - 1, y0 + header_h + 1)], (255, 250, 240, 36), 1)
        p.box((x0 + 14, y0 + 9, x0 + 18, y0 + 22), pip_hex, radius=1)
        p.label(title, x0 + 28, y0 + 16, 15, "#f5efe4", track=2.6)
        if sub:
            p.label(sub, x1 - 16, y0 + 16, 12, "#c6bfb2", track=1.8, align="right")

    p.box(rect, None, "#2a2722", radius=6)


def faceplate():
    p = Art(SIZE)
    cheek_w = 24

    # 1. Real brushed vintage champagne aluminium faceplate texture
    metal_path = ASSETS / "champagne_metal.png"
    if metal_path.is_file():
        metal = Image.open(metal_path).convert("RGB").resize(px(SIZE), Image.Resampling.LANCZOS)
        p.image.paste(metal, (0, 0))
    else:
        p.image.paste(brushed_aluminium(SIZE, DECK, seed=23))

    # Subtle top bevel highlight & bottom lip shadow across aluminium body
    p.line([(cheek_w, 1), (SIZE[0] - cheek_w, 1)], "#ebe6da", 2)
    p.line([(cheek_w, SIZE[1] - 2), (SIZE[0] - cheek_w, SIZE[1] - 2)], "#857c6e", 2)

    # 2. Dark oiled walnut side cheeks (left & right)
    walnut_path = ASSETS / "walnut_cheek.png"
    if walnut_path.is_file():
        walnut = Image.open(walnut_path).convert("RGB")
        cw_px = cheek_w * SCALE
        ch_px = SIZE[1] * SCALE
        left_w = walnut.resize((cw_px, ch_px), Image.Resampling.LANCZOS)
        right_w = left_w.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
        p.image.paste(left_w, (0, 0))
        p.image.paste(right_w, (SIZE[0] * SCALE - cw_px, 0))
    else:
        p.box((0, 0, cheek_w, SIZE[1]), "#422b1c")
        p.box((SIZE[0] - cheek_w, 0, SIZE[0], SIZE[1]), "#422b1c")

    # Sculpted walnut-to-metal seam shadow & wood edge bevels
    p.line([(cheek_w - 1, 0), (cheek_w - 1, SIZE[1])], "#23150c", 2)
    p.line([(cheek_w + 1, 0), (cheek_w + 1, SIZE[1])], "#7b7264", 1)
    p.line([(cheek_w + 2, 0), (cheek_w + 2, SIZE[1])], "#eee8dc", 1)

    p.line([(SIZE[0] - cheek_w, 0), (SIZE[0] - cheek_w, SIZE[1])], "#23150c", 2)
    p.line([(SIZE[0] - cheek_w - 2, 0), (SIZE[0] - cheek_w - 2, SIZE[1])], "#7b7264", 1)
    p.line([(SIZE[0] - cheek_w - 3, 0), (SIZE[0] - cheek_w - 3, SIZE[1])], "#eee8dc", 1)

    # 3. Four countersunk steel corner screws
    for sx, sy in ((35, 17), (1245, 17), (35, 611), (1245, 611)):
        draw_screw(p, sx, sy, r=6)

    # 4. Vintage 1980s GROOVER metallic brand nameplate + technical subtitle
    badge_path = ASSETS / "groover_badge.png"
    if badge_path.is_file():
        badge = Image.open(badge_path).convert("RGBA")
        # Crisp recessed shadow under nameplate
        bw, bh = badge.size
        bx, by = 47 * SCALE, 18 * SCALE
        p.draw.rounded_rectangle((bx + 2, by + 4, bx + bw + 2, by + bh + 4), 8, fill=(58, 52, 44, 110))
        p.image.alpha_composite(badge, (bx, by))
    else:
        p.box((47, 24, 53, 56), ACCENT)
        p.label("GROOVER", 66, 40, 34, INK, track=4.0)

    p.label("TIMING  &  HUMANISE  ENGINE", 1233, 41, 16, INK, track=2.2, align="right")
    p.label("MODEL GRV-1   /   960 PPQ", 1233, 58, 11, DIM_INK, track=1.8, align="right")
    # Engraved double hairline header rule
    p.line([(47, 73), (1233, 73)], "#9c9384", 1)
    p.line([(47, 74), (1233, 74)], "#f0ebe0", 1)

    # 5. Category & Groove Template smoked-glass OLED wells
    p.label("CATEGORY", 47, 93, 14, INK, track=2.4)
    draw_oled_well(p, (47, 108, 415, 172))

    p.label("GROOVE TEMPLATE", 435, 93, 14, INK, track=2.4)
    draw_oled_well(p, (435, 108, 1095, 172))
    p.label("LIBRARY", 1171, 93, 14, INK, track=2.4, align="center")

    # 6. Textured dark-pastel Moog Grandmother-inspired module panels (Green / Purple / Blue contrasting red knobs)
    tinted_metal_panel(p, (47, 192, 625, 426), "#2f5244", header_h=30,
                       title="GROOVE", sub="TEMPLATE DEPTH", pip_hex="#e8b85a")
    tinted_metal_panel(p, (645, 192, 1233, 426), "#4a3859", header_h=30,
                       title="HUMANISER", sub="GAUSSIAN POCKET", pip_hex="#e8b85a")

    # 7. Bottom-left smoked-glass OLED status & preview monitor
    draw_oled_well(p, (47, 446, 665, 600))
    p.box((51, 453, 54, 593), ACCENT, radius=1)
    p.line([(65, 514), (650, 514)], "#23262c", 1)

    # 8. Bottom-right Target + Transport deck (muted dark-pastel vintage blue)
    tinted_metal_panel(p, (681, 446, 1233, 600), "#2e475e")

    return p.render().convert("RGB")


@lru_cache(maxsize=None)
def load_knob_master(diameter, style):
    filename = "knob_red_vintage.png" if style == "red" else "knob_ivory_shell.png"
    knob_path = ASSETS / filename
    if not knob_path.is_file():
        return None
    im = Image.open(knob_path).convert("RGBA")
    return im.resize((diameter, diameter), Image.Resampling.LANCZOS)


def render_encoder_strip(frame_size, frames=128):
    """Render vintage hardware encoder filmstrip on brushed champagne metal with milled collar & fixed shadow."""
    s = frame_size
    ss = 2  # 2x supersampling
    S = s * ss
    cx = cy = S / 2.0
    r_arc = S * 0.455
    r_dot = S * 0.448
    style = os.environ.get("GROOVER_KNOB", "red").strip().lower()
    knob_diam = int(round(S * (0.72 if style == "red" else 0.74)))
    knob_master = load_knob_master(knob_diam, style)

    base = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    bd = ImageDraw.Draw(base)

    # 11 precision 80s silkscreened dial tick marks around the 270° sweep (135° to 405°)
    for i in range(11):
        deg = 135.0 + i * 27.0
        rad = math.radians(deg)
        is_major = i in (0, 5, 10)
        if is_major:
            dx = cx + math.cos(rad) * r_dot
            dy = cy + math.sin(rad) * r_dot
            dr = 3.2
            bd.ellipse([dx - dr, dy - dr, dx + dr, dy + dr], fill="#f2884b")
        else:
            p0 = (cx + math.cos(rad) * (r_dot - 3.5), cy + math.sin(rad) * (r_dot - 3.5))
            p1 = (cx + math.cos(rad) * (r_dot + 2.5), cy + math.sin(rad) * (r_dot + 2.5))
            bd.line([p0, p1], fill=(238, 232, 220, 210), width=2)

    arc_box = [cx - r_arc, cy - r_arc, cx + r_arc, cy + r_arc]

    # Subtle recessed dark metallic collar / bushing ring grounding the knob physically into the panel
    r_collar = knob_diam * 0.515
    bd.ellipse([cx - r_collar, cy - r_collar, cx + r_collar, cy + r_collar],
               fill=(26, 24, 22, 165), outline=(18, 16, 14, 215), width=2)
    bd.arc([cx - r_collar + 1, cy - r_collar + 1, cx + r_collar - 1, cy + r_collar - 1],
           start=25, end=155, fill=(240, 232, 218, 110), width=2)

    # Soft static studio drop shadow below the knob (stays fixed while knob turns)
    shadow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sd = ImageDraw.Draw(shadow)
    sr = knob_diam * 0.48
    sd.ellipse([cx - sr + 2, cy - sr + 7, cx + sr + 2, cy + sr + 9], fill=(12, 10, 8, 185))
    shadow = shadow.filter(ImageFilter.GaussianBlur(radius=5))
    base.alpha_composite(shadow)

    strip = Image.new("RGBA", (s, s * frames), (0, 0, 0, 0))
    for f in range(frames):
        t = f / (frames - 1)
        angle_deg = 135.0 + t * 270.0
        frame = base.copy()
        d = ImageDraw.Draw(frame)

        # Warm vintage amber-cream value arc tracking the knob
        if t > 0.005:
            d.arc(arc_box, start=135, end=angle_deg, fill="#e8b26b", width=4)
            tip_rad = math.radians(angle_deg)
            tx = cx + math.cos(tip_rad) * r_arc
            ty = cy + math.sin(tip_rad) * r_arc
            d.ellipse([tx - 3.4, ty - 3.4, tx + 3.4, ty + 3.4], fill="#ff8442")

        if knob_master is not None:
            rot = knob_master.rotate(-(angle_deg - 270.0), resample=Image.Resampling.BICUBIC, expand=False)
            ox = int(round(cx - rot.width / 2))
            oy = int(round(cy - rot.height / 2))
            frame.alpha_composite(rot, (ox, oy))
        else:
            r_cap = S * 0.34
            d.ellipse([cx - r_cap, cy - r_cap, cx + r_cap, cy + r_cap], fill="#e8e2d5", outline="#8c8374", width=2)
            rad = math.radians(angle_deg)
            d.line([(cx + math.cos(rad) * r_cap * 0.25, cy + math.sin(rad) * r_cap * 0.25),
                    (cx + math.cos(rad) * r_cap * 0.88, cy + math.sin(rad) * r_cap * 0.88)], fill="#3d2c1e", width=4)

        small = frame.resize((s, s), Image.Resampling.LANCZOS)
        strip.paste(small, (0, f * s))
    return strip


def hardware_button(size, label_text, led_off, led_on, active, text_size, bg=None):
    """Render a sculpted dark-slate vintage hardware keycap with transparent outer corners."""
    w, h = size
    p = Art(size, fill=(0, 0, 0, 0))
    # Recessed housing bezel
    p.box((1, 1, w - 2, h - 2), "#14161a", (255, 250, 240, 48), radius=6)

    top_y = 5 if active else 3
    bot_y = h - 4 if active else h - 6
    body_col = "#363c44" if active else "#262b31"
    edge_col = "#525a66" if active else "#3d444e"
    p.box((4, top_y, w - 5, bot_y), body_col, edge_col, radius=5)
    # Top bevel catchlight on keycap
    p.line([(8, top_y + 1), (w - 9, top_y + 1)], "#616a78" if active else "#4c5460", 1)

    # Horizontal backlit LED bar near top of keycap
    bar_w = min(46, w // 3)
    bx0 = (w - bar_w) / 2
    by0 = top_y + 7
    led_col = led_on if active else led_off
    if active:
        p.box((bx0 - 3, by0 - 2, bx0 + bar_w + 3, by0 + 5), "#6e3318", radius=3)
    p.box((bx0, by0, bx0 + bar_w, by0 + 3), led_col, radius=2)

    text_col = "#ffffff" if active else KEY_TEXT
    p.label(label_text, w / 2, (top_y + bot_y) / 2 + 5, text_size, text_col, track=2.2, align="center")
    return p.render()


def hardware_arrow(size, direction, active):
    """Render a sculpted dark-slate stepper arrow button matching the smoked-glass OLED wells."""
    w, h = size
    p = Art(size, fill=ImageColor.getrgb("#0a0c0e") + (255,))
    p.box((2, 2, w - 3, h - 3), "#383e47" if active else "#2a2f36",
          "#58616e" if active else "#3e454f", radius=4)
    p.line([(6, 3), (w - 7, 3)], "#66707f" if active else "#4e5663", 1)
    cx, cy = w / 2, h / 2
    dx = 6 if direction == "next" else -6
    pts = [(cx - dx, cy - 10), (cx + dx, cy), (cx - dx, cy + 10)]
    p.line(pts, ACCENT_BRIGHT if active else "#e8e2d8", stroke=3)
    return p.render().convert("RGB")


def hardware_led_toggle(size, active):
    """Render a tactile recessed vintage slide/rocker toggle with transparent corners (53x29)."""
    w, h = size
    p = Art(size, fill=(0, 0, 0, 0))
    # Recessed dark metal housing
    p.box((1, 1, w - 2, h - 2), "#191c20", (255, 250, 240, 48), radius=6)
    p.box((4, 4, w - 5, h - 5), "#121417", "#2b3038", radius=4)
    # Physical slide cap (left = off, right = on with warm burnt-orange glow)
    if active:
        p.box((7, 8, 22, h - 9), "#6e3318", radius=3)
        p.box((9, 10, 20, h - 11), ACCENT_BRIGHT, radius=2)
        p.box((w // 2 - 1, 5, w - 6, h - 6), "#3a4049", "#5c6470", radius=3)
        p.line([(w // 2 + 2, 6), (w - 9, 6)], "#717b8a", 1)
    else:
        p.box((6, 5, w // 2 + 1, h - 6), "#2e333b", "#4b525e", radius=3)
        p.line([(9, 6), (w // 2 - 2, 6)], "#5d6675", 1)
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

    # 1. Brushed champagne & walnut hardware faceplate
    bg_file = deck[0]["componentData"]["data"]["image"]
    faceplate().save(skin / bg_file)

    # 2. Fluted ivory ceramic shell encoder filmstrips
    for strip_name in ("sh_knob_r48.png", "sh_knob_r44.png", "sh_knob_r42.png"):
        strip_path = skin / strip_name
        if strip_path.is_file():
            orig = Image.open(strip_path)
            frame_w = orig.width
            frames = orig.height // frame_w
            render_encoder_strip(frame_w, frames).save(strip_path)

    # 3. Hardware toggle (Tight Beats)
    for pill_name, active in (("sh_pill_off.png", False), ("sh_pill_on.png", True)):
        pill_path = skin / pill_name
        if pill_path.is_file():
            size = Image.open(pill_path).size
            hardware_led_toggle(size, active).save(pill_path)

    # 4. Sculpted stepper arrow buttons
    for key, direction in (
        ("category_prev", "prev"), ("category_next", "next"),
        ("groove_prev", "prev"), ("groove_next", "next"),
    ):
        found = controls(key)
        if not found:
            continue
        control = found[0]
        _, _, w, h = rect(control)
        widget = by_type[control["componentData"]["type"]]
        button = widget["componentsData"][-1]
        data = button["componentData"]["data"]
        hardware_arrow((w, h), direction, False).save(skin / data["offImage"])
        if data.get("onImage") and data["onImage"] != data["offImage"]:
            hardware_arrow((w, h), direction, True).save(skin / data["onImage"])

    # 5. Backlit dark-slate hardware buttons (APPLY, UNDO, NEW SEED, RESCAN)
    button_styles = {
        "apply": ("APPLY", ACCENT, ACCENT_BRIGHT, 24, PANEL),
        "undo": ("UNDO", "#6e7682", "#f4efe6", 24, PANEL),
        "hum_new_seed": ("NEW SEED", "#6e7682", ACCENT_BRIGHT, 15, PANEL),
        "rescan": ("RESCAN", "#6e7682", ACCENT_BRIGHT, 16, DECK),
    }
    for key, (label_text, led_off, led_on, tsize, bg_col) in button_styles.items():
        found = controls(key)
        if not found:
            continue
        control = found[0]
        _, _, w, h = rect(control)
        widget = by_type[control["componentData"]["type"]]
        button = widget["componentsData"][-1]
        data = button["componentData"]["data"]
        hardware_button((w, h), label_text, led_off, led_on, False, tsize, bg=bg_col).save(skin / data["offImage"])
        hardware_button((w, h), label_text, led_off, led_on, True, tsize, bg=bg_col).save(skin / data["onImage"])

    # 6. Tighten Q-Link column highlight boxes to frame each spatial group with even padding
    page["tabs"][0]["qlinkBoundsData"] = [
        "41 102 1198 76",   # Col 1: Category + Groove Template + Rescan
        "58 244 556 174",   # Col 2: Groove panel (Amount, Velocity, Quantize, Base)
        "654 244 564 174",  # Col 3: Humaniser panel (Timing, Vel %, Seed, Tight Beats)
        "689 452 536 144",  # Col 4: Target + Transport deck (Target, Apply, Undo)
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
