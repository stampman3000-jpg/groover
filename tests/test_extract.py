"""Generate synthetic WAVs in build/ and exercise the command-line extractor."""

from array import array
import json
import math
from pathlib import Path
import random
import re
import subprocess
import sys
import unittest
import wave


EXTRACT = Path(sys.argv.pop(1)).resolve()
FIXTURES = Path(sys.argv.pop(1)) / "test-wavs"


def fixture(name, bpm, bars, resolution, cycles, *, rate=48000, stereo=False, width=2,
            padding_ms=0, drift=0):
    FIXTURES.mkdir(parents=True, exist_ok=True)
    path = FIXTURES / (name + ".wav")
    loop_frames = round(240 * bars * len(cycles) * rate / bpm)
    padding = round(padding_ms * rate / 1000)
    frames = loop_frames + padding
    output = [0.0] * frames
    tick_frames = rate * 60 / (960 * bpm)
    for cycle, hits in enumerate(cycles):
        for slot, (offset, gain, frequency) in hits.items():
            tick = cycle * bars * 3840 + slot * (3840 // resolution) + offset
            phase = time_phase = tick * tick_frames / loop_frames
            for _ in range(5):
                time_phase = phase - drift / 200 * time_phase * (time_phase - 1)
            first = padding + round(time_phase * loop_frames) % loop_frames
            noise = random.Random(slot * 31 + cycle)
            for i in range(min(round(rate * 0.016), frames - first)):
                t = i / rate
                attack = min(1, (t + 1 / rate) / 0.0005)
                carrier = math.sin(2 * math.pi * t * frequency) if frequency else noise.uniform(-1, 1)
                output[first + i] += gain * attack * math.exp(-t / 0.004) * carrier
    scale = (1 << (width * 8 - 1)) - 1
    pcm = [int(max(-1, min(1, sample)) * scale) for sample in output]
    if stereo:
        # Opposite phase in the two channels should not cancel the transients.
        pcm = [channel for sample in pcm for channel in (sample, -sample)]
    if width == 2:
        packed = array("h", pcm)
        if sys.byteorder != "little":
            packed.byteswap()
        raw = packed.tobytes()
    else:
        raw = b"".join(sample.to_bytes(width, "little", signed=True) for sample in pcm)
    with wave.open(str(path), "wb") as writer:
        writer.setparams((2 if stereo else 1, width, rate, frames, "NONE", "not compressed"))
        writer.writeframes(raw)
    return path


def extract(path, *args):
    return subprocess.run([EXTRACT, path, *map(str, args)], capture_output=True, text=True, timeout=30)


class ExtractionTest(unittest.TestCase):
    def assert_offsets(self, slots, expected, tolerance=3):
        for i, (offset, _, _) in expected.items():
            actual = slots[i]["offset_ticks"]
            self.assertLessEqual(abs(actual - offset), tolerance, f"slot {i + 1}: {actual} vs {offset}")
        for i, slot in enumerate(slots):
            if i not in expected:
                self.assertEqual(slot, {"offset_ticks": 0, "velocity_pct": 100}, f"unplayed slot {i + 1}")

    def test_mono_known_tempo_recovers_mixed_transients(self):
        hits = {0: (0, .73, 91), 1: (23, .35, 0), 3: (-18, .20, 0), 4: (38, .60, 810),
                7: (16, .44, 0), 8: (-13, .66, 97), 12: (47, .55, 930), 15: (-24, .46, 0)}
        wav = fixture("one-bar-mono", 120, 1, 16, [hits], rate=44100)
        run = extract(wav, "--bpm", 120, "--bars", 1)
        self.assertEqual(run.returncode, 0, run.stderr)
        data = json.loads(run.stdout)
        self.assertEqual((data["bars"], data["resolution"], data["name"]), (1, 16, "one-bar-mono"))
        self.assertIn("Detected 8 onsets", run.stderr)
        self.assert_offsets(data["slots"], hits)
        self.assertGreater(data["slots"][15]["velocity_pct"], data["slots"][3]["velocity_pct"])

    def test_stereo_fine_grid_and_unknown_tempo(self):
        hits = {0: (0, .8, 120), 1: (9, .40, 0), 6: (-14, .5, 900), 12: (19, .5, 0),
                17: (10, .6, 120), 26: (-15, .65, 0), 30: (14, .5, 1000),
                32: (5, .6, 130), 39: (-17, .45, 0), 48: (6, .72, 120), 61: (16, .45, 700)}
        wav = fixture("two-bars-stereo-24", 137, 2, 32, [hits], stereo=True, width=3)
        destination = FIXTURES / "two-bars.json"
        run = extract(wav, "--bars", 2, "--resolution", 32, "-o", destination)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(run.stdout, "")
        estimate = re.search(r"Estimated BPM ([0-9.]+), (\w+) confidence", run.stderr)
        self.assertIsNotNone(estimate, run.stderr)
        self.assertAlmostEqual(float(estimate[1]), 137, places=2)
        self.assertIn(estimate[2], ("medium", "high"))
        self.assertIn("Detected 11 onsets", run.stderr)
        self.assert_offsets(json.loads(destination.read_text())["slots"], hits)

    def test_repeated_cycles_average_and_wrap_a_pickup(self):
        one = {0: (-45, .4, 0), 2: (12, .6, 800), 6: (20, .7, 100)}
        two = {0: (-35, .4, 0), 2: (26, .6, 800), 6: (-10, .7, 100)}
        wav = fixture("repeated-eighths", 108, 1, 8, [one, two])
        run = extract(wav, "--bpm", 108, "--resolution", 8, "--downbeat-ms", 0, "--timing-weight", 0)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn("Detected 6 onsets", run.stderr)
        self.assert_offsets(json.loads(run.stdout)["slots"], {0: (-40, 0, 0), 2: (19, 0, 0), 6: (5, 0, 0)})

    def test_sparse_material_reports_low_confidence(self):
        wav = fixture("sparse", 95, 1, 16, [{8: (0, .5, 100)}])
        run = extract(wav)
        self.assertEqual(run.returncode, 1, run.stderr)
        self.assertIn("low confidence", run.stderr)
        self.assertIn("Enter an explicit BPM", run.stderr)
        self.assertEqual(extract(wav, "--bpm", 95, "--downbeat-ms", 0).returncode, 0)

    def test_first_strong_hit_trims_padding_and_manual_override(self):
        hits = {0: (0, .9, 900), 1: (22, .4, 0), 7: (-18, .4, 0), 12: (29, .65, 810)}
        wav = fixture("leading-padding", 118, 1, 16, [hits], padding_ms=73)
        for params in ((), ("--downbeat-ms", 73)):
            run = extract(wav, "--bpm", 118, *params)
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assert_offsets(json.loads(run.stdout)["slots"], hits)

    def test_loud_hit_moves_timing_profile_without_changing_accents(self):
        one = {0: (0, .85, 810), 2: (33, .8, 810), 8: (0, .8, 810)}
        two = {0: (0, .85, 810), 2: (-33, .15, 810), 8: (0, .8, 810)}
        wav = fixture("weighted-timing", 120, 1, 16, [one, two])
        weighted = extract(wav, "--bpm", 120)
        equal = extract(wav, "--bpm", 120, "--timing-weight", 0)
        self.assertEqual(weighted.returncode, 0, weighted.stderr)
        self.assertEqual(equal.returncode, 0, equal.stderr)
        loud = json.loads(weighted.stdout)["slots"][2]
        even = json.loads(equal.stdout)["slots"][2]
        self.assertGreater(loud["offset_ticks"], 18)
        self.assertLessEqual(abs(even["offset_ticks"]), 3)
        self.assertEqual(loud["velocity_pct"], even["velocity_pct"])

    def test_a_straight_quarter_pulse_requires_explicit_tempo(self):
        hits = {i: (0, .8, 800) for i in range(0, 16, 4)}
        wav = fixture("ambiguous-pulse", 120, 1, 16, [hits])
        run = extract(wav)
        self.assertEqual(run.returncode, 1, run.stderr)
        self.assertIn("Half/double tempo is ambiguous", run.stderr)
        self.assertIn("Enter an explicit BPM", run.stderr)
        self.assertEqual(extract(wav, "--bpm", 120).returncode, 0)

    def test_linear_drift_warning_and_correction(self):
        hits = {i: (0, .8, 800) for i in range(0, 64, 4)}
        wav = fixture("drift-four-bars", 120, 4, 16, [hits], drift=3)
        corrected = extract(wav, "--bpm", 120, "--bars", 4)
        constant = extract(wav, "--bpm", 120, "--bars", 4, "--no-drift-fit")
        self.assertEqual(corrected.returncode, 0, corrected.stderr)
        self.assertEqual(constant.returncode, 0, constant.stderr)
        self.assertIn("fitted tempo drift is +", corrected.stderr)
        self.assert_offsets(json.loads(corrected.stdout)["slots"], hits)
        self.assertGreater(max(abs(slot["offset_ticks"]) for slot in json.loads(constant.stdout)["slots"]), 40)

    def test_silence_and_mismatched_tempo_fail(self):
        wav = fixture("silence", 140, 1, 16, [{}])
        run = extract(wav, "--bpm", 140)
        self.assertEqual(run.returncode, 1, run.stderr)
        self.assertIn("no percussive onsets", run.stderr)
        wav = fixture("wrong-length", 100, 1, 16, [{0: (0, .8, 110)}])
        run = extract(wav, "--bpm", 120)
        self.assertEqual(run.returncode, 1, run.stderr)
        self.assertIn("check the loop trim", run.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
