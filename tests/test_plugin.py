"""Host-level tests using the actual VST2 entry point and fake MPC bridge."""

from array import array
import copy
import ctypes as ct
import gzip
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import wave

from test_cli import FakeBridge


PLUGIN = Path(sys.argv.pop(1)).resolve()
ROOT = Path(__file__).resolve().parents[1]
PARAM_DEFS = json.loads((ROOT / "vst" / "params.json").read_text())["params"]
PARAMS = {param["key"]: i for i, param in enumerate(PARAM_DEFS)}
GROOVE_MAX = next(param["max"] for param in PARAM_DEFS if param["key"] == "groove")
TARGET_MAX = next(param["max"] for param in PARAM_DEFS if param["key"] == "target")


def factory_presets():
    spec = importlib.util.spec_from_file_location("build_presets", ROOT / "tools" / "build_presets.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.ordered((ROOT / "grooves").glob("*.json"))


def category_presets(category):
    return [
        path for path in factory_presets()
        if (json.loads(path.read_text()).get("category") or "other") == category
    ]
PTR = ct.c_void_p
INT = ct.c_int32
FLOAT = ct.c_float
DISPATCH = ct.CFUNCTYPE(ct.c_ssize_t, PTR, INT, INT, ct.c_ssize_t, PTR, FLOAT)
SET = ct.CFUNCTYPE(None, PTR, INT, FLOAT)
GET = ct.CFUNCTYPE(FLOAT, PTR, INT)
AUDIO = ct.POINTER(ct.POINTER(FLOAT))
PROCESS = ct.CFUNCTYPE(None, PTR, AUDIO, AUDIO, INT)


class AEffect(ct.Structure):
    _fields_ = [
        ("magic", INT), ("dispatch", DISPATCH), ("process", PROCESS),
        ("set", SET), ("get", GET), ("programs", INT), ("params", INT),
        ("inputs", INT), ("outputs", INT), ("flags", INT),
        ("reserved1", ct.c_ssize_t), ("reserved2", ct.c_ssize_t),
        ("delay", INT), ("real", INT), ("offline", INT), ("ratio", FLOAT),
        ("object", PTR), ("user", PTR), ("uid", INT), ("version", INT),
        ("replace", PROCESS),
    ]


class Host:
    def __init__(self, library):
        self.lib = ct.CDLL(str(library))
        self.master = DISPATCH(lambda *_: 0)
        self.lib.VSTPluginMain.argtypes = [DISPATCH]
        self.lib.VSTPluginMain.restype = ct.POINTER(AEffect)
        self.fx = self.lib.VSTPluginMain(self.master)
        assert self.fx and self.fx.contents.magic == 0x56737450
        self.dispatch(0)

    def dispatch(self, op, param=0, n=0, buffer=None):
        return self.fx.contents.dispatch(self.fx, op, param, n, buffer, 0)

    def close(self):
        if self.fx:
            self.dispatch(1)
            self.fx = None

    def set(self, key, norm):
        self.fx.contents.set(self.fx, PARAMS[key], norm)

    def get(self, key):
        return self.fx.contents.get(self.fx, PARAMS[key])

    def display(self, key):
        text = ct.create_string_buffer(80)
        self.dispatch(7, PARAMS[key], buffer=text)
        return text.value.decode("utf-8", "replace")

    def tap(self, key):
        self.set(key, 1)
        self.set(key, 0)

    def save(self):
        chunk = PTR()
        size = self.dispatch(23, buffer=ct.byref(chunk))
        return ct.string_at(chunk, size)

    def load(self, chunk):
        self.dispatch(24, n=len(chunk), buffer=ct.create_string_buffer(chunk))

    def audio(self, count=37):
        samples = (FLOAT * count)(*(0.618 * ((i % 7) - 3.1) for i in range(count)))
        left, right = (FLOAT * count)(), (FLOAT * count)()
        ports = ct.POINTER(FLOAT) * 2
        self.fx.contents.replace(self.fx, ports(samples, samples), ports(left, right), count)
        assert bytes(left) == bytes(samples) == bytes(right)


class PluginTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="groove-vst.", dir="/tmp")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.grooves = self.root / "Groover"
        self.grooves.mkdir()
        self.legacy_grooves = self.root / "Groove"
        self.lib = self.root / PLUGIN.name
        shutil.copy2(PLUGIN, self.lib)
        self.sock = self.root / "sock"
        server = self.server = FakeBridge(self.sock)
        self.addCleanup(server.server_close)
        thread = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.01})
        thread.start()
        self.addCleanup(thread.join, 2)
        self.addCleanup(server.shutdown)
        env = patch.dict(os.environ, MPC_EXT_SOCK=str(self.sock))
        env.start()
        self.addCleanup(env.stop)

    def open(self):
        host = Host(self.lib)
        self.addCleanup(host.close)
        self.wait_status(host, "Ready")
        return host

    def wait_status(self, host, prefix):
        end = time.monotonic() + 5
        while time.monotonic() < end:
            host.audio()
            status = host.display("status")
            if status.startswith(prefix):
                return status
            time.sleep(0.01)
        self.fail(f"expected {prefix!r}; got {status!r}")

    def writes(self):
        return [line for line in self.server.log if line[0] in ("SET_LEN", "REPLACE")]

    def write_groove(self, file, name, category=None):
        data = json.loads((ROOT / "grooves" / "swing-62.json").read_text())
        data["name"] = name
        if category is None:
            data.pop("category", None)
        else:
            data["category"] = category
        data["slots"][1].update(offset_ticks=31, velocity_pct=60)
        (self.grooves / file).write_text(json.dumps(data))

    def test_triggers_are_momentary_non_automatable_and_neutral_on_cold_load(self):
        host = self.open()
        self.assertEqual(host.fx.contents.params, len(PARAMS))
        self.assertEqual((host.fx.contents.inputs, host.fx.contents.outputs, host.fx.contents.delay), (2, 2, 0))
        chunk = host.save()
        for key in ("apply", "undo", "hum_new_seed", "rescan", "wav_extract"):
            index = PARAMS[key]
            self.assertEqual(host.dispatch(26, index), 0)
            self.assertEqual(host.dispatch(0x7F01, index), 1)
            self.assertEqual(host.get(key), 0)
        host.load(chunk)
        host.set("pad", 1)
        host.set("pad", 0)
        for key in ("apply", "apply", "undo", "undo"):
            host.tap(key)
        time.sleep(0.55)
        self.assertEqual(host.save(), chunk)
        self.assertEqual(self.writes(), [])
        self.assertFalse((self.grooves / ".undo").exists())

    def test_chunk_restore_revokes_armed_apply_and_undo(self):
        host = self.open()
        before = copy.deepcopy(self.server.clips)
        chunk = host.save()
        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        self.assertEqual(self.writes(), [])

        host.load(chunk)
        host.tap("apply")  # stale incoming high after restoring the persistent chunk
        self.wait_status(host, "Preview")
        self.wait_status(host, "Tap Apply again")
        self.assertEqual(self.server.clips, before)
        host.tap("apply")
        self.wait_status(host, "Applied to 1 clips")
        applied = copy.deepcopy(self.server.clips)
        self.assertNotEqual(applied, before)

        host.tap("undo")
        self.wait_status(host, "Tap Undo again")
        host.load(chunk)
        host.tap("undo")
        self.wait_status(host, "Undo preview")
        self.wait_status(host, "Tap Undo again")
        self.assertEqual(self.server.clips, applied)
        host.tap("undo")
        self.wait_status(host, "Restored 1 clips")
        self.assertEqual(self.server.clips, before)
        self.assertTrue(all(line[-1] == "if_epoch=41" for line in self.writes()))

    def test_user_templates_and_saved_selection_survive_new_file_order(self):
        (self.grooves / "01-invalid.json").write_text("{bad")
        self.write_groove("20-pocket.json", "User pocket")
        host = self.open()
        self.assertIn("User grooves: 1 loaded, 1 skipped", host.display("preview"))
        other_count = len(category_presets("other"))
        host.set("groove", other_count / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "User pocket")
        chunk = host.save()
        host.close()

        self.write_groove("10-added.json", "New first file")
        host = self.open()
        host.load(chunk)
        self.assertEqual(host.display("groove"), "User pocket")
        self.assertAlmostEqual(host.get("groove"), (other_count + 1) / GROOVE_MAX)

        host.set("amount", 0)
        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        host.tap("apply")
        self.wait_status(host, "Applied to 1 clips")
        length, loop, notes = self.server.clips[0, 0]
        self.assertEqual((length, loop), (3840, 0))
        self.assertIn((243, 42, 54, 125, 60), notes)  # accent only, original tick and gate

    def test_numbered_target_uses_current_row_and_keeps_velocity_at_zero(self):
        self.server.selected = (0, 1)
        host = self.open()
        # Live tracks: 0=Selected, 1="1: Kit One", 2="3: Keys = Pad" (col 2), 3="5: Empty", 4=All
        host.set("target", 2 / TARGET_MAX)
        self.assertEqual(host.display("target"), "3: Keys = Pad")
        host.set("category", 0 / 6)  # Swing
        swing = next(index for index, path in enumerate(category_presets("swing")) if path.stem == "swing-62")
        host.set("groove", swing / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Swing 62%")
        host.set("velocity", 0)
        before = copy.deepcopy(self.server.clips)
        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        self.assertIn("Row 1", host.display("preview"))
        host.tap("apply")
        self.wait_status(host, "Applied to 1 clips")
        self.assertEqual(self.server.clips[2, 1], (2880, 0, [(778, 55, 70, 80, 100)]))
        for target in before.keys() - {(2, 1)}:
            self.assertEqual(self.server.clips[target], before[target])

    def test_dynamic_target_fallback_and_reorder_safety(self):
        # 1. Live track list skips audio tracks and displays real names
        host = self.open()
        self.assertEqual(host.display("target"), "Selected")
        host.set("target", 1 / TARGET_MAX)
        self.assertEqual(host.display("target"), "1: Kit One")
        host.set("target", 2 / TARGET_MAX)
        self.assertEqual(host.display("target"), "3: Keys = Pad")
        host.set("target", 3 / TARGET_MAX)
        self.assertEqual(host.display("target"), "5: Empty")
        host.set("target", 4 / TARGET_MAX)
        self.assertEqual(host.display("target"), "All")

        # 2. Reordering tracks refuses to write to the wrong track
        host.set("target", 2 / TARGET_MAX)
        self.assertEqual(host.display("target"), "3: Keys = Pad")
        self.server.tracks_list = [
            (0, "drum", "Kit One", "", "010203"),
            (2, "plugin", "Digifex", "Digifex", "000000"),
            (4, "midi", "Keys = Pad", "", "000000"),
        ]
        self.server.revision += 1
        before = copy.deepcopy(self.server.clips)
        host.tap("apply")
        self.wait_status(host, "Target track changed or reordered")
        self.assertEqual(self.server.clips, before)
        host.close()

        # 3. Offline bridge shows clear message, disables Apply/Undo, falls back to fixed Target list
        with patch.dict(os.environ, MPC_EXT_SOCK=str(self.root / "missing.sock")):
            offline = Host(self.lib)
            self.addCleanup(offline.close)
            self.wait_status(offline, "Groover needs Clip Bridge 1.4+ to edit clips - see README")
            offline.set("target", 3 / TARGET_MAX)
            self.assertEqual(offline.display("target"), "Track 3")
            offline.set("target", 9 / TARGET_MAX)
            self.assertEqual(offline.display("target"), "Tracks 1–8")
            offline.set("target", 10 / TARGET_MAX)
            self.assertEqual(offline.display("target"), "All")
            # Apply and Undo are disabled when bridge is missing
            offline.tap("apply")
            offline.tap("undo")
            time.sleep(0.1)
            self.assertEqual(offline.display("status"), "Groover needs Clip Bridge 1.4+ to edit clips - see README")

    def test_drive_user_folder_readme_and_rescan_button(self):
        drive_root = self.root / "drive"
        vst_dir = drive_root / "VST2 Plugins" / "Stampman3000 - VST - Groover"
        vst_dir.mkdir(parents=True)
        drive_lib = vst_dir / PLUGIN.name
        shutil.copy2(PLUGIN, drive_lib)

        host = Host(drive_lib)
        self.addCleanup(host.close)
        self.wait_status(host, "Ready")
        drive_groover = drive_root / "Groover"
        self.assertTrue(drive_groover.is_dir())
        self.assertTrue((drive_groover / "README.txt").is_file())
        self.assertIn(".wav", (drive_groover / "README.txt").read_text())

        # Drop a new groove + a bad file into the drive Groover/ folder and tap Rescan
        data = json.loads((ROOT / "grooves" / "swing-62.json").read_text())
        data["name"] = "Drive Pocket"
        data.pop("category", None)
        (drive_groover / "01-drive.json").write_text(json.dumps(data))
        (drive_groover / "02-corrupt.json").write_text("{nope")

        host.tap("rescan")
        self.wait_status(host, "User grooves: 1 loaded, 1 skipped")
        other_count = len(category_presets("other"))
        host.set("groove", other_count / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Drive Pocket")

        # WAV tab: auto-discover loop-sized WAVs across nested drive folders, skip one-shots
        breaks_dir = drive_root / "Breaks" / "70s"
        breaks_dir.mkdir(parents=True)
        recordings = drive_root / "Recordings"
        recordings.mkdir()
        rate = 16000
        # 0.2s one-shot snare should be filtered out (< 0.8s)
        oneshot = array("h", [0]) * (rate // 5)
        with wave.open(str(breaks_dir / "snare-oneshot.wav"), "wb") as audio:
            audio.setparams((1, 2, rate, len(oneshot), "NONE", "not compressed"))
            audio.writeframes(oneshot.tobytes())

        samples = array("h", [0]) * (2 * rate)
        for step in range(16):
            shift = int(0.020 * rate) if (step % 2 == 1) else 0
            hit = step * (rate // 8) + shift
            for i in range(40):
                if hit + i < len(samples):
                    samples[hit + i] = int(26000 * (-1) ** i * (1 - i / 40))
        with wave.open(str(breaks_dir / "amen.wav"), "wb") as audio:
            audio.setparams((1, 2, rate, len(samples), "NONE", "not compressed"))
            audio.writeframes(samples.tobytes())
        with wave.open(str(recordings / "recorder-take.wav"), "wb") as audio:
            audio.setparams((1, 2, rate, len(samples), "NONE", "not compressed"))
            audio.writeframes(samples.tobytes())

        time.sleep(0.3)  # pass vst2_wrap.c momentary debounce_ms (250 ms)
        host.tap("rescan")
        end = time.monotonic() + 5
        while time.monotonic() < end:
            host.audio()
            if "Found 2 WAV loops in 2 folders" in host.display("wav_status"):
                break
            time.sleep(0.01)
        self.assertIn("Found 2 WAV loops in 2 folders", host.display("wav_status"))
        # Priority folder Recordings is first; Breaks/70s is second (snare-oneshot.wav was filtered out!)
        self.assertIn("Recordings", host.display("wav_folder"))
        self.assertEqual(host.display("wav_file"), "recorder-take.wav")

        host.set("wav_folder", 1 / 127)
        self.assertIn("Breaks/70s", host.display("wav_folder"))
        self.assertEqual(host.display("wav_file"), "amen.wav")

        # Switch back to Recordings for extraction test
        host.set("wav_folder", 0)
        self.assertEqual(host.display("wav_file"), "recorder-take.wav")

        # Set BPM = 120 (param value 120 - 29 = 91) and Bars = 1 Bar (option 1)
        host.set("wav_bpm", 91 / 271)
        self.assertEqual(host.display("wav_bpm"), "120 BPM")
        host.set("wav_bars", 1 / 3)
        host.tap("wav_extract")
        end = time.monotonic() + 5
        while time.monotonic() < end:
            host.audio()
            if host.display("wav_status").startswith("Extracted:"):
                break
            time.sleep(0.01)
        self.assertEqual(host.display("wav_status"), "Extracted: recorder-take")
        self.assertTrue((drive_groover / "recorder-take.json").is_file())
        self.assertEqual(host.display("groove"), "recorder-take")

    def test_user_wav_mid_agr_import_caching_and_bad_files(self):
        # 1. Synthetic swung 16th drum loop WAV (120 BPM, 1 bar = 2.0s at 16 kHz)
        # Offbeat 16ths shifted +20 ms = +38 ticks at 120 BPM (960 PPQ)
        rate = 16000
        samples = array("h", [0]) * (2 * rate)
        for step in range(16):
            shift = int(0.020 * rate) if (step % 2 == 1) else 0
            hit = step * (rate // 8) + shift
            for i in range(40):
                if hit + i < len(samples):
                    samples[hit + i] = int(26000 * (-1) ** i * (1 - i / 40))
        wav_path = self.grooves / "10-break.wav"
        with wave.open(str(wav_path), "wb") as audio:
            audio.setparams((1, 2, rate, len(samples), "NONE", "not compressed"))
            audio.writeframes(samples.tobytes())

        # 2. Synthetic Standard MIDI File (.mid) with +40 tick offbeat swing at 480 PPQ
        def vlq(n):
            out = [n & 0x7F]
            n >>= 7
            while n:
                out.append((n & 0x7F) | 0x80)
                n >>= 7
            return bytes(reversed(out))

        events = bytearray()
        last = 0
        for step in range(16):
            t = step * 120 + (20 if step % 2 == 1 else 0)  # +20 at 480 PPQ = +40 at 960 PPQ
            events += vlq(t - last) + bytes([0x99, 42, 100])
            events += vlq(10) + bytes([0x89, 42, 0])
            last = t + 10
        events += b"\x00\xFF\x2F\x00"
        midi = (b"MThd" + struct.pack(">IHHH", 6, 0, 1, 480) +
                b"MTrk" + struct.pack(">I", len(events)) + bytes(events))
        (self.grooves / "20-loop.mid").write_bytes(midi)

        # 3. Synthetic Ableton .agr (gzipped XML) with +50 tick offbeat swing
        xml_notes = "".join(
            f'<MidiNoteEvent Time="{step * 0.25 + (50 / 960 if step % 2 == 1 else 0):.6f}" '
            f'Duration="0.125" Velocity="100" />'
            for step in range(16)
        )
        agr_xml = (
            '<?xml version="1.0" encoding="UTF-8"?>'
            '<Ableton><Groove><TimingAmount Value="1" /><VelocityAmount Value="1" />'
            f'<LoopEnd Value="4" /><MidiClip>{xml_notes}</MidiClip></Groove></Ableton>'
        ).encode("utf-8")
        (self.grooves / "30-ableton.agr").write_bytes(gzip.compress(agr_xml))

        # 4. Corrupt files should be skipped cleanly without crashing
        (self.grooves / "90-bad.wav").write_bytes(b"not a wav")
        (self.grooves / "91-bad.mid").write_bytes(b"not a midi")
        (self.grooves / "92-bad.agr").write_bytes(b"\x1f\x8bcorrupt gzip")

        host = self.open()
        self.assertIn("User grooves: 3 loaded, 3 skipped", host.display("preview"))
        # WAV extraction cached a JSON beside the WAV
        cache_json = self.grooves / "10-break.json"
        self.assertTrue(cache_json.is_file())
        cached = json.loads(cache_json.read_text())
        self.assertGreater(cached["slots"][1]["offset_ticks"], 25)

        # All 3 imported grooves appear in Other/User after the factory 'other' presets
        other_count = len(category_presets("other"))
        host.set("groove", other_count / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "10-break")
        host.set("groove", (other_count + 1) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "20-loop")
        host.set("groove", (other_count + 2) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "30-ableton")

        # Applying the imported .mid groove writes the expected +40 tick offset to the fake clip
        host.set("groove", (other_count + 1) / GROOVE_MAX)
        host.set("amount", 100 / 200)
        host.set("velocity", 0)
        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        host.tap("apply")
        self.wait_status(host, "Applied to 1 clips")
        _, _, notes = self.server.clips[0, 0]
        # Original note at tick 243 (step 1 = 240) moves to 240 + 40 = 280
        self.assertEqual(notes[1][0], 280)

    def test_category_grouping_and_missing_category_defaults_to_other_user(self):
        self.write_groove("01-jazz.json", "Blue Note", category="Jazz")
        self.write_groove("02-funk.json", "JB Pocket", category="Funk")
        self.write_groove("03-plain.json", "Plain User")
        # Legacy Groove/ folder is also read as a fallback
        self.legacy_grooves.mkdir()
        legacy = json.loads((ROOT / "grooves" / "swing-62.json").read_text())
        legacy["name"] = "Legacy African"
        legacy["category"] = "African"
        (self.legacy_grooves / "04-legacy.json").write_text(json.dumps(legacy))
        host = self.open()

        # Default category Other/User holds grooves without a category field
        self.assertEqual(host.display("category"), "Other/User")
        other_count = len(category_presets("other"))
        host.set("groove", other_count / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Plain User")

        # All 7 factory categories are populated and user grooves append to their category
        for idx, (label, key) in enumerate([
            ("Swing", "swing"), ("Shuffle", "shuffle"), ("Jazz", "jazz"),
            ("Hip Hop", "hiphop"), ("African", "african"), ("Funk", "funk"), ("Other/User", "other"),
        ]):
            host.set("category", idx / 6)
            self.assertEqual(host.display("category"), label)
            self.assertNotEqual(host.display("groove"), "Empty (0 grooves)")
            self.assertGreater(len(category_presets(key)), 0)

        # User Jazz groove appears after factory Jazz presets
        host.set("category", 2 / 6)  # Jazz
        host.set("groove", len(category_presets("jazz")) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Blue Note")

        # User Funk groove appears after factory Funk presets
        host.set("category", 5 / 6)  # Funk
        host.set("groove", len(category_presets("funk")) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "JB Pocket")

        # Legacy Groove/ fallback groove shows up after factory African presets
        host.set("category", 4 / 6)  # African
        host.set("groove", len(category_presets("african")) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Legacy African")

    def test_humaniser_determinism_and_single_undo_after_groove_plus_humanise(self):
        host = self.open()
        before = copy.deepcopy(self.server.clips)

        # Configure Groove (Swing 62 at 100%) + Humaniser (12t, 20%, seed 42, tight on)
        host.set("category", 0 / 6)  # Swing
        swing = next(index for index, path in enumerate(category_presets("swing")) if path.stem == "swing-62")
        host.set("groove", swing / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Swing 62%")
        host.set("amount", 100 / 200)
        host.set("velocity", 100 / 100)
        host.set("hum_timing", 12 / 60)
        host.set("hum_velocity", 20 / 100)
        host.set("hum_seed", (42 - 1) / 998)
        host.set("hum_tight", 1)
        self.assertIn("12t (", host.display("hum_timing"))
        self.assertIn("ms)", host.display("hum_timing"))

        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        self.assertIn("Preview:", host.display("preview"))
        host.tap("apply")
        self.wait_status(host, "Applied to 1 clips")
        first_run = copy.deepcopy(self.server.clips)
        self.assertNotEqual(first_run, before)

        # Single Undo restores original notes before both Groove and Humaniser
        host.tap("undo")
        self.wait_status(host, "Tap Undo again")
        host.tap("undo")
        self.wait_status(host, "Restored 1 clips")
        self.assertEqual(self.server.clips, before)

        # Re-applying with the same seed reproduces the exact same result
        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        host.tap("apply")
        self.wait_status(host, "Applied to 1 clips")
        self.assertEqual(self.server.clips, first_run)

        # New Seed button changes hum_seed
        old_seed = host.get("hum_seed")
        host.tap("hum_new_seed")
        host.audio()
        self.assertNotEqual(host.get("hum_seed"), old_seed)

    def test_changed_project_after_preview_leaves_clips_alone(self):
        host = self.open()
        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        self.server.epoch += 1
        host.tap("apply")
        self.wait_status(host, "the MPC project epoch changed")
        self.assertEqual(self.writes(), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
