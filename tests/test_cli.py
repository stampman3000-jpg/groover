"""Run the native Groove CLI against a stateful fake v2 Unix socket."""

import copy
import json
import os
from pathlib import Path
import socketserver
import subprocess
import sys
import tempfile
import threading
import unittest


FALLBACK_CLIENT = Path(__file__).with_name("fake_clip_ctl.py").resolve()
CLIENT = os.environ.get("GROOVE_TEST_CLIENT", str(FALLBACK_CLIENT))
PROJECT_ROOT = Path(__file__).resolve().parents[1]


class RequestHandler(socketserver.StreamRequestHandler):
    def handle(self):
        for line in self.rfile:
            reply = self.server.command(line.decode().split(), self.rfile)
            self.wfile.write(reply.encode())


class FakeBridge(socketserver.UnixStreamServer):
    def __init__(self, filename):
        super().__init__(str(filename), RequestHandler)
        self.epoch = 41
        self.revision = 1
        self.selected = (0, 0)
        self.log = []
        self.fail = None
        self.manual_edit = None
        self.switch_on_replace = False
        self.truncate_read = False
        self.tracks_list = [
            (0, "drum", "Kit One", "", "010203"),
            (2, "plugin", "Keys = Pad", "Twenty", "000000"),
            (3, "audio", "Audio", "", "000000"),
            (4, "midi", "Empty", "", "000000"),
        ]
        self.clips = {
            # Notes are tick, pitch, velocity, duration and probability.
            (0, 0): (3840, 0, [(0, 36, 110, 95, 100), (243, 42, 90, 125, 60),
                               (260, 42, 68, 75, 100), (960, 38, 94, 120, 100)]),
            (2, 0): (7680, 7680, [(241, 64, 70, 400, 100), (720, 67, 88, 570, 100)]),
            (3, 0): (3840, 0, []),
            (0, 1): (1920, 0, [(240, 38, 100, 86, 100)]),
            (2, 1): (2880, 0, [(720, 55, 70, 80, 100)]),
        }

    def command(self, words, stream):
        name = words[0]
        self.log.append(words)
        if name == "HELLO":
            return (f"OK proto=2 fw=3.10.1.12 caps=native_clips_rw,tracks,epoch,set_len,meta "
                    f"epoch={self.epoch} rev={self.revision} ready=1 cols=5 rows=3 "
                    f"sel_col={self.selected[0]} sel_row={self.selected[1]} seq_mode={int(self.selected[1] == 0)}\n")
        if name == "TRACKS":
            lines = [
                f'TRACK col={col} type={kind} name="{tname}" plugin="{plug}" color={colhex}'
                for col, kind, tname, plug, colhex in self.tracks_list
            ]
            lines.append(f"END count={len(lines)}")
            return "\n".join(lines) + "\n"
        if name == "LIST":
            lines = []
            for (col, row), (length, loop, notes) in sorted(self.clips.items()):
                info = f"CLIP col={col} row={row} state=2 notes={len(notes)} len={length} sel=0"
                lines.append(info + (f" loop_len={loop}" if row == 0 else ""))
            return "\n".join([*lines, f"END count={len(lines)}", ""])

        key = tuple(map(int, words[1:3]))
        if key not in self.clips:
            return "ERR no_clip_at_slot\n"
        length, loop, notes = self.clips[key]
        if name == "READ":
            read = sorted(notes)[:2048]
            if self.truncate_read:
                read = read[:-1]
            lines = [f"NOTE tick={tick} note={pitch} vel={vel} len={gate} prob={prob}"
                     for tick, pitch, vel, gate, prob in read]
            return "\n".join([*lines, f"END count={len(lines)}", ""])

        if name == "SET_LEN":
            if words[-1] != f"if_epoch={self.epoch}":
                return "ERR epoch_mismatch\n"
            target = int(words[3])
            self.clips[key] = (target, target if key[1] == 0 else 0, notes)
            self.revision += 1
            return f"OK len={target}\n"
        if name == "REPLACE":
            pitch, start, end, count = map(int, words[3:7])
            assert pitch == -1 and 0 <= start <= end and 0 <= count <= 512
            inserted = []
            for _ in range(count):
                note, tick, vel, gate, prob = map(int, stream.readline().split())
                inserted.append((tick, note, vel, gate, prob))
            if self.switch_on_replace:
                self.epoch += 1
                self.switch_on_replace = False
            if words[-1] != f"if_epoch={self.epoch}":
                return "ERR epoch_mismatch\n"
            if self.fail == (key, end):
                self.fail = None
                return "ERR simulated_write_failure\n"

            kept = [note for note in notes if not start <= note[0] < end]
            self.clips[key] = (length, loop, sorted([*kept, *inserted]))
            if self.manual_edit is not None:
                edited_key, note = self.manual_edit
                self.clips[edited_key][2].append(note)
                self.manual_edit = None
            self.revision += 1
            return f"OK removed={len(notes) - len(kept)} added={count}\n"
        return "ERR unknown command\n"


class CliTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="groove-test.", dir="/tmp")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.socket = self.root / "sock"
        self.server = FakeBridge(self.socket)
        self.addCleanup(self.server.server_close)
        self.thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.02})
        self.thread.start()
        self.addCleanup(self.thread.join, 2)
        self.addCleanup(self.server.shutdown)
        self.state = self.root / "state"
        self.directory = self.root / "grooves"
        self.env = dict(os.environ, GROOVE_STATE_DIR=str(self.state), GROOVE_DIR=str(self.directory),
                        MPC_EXT_SOCK=str(self.socket), MPC_CLIP_CTL=CLIENT)

    def run_cli(self, *args, ok=True):
        result = subprocess.run([GROOVE, *map(str, args)], env=self.env, timeout=25,
                                text=True, capture_output=True)
        self.assertEqual(result.returncode, 0 if ok else 1, result.stderr)
        return result.stdout if ok else result.stderr

    def writes(self):
        return [line for line in self.server.log if line[0] in ("SET_LEN", "REPLACE")]

    def test_list_and_preview(self):
        self.directory.mkdir()
        data = json.loads((PROJECT_ROOT / "grooves" / "swing-62.json").read_text())
        data["name"] = "Saved test beat"
        (self.directory / "saved-beat.json").write_text(json.dumps(data))
        output = self.run_cli("list")
        self.assertIn("swing-62\tSwing 62%", output)
        self.assertIn("saved-beat\tSaved test beat", output)
        self.assertEqual(self.server.log, [])
        before = copy.deepcopy(self.server.clips)
        output = self.run_cli("--local", "dry-run", "saved-beat", "--amount", 75, "--tracks", "1,3")
        self.assertIn("Tick before", output)
        self.assertIn("2 clip(s) would change", output)
        self.assertEqual(self.server.clips, before)
        self.assertFalse(self.state.exists())
        self.assertEqual(self.writes(), [])

    def test_category_is_optional_and_checked(self):
        self.directory.mkdir()
        original = json.loads((PROJECT_ROOT / "grooves" / "straight-humanised.json").read_text())
        plain = dict(original)
        plain.pop("category", None)
        plain.pop("source", None)
        plain.pop("credit", None)
        plain["name"] = "No category"
        (self.directory / "no-category.json").write_text(json.dumps(plain))
        tagged = dict(original)
        tagged["name"] = "Tagged swing"
        tagged["category"] = "Hip-Hop"
        (self.directory / "tagged.json").write_text(json.dumps(tagged))
        (self.directory / "bad-category.json").write_text(json.dumps({**original, "name": "Bad", "category": "soul"}))
        output = self.run_cli("list")
        self.assertIn("no-category\tNo category", output)
        self.assertIn("tagged\tTagged swing", output)
        self.assertNotIn("bad-category", output)
        listed = subprocess.run([GROOVE, "list"], env=self.env, timeout=25, text=True, capture_output=True)
        self.assertEqual(listed.returncode, 0, listed.stderr)
        self.assertIn("invalid groove category", listed.stderr)
        self.run_cli("--local", "dry-run", "no-category", "--tracks", 1)

    def test_unequal_lengths_main_follow_and_probability_round_trip(self):
        before = copy.deepcopy(self.server.clips)
        output = self.run_cli("apply", "swing-62", "--tracks", "1,3", "--amount", 100)
        self.assertIn("Verified 4 notes on track 1, row 0", output)
        self.assertIn("Verified 2 notes on track 3, row 0", output)
        first = self.server.clips[0, 0]
        third = self.server.clips[2, 0]
        self.assertEqual(first[:2], (3840, 0))
        self.assertEqual(third[:2], (7680, 7680))
        self.assertEqual(first[2][1], (298, 42, 90, 1, 60))
        self.assertEqual(first[2][2], (299, 42, 68, 75, 100))
        self.assertEqual(third[2][0], (298, 64, 70, 400, 100))
        self.assertEqual([words[1:4] for words in self.writes() if words[0] == "SET_LEN"], [["2", "0", "7680"]])
        self.assertTrue(all(words[-1] == "if_epoch=41" for words in self.writes()))
        (snapshot,) = self.state.glob("*/undo-41.json")
        self.assertEqual(json.loads(snapshot.read_text())["clips"][0]["before"][1], [243, 42, 90, 125, 60])
        self.run_cli("undo")
        self.assertEqual(self.server.clips, before)
        self.assertFalse(snapshot.exists())
        self.assertIn("no Groove snapshot", self.run_cli("undo", ok=False))

    def test_all_tracks_in_a_clip_matrix_row(self):
        before = copy.deepcopy(self.server.clips)
        template = PROJECT_ROOT / "grooves" / "swing-58.json"
        self.run_cli("apply", template, "--all", "--row", 1, "--keep-feel")
        self.assertEqual(self.server.clips[0, 1], (1920, 0, [(278, 38, 100, 86, 100)]))
        self.assertEqual(self.server.clips[2, 1], (2880, 0, [(758, 55, 70, 80, 100)]))
        self.assertEqual(self.server.clips[0, 0], before[0, 0])
        self.run_cli("undo")
        self.assertEqual(self.server.clips, before)

    def test_zero_amount_and_invalid_selection_do_not_write(self):
        before = copy.deepcopy(self.server.clips)
        self.assertIn("No notes changed", self.run_cli("apply", "drunk", "--all", "--amount", 0))
        self.assertIn("audio track", self.run_cli("apply", "drunk", "--tracks", "1,4", ok=False))
        self.assertIn("has no clip", self.run_cli("apply", "drunk", "--tracks", 5, ok=False))
        self.assertEqual(self.server.clips, before)
        self.assertEqual(self.writes(), [])
        self.assertEqual(list(self.state.glob("*/*.json")), [])

    def test_hidden_notes_and_overlong_gates_restore(self):
        self.server.clips[2, 1] = (2880, 0, [(2690, 55, 70, 480, 100), (3000, 55, 70, 40, 100)])
        before = copy.deepcopy(self.server.clips)
        self.run_cli("apply", "swing-62", "--tracks", 3, "--row", 1)
        self.assertEqual(self.server.clips[2, 1], (2880, 0, [(2698, 55, 70, 182, 100), (3000, 55, 70, 40, 100)]))
        self.run_cli("undo")
        self.assertEqual(self.server.clips, before)
        self.assertTrue(all(words[0] == "REPLACE" for words in self.writes()))

    def test_rejects_truncated_reads(self):
        self.server.truncate_read = True
        output = self.run_cli("apply", "swing-62", "--tracks", 1, ok=False)
        self.assertIn("truncated read", output)
        self.assertEqual(self.writes(), [])

    def test_second_track_failure_rolls_back_and_keeps_previous_undo(self):
        pristine = copy.deepcopy(self.server.clips)
        self.run_cli("apply", "swing-54", "--tracks", 1)
        before = copy.deepcopy(self.server.clips)
        self.server.fail = ((2, 0), 7680)
        output = self.run_cli("apply", "swing-66", "--all", ok=False)
        self.assertIn("Restored the original clips", output)
        self.assertEqual(self.server.clips, before)
        self.assertEqual(list(self.state.glob("*/pending-*.json")), [])
        self.run_cli("undo")
        self.assertEqual(self.server.clips, pristine)

    def test_failed_second_batch_restores_all_notes(self):
        # Start with more than 512 notes to make write-notes split the clip.
        notes = [(i * 10, i % 24 + 45, 88, 64, 100) for i in range(528)]
        self.server.clips[2, 0] = (7680, 7680, notes)
        before = copy.deepcopy(self.server.clips)
        self.server.fail = ((2, 0), 0)
        output = self.run_cli("apply", "straight-humanised", "--tracks", 3, "--keep-feel", ok=False)
        self.assertIn("Restored the original clips", output)
        self.assertEqual(self.server.clips, before)
        self.assertEqual(sum(line[0] == "REPLACE" for line in self.writes()), 4)

    def test_preserves_edit_made_between_tracks(self):
        before = copy.deepcopy(self.server.clips)
        manual_note = (1300, 68, 97, 30, 100)
        self.server.manual_edit = ((2, 0), manual_note)
        output = self.run_cli("apply", "swing-62", "--all", ok=False)
        self.assertIn("track 3, row 0 changed before Groove could write it", output)
        self.assertEqual(self.server.clips[0, 0], before[0, 0])
        self.assertEqual(self.server.clips[2, 0][2], [*before[2, 0][2], manual_note])
        self.assertTrue(all(line[1] == "0" for line in self.writes()))
        self.assertEqual(list(self.state.glob("*/pending-*.json")), [])

    def test_interrupted_undo_can_be_retried(self):
        before = copy.deepcopy(self.server.clips)
        self.run_cli("apply", "swing-62", "--all")
        self.server.fail = ((0, 0), 3840)
        self.assertIn("simulated_write_failure", self.run_cli("undo", ok=False))
        self.assertEqual(self.server.clips[2, 0], before[2, 0])
        self.assertIn("needs recovery", self.run_cli("apply", "drunk", "--all", ok=False))
        self.run_cli("undo")
        self.assertEqual(self.server.clips, before)

    def test_mutations_guard_epoch_and_keep_snapshot(self):
        before = copy.deepcopy(self.server.clips)
        self.server.switch_on_replace = True
        output = self.run_cli("apply", "swing-62", "--tracks", 1, ok=False)
        self.assertIn("epoch_mismatch", output)
        self.assertIn("Recovery is pending", output)
        self.assertEqual(self.server.clips, before)
        self.assertTrue(list(self.state.glob("*/pending-41.json")))
        self.assertIn("project epoch 42", self.run_cli("undo", ok=False))

    def test_undo_leaves_manual_note_edit_alone(self):
        self.run_cli("apply", "swing-58", "--tracks", 1)
        self.server.clips[0, 0][2].append((1500, 65, 95, 10, 100))
        writes = len(self.writes())
        self.assertIn("no longer matches", self.run_cli("undo", ok=False))
        self.assertEqual(len(self.writes()), writes)
        self.assertTrue(list(self.state.glob("*/undo-41.json")))

    def test_ssh_transport_uses_forwarded_socket_without_device(self):
        fake_ssh = self.root / "ssh"
        fake_ssh.write_text('''#!/usr/bin/env python3
import os
from pathlib import Path
import signal
import sys

forward = sys.argv[sys.argv.index("-L") + 1]
local, remote = forward.split(":", 1)
assert remote == "/run/mpc-ext.sock" and sys.argv[-1] == "root@offline-mpc"
Path(os.environ["GROOVE_TEST_TUNNEL"]).write_text(local)
os.symlink(os.environ["MPC_EXT_SOCK"], local)
signal.pause()
''')
        fake_ssh.chmod(0o700)
        trace = self.root / "tunnel"
        self.env["PATH"] = str(self.root) + os.pathsep + self.env["PATH"]
        self.env["GROOVE_TEST_TUNNEL"] = str(trace)
        before = copy.deepcopy(self.server.clips)
        self.run_cli("--ssh", "root@offline-mpc", "apply", "swing-62", "--all")
        self.assertFalse(Path(trace.read_text()).exists())
        self.run_cli("--ssh", "root@offline-mpc", "undo")
        self.assertEqual(self.server.clips, before)


if __name__ == "__main__":
    GROOVE = Path(sys.argv.pop(1)).resolve()
    unittest.main(verbosity=2)
