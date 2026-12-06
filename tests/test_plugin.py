"""Host-level tests using the actual VST2 entry point and fake MPC bridge."""

import copy
import ctypes as ct
import gzip
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

from test_cli import FakeBridge


PLUGIN = Path(sys.argv.pop(1)).resolve()
ROOT = Path(__file__).resolve().parents[1]
PARAM_DEFS = json.loads((ROOT / "vst" / "params.json").read_text())["params"]
PARAMS = {param["key"]: i for i, param in enumerate(PARAM_DEFS)}
GROOVE_MAX = next(param["max"] for param in PARAM_DEFS if param["key"] == "groove")
CATEGORY_MAX = next(param["max"] for param in PARAM_DEFS if param["key"] == "category")
TARGET_MAX = next(param["max"] for param in PARAM_DEFS if param["key"] == "target")
BASE_MAX = next(len(param["options"]) - 1 for param in PARAM_DEFS if param["key"] == "base")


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
        for key in ("apply", "undo", "hum_new_seed", "rescan"):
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
        host.set("category", 0 / CATEGORY_MAX)  # Swing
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
        readme_text = (drive_groover / "README.txt").read_text()
        self.assertIn(".mid", readme_text)
        self.assertIn(".agr", readme_text)
        self.assertNotIn(".wav", readme_text)

        # Drop top-level + subfolder grooves + a bad file, then tap Rescan
        def write_user(path, name):
            path.parent.mkdir(parents=True, exist_ok=True)
            data = json.loads((ROOT / "grooves" / "swing-62.json").read_text())
            data["name"] = name
            data.pop("category", None)
            path.write_text(json.dumps(data))

        write_user(drive_groover / "01-drive.json", "Drive Pocket")
        write_user(drive_groover / "MPC" / "swing-16-58.json", "Swing 16-58")
        write_user(drive_groover / "AKAI" / "tight-16.json", "Tight 16")
        (drive_groover / "02-corrupt.json").write_text("{nope")

        host.tap("rescan")
        self.wait_status(host, "User grooves: 3 loaded, 1 skipped")
        other_count = len(category_presets("other"))
        # Loose files stay in Other/User; subfolders become their own sorted categories (7=AKAI, 8=MPC)
        host.set("category", 6 / CATEGORY_MAX)
        self.assertEqual(host.display("category"), "Other/User")
        host.set("groove", other_count / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Drive Pocket")

        host.set("category", 7 / CATEGORY_MAX)
        self.assertEqual(host.display("category"), "AKAI")
        host.set("groove", 0)
        self.assertEqual(host.display("groove"), "Tight 16")

        host.set("category", 8 / CATEGORY_MAX)
        self.assertEqual(host.display("category"), "MPC")
        host.set("groove", 0)
        self.assertEqual(host.display("groove"), "Swing 16-58")

        # Saved project referencing a folder category that later disappears falls back safely to Other/User
        chunk = host.save()
        host.close()
        shutil.rmtree(drive_groover / "MPC")
        host2 = Host(drive_lib)
        self.addCleanup(host2.close)
        self.wait_status(host2, "Ready")
        host2.load(chunk)
        self.assertEqual(host2.display("category"), "Other/User")

    def test_user_mid_agr_import_and_bad_files(self):
        # 1. Synthetic Standard MIDI File (.mid) with +40 tick offbeat swing at 480 PPQ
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

        # 2. Synthetic Ableton .agr (gzipped XML) with +50 tick offbeat swing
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

        # 3. Corrupt .mid/.agr are skipped cleanly; .wav is ignored on MPC (use Mac droplet)
        (self.grooves / "90-ignored.wav").write_bytes(b"not a wav")
        (self.grooves / "91-bad.mid").write_bytes(b"not a midi")
        (self.grooves / "92-bad.agr").write_bytes(b"\x1f\x8bcorrupt gzip")

        host = self.open()
        self.assertIn("User grooves: 2 loaded, 2 skipped", host.display("preview"))

        other_count = len(category_presets("other"))
        host.set("groove", other_count / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "20-loop")
        host.set("groove", (other_count + 1) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "30-ableton")

        # Applying the imported .mid groove writes the expected +40 tick offset to the fake clip
        host.set("groove", other_count / GROOVE_MAX)
        host.set("amount", 100 / 200)
        host.set("velocity", 0)
        host.set("quantize", 1.0)
        host.tap("apply")
        self.wait_status(host, "Tap Apply again")
        host.tap("apply")
        self.wait_status(host, "Applied to 1 clips")
        _, _, notes = self.server.clips[0, 0]
        # Original note at tick 243 quantized to step 1 (240) + 40 = 280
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
            host.set("category", idx / CATEGORY_MAX)
            self.assertEqual(host.display("category"), label)
            self.assertNotEqual(host.display("groove"), "Empty (0 grooves)")
            self.assertGreater(len(category_presets(key)), 0)

        # User Jazz groove appears after factory Jazz presets
        host.set("category", 2 / CATEGORY_MAX)  # Jazz
        host.set("groove", len(category_presets("jazz")) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Blue Note")

        # User Funk groove appears after factory Funk presets
        host.set("category", 5 / CATEGORY_MAX)  # Funk
        host.set("groove", len(category_presets("funk")) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "JB Pocket")

        # Legacy Groove/ fallback groove shows up after factory African presets
        host.set("category", 4 / CATEGORY_MAX)  # African
        host.set("groove", len(category_presets("african")) / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Legacy African")

    def test_humaniser_determinism_and_single_undo_after_groove_plus_humanise(self):
        host = self.open()
        before = copy.deepcopy(self.server.clips)

        # Configure Base (1/16) + Quantize (100%) + Groove (Swing 62 at 100%) + Humaniser (12t, 20%, seed 42, tight on)
        host.set("category", 0 / CATEGORY_MAX)  # Swing
        swing = next(index for index, path in enumerate(category_presets("swing")) if path.stem == "swing-62")
        host.set("groove", swing / GROOVE_MAX)
        self.assertEqual(host.display("groove"), "Swing 62%")
        host.set("base", 4 / BASE_MAX)  # 1/16
        self.assertEqual(host.display("base"), "1/16")
        host.set("quantize", 1.0)
        self.assertEqual(host.display("quantize"), "100")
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

    def test_agr_convert_cli_binary_matches_xml(self):
        # Construct matching synthetic XML and binary (ab1e5678) .agr fixtures
        src_dir = self.root / "agr_in" / "Style"
        out_dir = self.root / "agr_out"
        src_dir.mkdir(parents=True)

        notes = [
            (step * 0.25 + (30 / 960 if step % 2 == 1 else 0.0), 110.0 if step % 2 == 0 else 85.0)
            for step in range(16)
        ]

        # 1. XML .agr (gzipped)
        xml_notes = "".join(
            f'<MidiNoteEvent Time="{t:.6f}" Duration="0.125" Velocity="{v:.1f}" IsEnabled="true" />'
            for t, v in notes
        )
        agr_xml = (
            '<?xml version="1.0" encoding="UTF-8"?>'
            '<Ableton><Groove>'
            '<Base Value="3" /><QuantizationAmount Value="50" />'
            '<TimingAmount Value="100" /><RandomAmount Value="10" /><VelocityAmount Value="100" />'
            f'<LoopEnd Value="4" /><MidiClip>{xml_notes}</MidiClip>'
            '</Groove></Ableton>'
        ).encode("utf-8")
        (src_dir / "synthetic_xml.agr").write_bytes(gzip.compress(agr_xml))

        # 2. Binary ab1e5678 .agr with identical MidiClip LoopEnd, MidiNoteEvents, and trailing Groove fields
        mc_block = b"\x08MidiClip" + b"\x00" * (45 - 9) + struct.pack("<d", 4.0)
        note_bytes = b"".join(struct.pack("<ddffB", t, 0.125, v, 64.0, 1) for t, v in notes)
        kt_block = b"\x08KeyTrack" + struct.pack("<I", len(notes)) + b"\x00\x01\x0dMidiNoteEvent" + note_bytes
        trailing = struct.pack("<Iffff", 3, 50.0, 100.0, 10.0, 100.0) + b"\x00" * 12
        agr_bin = b"\xab\x1e\x56\x78" + b"\x00" * 12 + mc_block + kt_block + trailing
        (src_dir / "synthetic_bin.agr").write_bytes(agr_bin)

        res = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "groover-agr-convert"), str(self.root / "agr_in"), "-o", str(out_dir)],
            capture_output=True, text=True, check=True,
        )
        self.assertIn("Converted 2 grooves, skipped 0", res.stdout)

        xml_doc = json.loads((out_dir / "Style" / "synthetic_xml.json").read_text())
        bin_doc = json.loads((out_dir / "Style" / "synthetic_bin.json").read_text())
        for key in ("bars", "resolution", "base", "quantize_pct", "timing_amount", "velocity_amount", "random_amount", "slots"):
            self.assertEqual(bin_doc[key], xml_doc[key])
        self.assertEqual(bin_doc["base"], "1/16")
        self.assertEqual(bin_doc["quantize_pct"], 50)
        self.assertEqual(bin_doc["slots"][1]["offset_ticks"], 30)


if __name__ == "__main__":
    unittest.main(verbosity=2)
