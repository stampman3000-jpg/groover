"""Compile the JSON presets without keeping two copies of their settings."""

import json
import re
import sys
from pathlib import Path


def template(path):
    data = json.loads(path.read_text(encoding="utf-8"))
    if data["version"] != 1 or not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", path.stem):
        raise ValueError(f"{path}: invalid preset id or format version")
    name = data["name"]
    if not name or not name.isascii() or not name.isprintable():
        raise ValueError(f"{path}: use a printable ASCII name for the built-in table")
    category = data.get("category") or "Other/User"
    if not isinstance(category, str) or not category.isascii() or not category.isprintable():
        raise ValueError(f"{path}: use a printable ASCII category")
    bars, resolution, slots = data["bars"], data["resolution"], data["slots"]
    if bars not in (1, 2, 4) or resolution not in (8, 16, 32) or len(slots) != bars * resolution:
        raise ValueError(f"{path}: wrong slot count or grid size")
    print(f"    {{ {json.dumps(path.stem)}, {json.dumps(name)}, {json.dumps(category)}, {{ {bars}, {resolution}, {{")
    for slot in slots:
        offset = slot["offset_ticks"]
        velocity = slot["velocity_pct"]
        length = slot.get("length_pct", 100)
        if (any(type(value) is not int for value in (offset, velocity, length))
                or not -(2**31) <= offset < 2**31
                or not 0 <= velocity <= 400 or not 0 <= length <= 400):
            raise ValueError(f"{path}: invalid slot {slot}")
        print(f"        {{ {offset:5d}, {velocity:3d}, {length:3d} }},")
    print("    }} },")


if __name__ == "__main__":
    print('#include "groove.h"\n\nconst GroovePreset groove_presets[] = {')
    for filename in sys.argv[1:]:
        template(Path(filename))
    print("};\nconst size_t groove_preset_count = sizeof groove_presets / sizeof *groove_presets;")
