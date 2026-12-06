"""Factory groove files: categories, limits, the original 11, and the GMD set."""

import importlib.util
import json
from collections import Counter
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]
GROOVES = ROOT / "grooves"
ORIGINAL = {
    "drunk", "half-time-pocket", "laid-back-hip-hop", "lazy-backbeat", "pushed-hats",
    "shuffle-8ths", "straight-humanised", "swing-54", "swing-58", "swing-62", "swing-66",
}
CATEGORIES = ("swing", "shuffle", "jazz", "hiphop", "african", "funk", "other")


def builder():
    spec = importlib.util.spec_from_file_location("build_presets", ROOT / "tools" / "build_presets.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class LibraryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = sorted(GROOVES.glob("*.json"))
        cls.grooves = [(path, json.loads(path.read_text(encoding="utf-8"))) for path in cls.files]

    def test_every_preset_is_in_range_and_categorised(self):
        module = builder()
        self.assertGreaterEqual(len(self.grooves), 47)
        for path, data in self.grooves:
            category = module.canonical_category(data.get("category"))
            self.assertEqual(category, data.get("category"), path.name)
            self.assertIn(category, CATEGORIES)
            step = 3840 // data["resolution"]
            self.assertEqual(len(data["slots"]), data["bars"] * data["resolution"])
            for slot in data["slots"]:
                self.assertLess(abs(slot["offset_ticks"]), step // 2, path.name)
                self.assertLessEqual(slot["velocity_pct"], 150)
                self.assertGreaterEqual(slot["velocity_pct"], 50)
            self.assertLessEqual(len(data.get("credit", "")), 400)

    def test_original_eleven_and_swing_62_still_match(self):
        found = {path.stem for path, _data in self.grooves}
        self.assertTrue(ORIGINAL <= found)
        swing = json.loads((GROOVES / "swing-62.json").read_text(encoding="utf-8"))
        self.assertEqual(swing["slots"][1]["offset_ticks"], 58)
        self.assertEqual(swing["name"], "Swing 62%")

    def test_gmd_set_covers_each_category(self):
        mined = [data for _path, data in self.grooves if data.get("source") == "Groove MIDI Dataset"]
        self.assertEqual(len(mined), 32)
        counts = Counter(data["category"] for data in mined)
        self.assertEqual(set(counts), {"swing", "shuffle", "jazz", "hiphop", "african", "funk"})
        for category, count in counts.items():
            self.assertGreaterEqual(count, 4, category)
            self.assertLessEqual(count, 7, category)
        for data in mined:
            self.assertIn("CC BY 4.0", data["credit"])
            self.assertIn("performance ", data["credit"])

    def test_research_presets_keep_their_published_shape(self):
        expect = {
            "garage-2-step": (1, 38, 4, -28),
            "samba-ahead": (2, -28, 3, -23),
            "jembe-sml": (1, 19, 2, 96),
            "afrobeat-push": (0, 0, 4, -16),
        }
        for stem, (left, left_offset, right, right_offset) in expect.items():
            data = json.loads((GROOVES / f"{stem}.json").read_text(encoding="utf-8"))
            self.assertEqual(data["source"], "Research")
            self.assertEqual(data["slots"][left]["offset_ticks"], left_offset)
            self.assertEqual(data["slots"][right]["offset_ticks"], right_offset)

    def test_compiled_order_is_grouped_by_category(self):
        ordered = builder().ordered(self.files)
        ranks = [CATEGORIES.index(json.loads(path.read_text(encoding="utf-8"))["category"]) for path in ordered]
        self.assertEqual(ranks, sorted(ranks))


if __name__ == "__main__":
    unittest.main()
