"""The GMD importer: grids, weights, and the takes it should refuse."""

import importlib.machinery
import importlib.util
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


def importer():
    loader = importlib.machinery.SourceFileLoader("import_gmd", str(ROOT / "tools" / "import-gmd"))
    spec = importlib.util.spec_from_loader("import_gmd", loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


def vlq(value):
    out = [value & 0x7F]
    value >>= 7
    while value:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    return bytes(reversed(out))


def midi(events, ppq=480):
    """events are (absolute tick, payload bytes)."""
    body = bytearray()
    last = 0
    for tick, payload in sorted(events):
        body += vlq(tick - last)
        body += payload
        last = tick
    body += vlq(0) + b"\xff\x2f\x00"
    track = b"MTrk" + len(body).to_bytes(4, "big") + body
    header = b"MThd" + (6).to_bytes(4, "big") + (0).to_bytes(2, "big") + (1).to_bytes(2, "big")
    header += int(ppq).to_bytes(2, "big")
    return header + track


def tempo(bpm):
    microseconds = int(round(60_000_000 / bpm))
    return b"\xff\x51\x03" + microseconds.to_bytes(3, "big")


def note(pitch, velocity):
    return bytes((0x99, pitch, velocity))


class ImportTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mod = importer()

    def test_weighted_median_follows_the_stronger_hit(self):
        self.assertEqual(self.mod.weighted_median([(0, 10), (40, 100)]), 40)
        self.assertEqual(self.mod.weighted_median([(0, 1), (40, 1)]), 20)

    def test_steady_late_sixteenth_is_kept(self):
        events = [(0, tempo(100))]
        for bar in range(8):
            for step in range(16):
                tick = bar * 1920 + step * 120 + (20 if step % 2 else 0)
                events.append((tick, note(42, 90 if step % 2 else 110)))
        result = self.mod.extract_take(midi(events), 100)
        self.assertIsInstance(result, dict, result)
        self.assertEqual(result["resolution"], 16)
        self.assertEqual(result["slots"][1]["offset_ticks"], 40)
        self.assertEqual(result["slots"][0]["offset_ticks"], 0)
        self.assertGreater(result["slots"][0]["velocity_pct"], result["slots"][1]["velocity_pct"])

    def test_triplet_feel_uses_the_eighth_grid(self):
        events = [(0, tempo(120))]
        for bar in range(8):
            for beat in range(4):
                origin = bar * 1920 + beat * 480
                events.append((origin, note(36, 110)))
                events.append((origin + 320, note(42, 80)))
        result = self.mod.extract_take(midi(events), 120)
        self.assertIsInstance(result, dict, result)
        self.assertEqual(result["resolution"], 8)
        self.assertEqual(result["slots"][1]["offset_ticks"], 160)

    def test_high_variance_and_tempo_drift_are_refused(self):
        events = [(0, tempo(120))]
        for bar in range(8):
            sign = 1 if bar % 2 == 0 else -1
            for step in range(16):
                tick = bar * 1920 + step * 120 + (50 * sign if step == 0 else 0)
                events.append((tick, note(42, 100)))
        self.assertEqual(self.mod.extract_take(midi(events), 120), "high variance")
        drifting = [(0, tempo(120)), (1920, tempo(140))]
        for step in range(64):
            drifting.append((step * 120, note(36, 100)))
        self.assertEqual(self.mod.extract_take(midi(drifting), 130), "tempo drifts")

    def test_fills_odd_meters_and_unmapped_styles_are_skipped(self):
        row = {
            "beat_type": "fill", "time_signature": "4-4", "style": "funk",
            "bpm": "100", "id": "x", "midi_filename": "missing.mid", "drummer": "drummer1",
        }
        self.assertIsNone(self.mod.consider(Path("."), row))
        row = dict(row, beat_type="beat", time_signature="3-4")
        self.assertIsNone(self.mod.consider(Path("."), row))
        row = dict(row, time_signature="4-4", style="country")
        self.assertIsNone(self.mod.consider(Path("."), row))
        self.assertEqual(self.mod.category_for_style("jazz/swing"), "swing")
        self.assertEqual(self.mod.category_for_style("latin/brazilian-samba"), "african")
        self.assertEqual(self.mod.category_for_style("funk/purdieshuffle"), "shuffle")


if __name__ == "__main__":
    unittest.main()
