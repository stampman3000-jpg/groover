#!/usr/bin/env python3
"""Composite an MPC skin the way the device draws it.

    tools/render_screenshot.py <Plugin Skins folder> -o out.png --params params.json

Reads TUI.json and the images beside it: the panel, knob filmstrips at each
parameter's default, button pictures, and Titillium Web labels. Live string
parameters stay blank unless ``--set key=text`` gives the text the plugin
shows (category names, status, a dynamic display). Q-Link column boxes are
not drawn; those are an editor overlay, not part of the page.

Needs Pillow and the Titillium Web files from an Open MPC checkout
(``OPEN_MPC`` or ``--fonts``).
"""

import argparse
import json
import os
import re
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


PARAM = re.compile(r"Parameter (\d+)$")
ENABLING = re.compile(r"IndexedEnabling/(\d+)/(\d+)/Parameter (\d+)$")
FONTS = {
    "Regular": "TitilliumWeb-Regular.ttf",
    "SemiBold": "TitilliumWeb-SemiBold.ttf",
    "Bold": "TitilliumWeb-Bold.ttf",
    "Light": "TitilliumWeb-Light.ttf",
}


def font_dir():
    candidates = []
    if os.environ.get("OPEN_MPC"):
        candidates.append(Path(os.environ["OPEN_MPC"]) / "tools/html_art/fonts")
    here = Path(__file__).resolve()
    candidates.append(here.parents[1] / "open-mpc" / "tools/html_art/fonts")
    candidates.append(here.parents[2] / "open-mpc" / "tools/html_art/fonts")
    for path in candidates:
        if (path / "TitilliumWeb-SemiBold.ttf").is_file():
            return path
    raise SystemExit("Set OPEN_MPC to an Open MPC checkout with tools/html_art/fonts, or pass --fonts")


def handles(component):
    found = []
    for raw in component.get("bounds", {}).get("additionalInvalidatingHandles", []):
        match = ENABLING.match(raw)
        if match:
            found.append(tuple(int(part) for part in match.groups()))
    return found


def shown(component, options):
    return all(options.get(param, 0) == index for index, _count, param in handles(component))


def remap(component):
    out = {}
    for item in component.get("handle remapping", {}).get("map", []):
        match = PARAM.match(str(item.get("value", "")))
        if match:
            out[item.get("key", "Data")] = int(match.group(1))
    return out


def bounds(node):
    return [int(float(part)) for part in node["bounds"]["bounds"].split()]


def load_params(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    return data["params"] if isinstance(data, dict) else data


def parse_sets(pairs):
    out = {}
    for pair in pairs:
        if "=" not in pair:
            raise SystemExit("--set needs key=text")
        key, text = pair.split("=", 1)
        out[key] = text
    return out


class Values:
    """Default position and the text the MPC value label shows for each parameter."""

    def __init__(self, params, overrides):
        self.params = params or []
        self.overrides = overrides
        self.norm = {}
        self.option = {}
        self.text = {}
        for index, param in enumerate(self.params):
            self.norm[index], self.option[index] = self._position(param)
            self.text[index] = self._text(index, param)

    def _position(self, param):
        options = param.get("options")
        if options:
            chosen = int(param.get("default", 0))
            chosen = max(0, min(len(options) - 1, chosen))
            return (chosen / (len(options) - 1) if len(options) > 1 else 0.0), chosen
        low, high = float(param.get("min", 0)), float(param.get("max", 1))
        value = float(param.get("default", low))
        value = min(max(low, high), max(min(low, high), value))
        span = high - low
        return ((value - low) / span if span else 0.0), None

    def _text(self, index, param):
        key = param.get("key")
        if key in self.overrides:
            return self.overrides[key]
        display_key = f"{key}_display"
        if param.get("dynamic_display") and display_key in self.overrides:
            return self.overrides[display_key]
        if param.get("display") == "string":
            return None
        options = param.get("options")
        if options:
            return str(options[self.option[index]])
        if param.get("momentary"):
            return None
        low, high = float(param.get("min", 0)), float(param.get("max", 1))
        value = float(param.get("default", low))
        if param.get("display") == "int" or abs(high - low) > 20 or float(value).is_integer():
            return str(int(round(value)))
        return f"{value:.1f}"


def option_index_map(values):
    return {index: option for index, option in values.option.items() if option is not None}


class Fonts:
    def __init__(self, directory):
        self.directory = Path(directory)
        self._ratio = {}
        self._face = {}

    def ratio(self, filename):
        if filename not in self._ratio:
            probe = ImageFont.truetype(str(self.directory / filename), 1000)
            ascent, descent = probe.getmetrics()
            # TUI font height is ascent + descent, the same scale the desktop editor uses.
            self._ratio[filename] = 1000 / (ascent + descent)
        return self._ratio[filename]

    def face(self, style, height):
        filename = FONTS.get(style, FONTS["SemiBold"])
        path = self.directory / filename
        if not path.is_file():
            raise SystemExit(f"missing font {path}")
        size = max(1.0, float(height) * self.ratio(filename))
        key = (filename, round(size, 2))
        if key not in self._face:
            self._face[key] = ImageFont.truetype(str(path), key[1])
        return self._face[key]


def justify(text):
    horizontal = "center" if "horizontallyCentred" in text else "right" if "right" in text else "left"
    return horizontal


def apply_case(text, case):
    if case == "Upper Case":
        return text.upper()
    if case == "Lower Case":
        return text.lower()
    return text


def paste(canvas, image, x, y):
    image = image.convert("RGBA")
    if x >= canvas.width or y >= canvas.height or x + image.width <= 0 or y + image.height <= 0:
        return
    canvas.alpha_composite(image, (x, y))


def draw_label(canvas, box, text, font, colour, justification, warnings, what):
    x, y, w, h = box
    if w <= 0 or h <= 0 or not text:
        return None
    pad = 32
    big = Image.new("RGBA", (w + 2 * pad, h + 2 * pad), (0, 0, 0, 0))
    draw = ImageDraw.Draw(big)
    horizontal = justify(justification)
    if horizontal == "center":
        origin, anchor = (pad + w / 2, pad + h / 2), "mm"
    elif horizontal == "right":
        origin, anchor = (pad + w, pad + h / 2), "rm"
    else:
        origin, anchor = (pad, pad + h / 2), "lm"
    draw.text(origin, text, font=font, fill=colour + (255,), anchor=anchor)
    ink = big.getbbox()
    if ink and (ink[0] < pad - 1 or ink[1] < pad - 1 or ink[2] > pad + w + 1 or ink[3] > pad + h + 1):
        warnings.append(f"clipped: {what!r} in {w}x{h}")
    canvas.alpha_composite(big.crop((pad, pad, pad + w, pad + h)), (x, y))
    if not ink:
        return None
    left = x + ink[0] - pad
    top = y + ink[1] - pad
    return (left, top, x + ink[2] - pad, y + ink[3] - pad, what)


def film_frame(strip, norm, declared_frames):
    count = max(1, int(declared_frames or 127))
    frames = count + 1 if strip.size[1] == (count + 1) * strip.size[0] else count
    frame_h = strip.size[1] // frames
    index = min(frames - 1, max(0, round(norm * (frames - 1))))
    return strip.crop((0, index * frame_h, strip.size[0], (index + 1) * frame_h))


def render(skin_dir, params_path, overrides, fonts_path, page_index):
    skin_dir = Path(skin_dir)
    tui_path = skin_dir / "TUI.json"
    if not tui_path.is_file():
        tui_path = skin_dir / "Plugin Skins" / "TUI.json"
        skin_dir = tui_path.parent
    tui = json.loads(tui_path.read_text(encoding="utf-8"))
    page = tui["pageData"]
    definitions = {item["key"]: item["value"] for item in page["componentDefinitions"]["localComponentDefinitions"]}
    tabs = page["tabs"]
    if page_index < 0 or page_index >= len(tabs):
        raise SystemExit(f"page {page_index} is outside 0..{len(tabs) - 1}")
    tab = tabs[page_index]
    components = tab["componentDefinition"]["componentsData"] if "componentDefinition" in tab else definitions[tab["componentName"]]["componentsData"]
    width, height = 1280, 628
    if tab.get("initialSize"):
        _x, _y, width, height = [int(float(part)) for part in str(tab["initialSize"]).split()]
    values = Values(load_params(params_path) if params_path else [], overrides)
    options = option_index_map(values)
    fonts = Fonts(fonts_path or font_dir())
    canvas = Image.new("RGBA", (width, height), (0, 0, 0, 255))
    warnings = []
    ink_boxes = []

    def open_image(name):
        path = skin_dir / name
        if not path.is_file():
            raise SystemExit(f"skin image missing: {path}")
        return Image.open(path)

    for component in components:
        if not shown(component, options):
            continue
        data = component["componentData"]
        x, y, w, h = bounds(component)
        if data["type"] == "Image":
            image_name = data["data"].get("image")
            if image_name:
                paste(canvas, open_image(image_name), x, y)
            continue
        definition = definitions.get(data["type"])
        if definition is None:
            continue
        binding = remap(component)
        for child in definition["componentsData"]:
            child_data = child["componentData"]
            if child["bounds"].get("whenVisible") == "WhenFocussed" or child_data["type"] == "Focus":
                continue
            cx, cy, cw, ch = bounds(child)
            info = child_data.get("data", {})
            handle = info.get("handleName", "Data")
            param = binding.get(handle, binding.get("Data"))
            if child_data["type"] == "Image" and info.get("image"):
                paste(canvas, open_image(info["image"]), x + cx, y + cy)
            elif child_data["type"] == "Knob" and info.get("filmStrip"):
                norm = values.norm.get(param, 0.0)
                frame = film_frame(open_image(info["filmStrip"]), norm, info.get("numFrames"))
                paste(canvas, frame, x + cx, y + cy)
            elif child_data["type"] == "Button":
                group = int(info.get("numButtonsInGroup", 1))
                button_id = int(info.get("buttonId", 1))
                norm = values.norm.get(param, 0.0)
                option = values.option.get(param)
                active = (option == button_id) if group > 1 and option is not None else norm > 0.5
                image_name = info.get("onImage") if active and info.get("onImage") else info.get("offImage")
                if image_name:
                    paste(canvas, open_image(image_name), x + cx, y + cy)
            elif child_data["type"] == "Label":
                style = info.get("textStyle", {})
                kind = info.get("type")
                if kind == "Name":
                    text = data.get("name", "")
                else:
                    text = values.text.get(param) if param is not None else None
                if not text:
                    continue
                text = apply_case(text, style.get("case"))
                colour = style.get("colour", "ffffffff")
                rgb = tuple(int(colour[i:i + 2], 16) for i in (2, 4, 6)) if len(colour) >= 8 else (255, 255, 255)
                if len(colour) >= 8 and colour[:2] == "00":
                    continue
                face = fonts.face(style.get("font", {}).get("style", "SemiBold"), style.get("font", {}).get("height", 20))
                box = draw_label(
                    canvas, (x + cx, y + cy, cw, ch), text, face, rgb,
                    style.get("justification", ""), warnings, text,
                )
                if box:
                    ink_boxes.append(box)

    for i, left in enumerate(ink_boxes):
        for right in ink_boxes[i + 1:]:
            overlap_w = min(left[2], right[2]) - max(left[0], right[0])
            overlap_h = min(left[3], right[3]) - max(left[1], right[1])
            if overlap_w > 1 and overlap_h > 1:
                warnings.append(f"overlap: {left[4]!r} and {right[4]!r}")
    return canvas.convert("RGB"), tab.get("tabName", ""), warnings


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("skin", help="Plugin Skins folder, or the plugin folder that contains it")
    parser.add_argument("-o", "--output", required=True, help="PNG to write")
    parser.add_argument("--params", help="params.json; controls sit at these defaults")
    parser.add_argument("--set", action="append", default=[], metavar="KEY=TEXT",
                        help="display text for a live or dynamic parameter")
    parser.add_argument("--fonts", help="directory of TitilliumWeb-*.ttf")
    parser.add_argument("--page", type=int, default=0, help="tab index (default 0)")
    args = parser.parse_args()
    image, name, warnings = render(args.skin, args.params, parse_sets(args.set), args.fonts, args.page)
    destination = Path(args.output)
    destination.parent.mkdir(parents=True, exist_ok=True)
    image.save(destination)
    print(f"{destination} {image.size[0]}x{image.size[1]} {name}")
    for warning in warnings:
        print(f"warning: {warning}", file=sys.stderr)
    if warnings:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
