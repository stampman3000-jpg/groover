"""Compile the JSON presets without keeping two copies of their settings.

Factory presets are emitted grouped by category, then by display name.
A file with no category joins the "other" group and still compiles.
"""

import json
import re
import sys
from pathlib import Path


CATEGORIES = ("swing", "shuffle", "jazz", "hiphop", "african", "funk", "other")


def canonical_category(value):
    if value is None:
        return "other"
    if not isinstance(value, str):
        return None
    text = value.strip().lower().replace(" ", "-").replace("_", "-")
    if text in ("", "other", "other/user", "user"):
        return "other"
    if text == "hip-hop":
        return "hiphop"
    if text in CATEGORIES:
        return text
    return None


def ordered(paths):
    def key(path):
        data = json.loads(Path(path).read_text(encoding="utf-8"))
        category = canonical_category(data.get("category"))
        if category is None:
            raise ValueError(f"{path}: unknown category")
        name = data.get("name") or ""
        return (CATEGORIES.index(category), name, Path(path).stem)

    return sorted((Path(path) for path in paths), key=key)


def template(path):
    data = json.loads(path.read_text(encoding="utf-8"))
    if data["version"] != 1 or not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", path.stem):
        raise ValueError(f"{path}: invalid preset id or format version")
    name = data["name"]
    if not name or not name.isascii() or not name.isprintable():
        raise ValueError(f"{path}: use a printable ASCII name for the built-in table")
    category = canonical_category(data.get("category"))
    if category is None:
        raise ValueError(f"{path}: unknown category")
    bars, resolution, slots = data["bars"], data["resolution"], data["slots"]
    if bars not in (1, 2, 4) or resolution not in (8, 16, 32) or len(slots) != bars * resolution:
        raise ValueError(f"{path}: wrong slot count or grid size")
    step = 3840 // resolution
    print(f"    {{ {json.dumps(path.stem)}, {json.dumps(name)}, {json.dumps(category)}, {{ {bars}, {resolution}, {{")
    for slot in slots:
        offset = slot["offset_ticks"]
        velocity = slot["velocity_pct"]
        length = slot.get("length_pct", 100)
        if (any(type(value) is not int for value in (offset, velocity, length))
                or not -(2**31) <= offset < 2**31
                or not 0 <= velocity <= 400 or not 0 <= length <= 400):
            raise ValueError(f"{path}: invalid slot {slot}")
        if abs(offset) >= step // 2:
            raise ValueError(f"{path}: offset {offset} is at least half a step ({step} ticks)")
        print(f"        {{ {offset:5d}, {velocity:3d}, {length:3d} }},")
    print("    }} },")


if __name__ == "__main__":
    print('#include "groove.h"\n\nconst GroovePreset groove_presets[] = {')
    for path in ordered(sys.argv[1:]):
        template(path)
    print("};\nconst size_t groove_preset_count = sizeof groove_presets / sizeof *groove_presets;")
