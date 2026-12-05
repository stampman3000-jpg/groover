# Groove

Groove gives MPC note clips a reusable feel. Pick a preset or extract the timing and accents from a drum loop, preview what will move, then apply it to one track, a selection, or every populated note track in the chosen row. Groove works with MPC Clip Bridge 1.4.0 on a rooted MPC. The target for the first listen test is a Gen 1 MPC One on MPC OS 3.10.1.12.

## Quick start from a Mac

Build with Make, a C11 and C++17 toolchain, and Python 3.9 or later. Put a `mpc-clip-bridge` 1.4.0 source checkout beside this repo as `mpc-clip-bridge-public`, or pass `CLIP_BRIDGE=/path/to/mpc-clip-bridge` to Make. If you already have a host `mpc-clip-ctl` on your `PATH`, `make` is enough. `MPC_CLIP_CTL` can point to a specific executable.

```sh
make all bridge-client
export PATH="$PWD/build:$PATH"

groove list
groove-extract drums.wav --bpm 92 --bars 2 -o pocket.json
groove --ssh root@192.168.2.2 dry-run swing-58 --amount 75 --tracks 1,3
groove --ssh root@192.168.2.2 apply swing-58 --amount 75 --tracks 1,3
groove --ssh root@192.168.2.2 undo
```

The MPC needs a running Clip Bridge and an open project with notes on the selected tracks. Pick tracks with notes in your own project for the first audition. The SSH option uses an authenticated OpenSSH connection with Unix socket forwarding enabled. It gives the Mac `mpc-clip-ctl` access to the MPC bridge through a private forwarded socket. Set up the host key and SSH key or agent before trying these commands.

```sh
groove --ssh root@192.168.2.2 dry-run ./pocket.json --all --row 1 --keep-feel
groove --ssh root@192.168.2.2 apply ./pocket.json --all --row 1 --keep-feel
```

Track numbers start at 1. Row 0 is Main in the current sequence. Row 1 is the first Clip Matrix row. `--all` targets the populated note clips in that row and skips audio tracks. Keep the sequence selected and leave its notes alone while a Groove edit is running.

## Run from the MPC shell

```sh
make mpc-armv7
make mpc-aarch64
```

These Docker targets build static Linux executables at `build/armv7/groove` and `build/aarch64/groove`. Use armv7 on the original MPC One. Once the appropriate binary is on the MPC, it uses the installed `/data/mpc-addins/clip-bridge/mpc-clip-ctl` and `/run/mpc-ext.sock` by default. The native CLI only needs the bridge client on the device. Run WAV extraction on the computer.

```sh
./groove --local dry-run swing-58 --tracks 1 --amount 75
./groove --local apply swing-58 --tracks 1 --amount 75
./groove --local undo
```

## Timing and undo

Groove picks the nearest grid step, including the first step of the next template cycle where appropriate. At 100% the timing target is that grid step plus the template offset. Below 100%, Groove blends the timing toward that target. Above 100%, it continues scaling the offset beyond the grid. With `--keep-feel`, Groove adds the scaled offset to the original start. At 0%, Groove returns the original notes exactly. Velocity and optional length factors scale each note relative to its original value. Tick and MIDI limits, original note order, and separate starts and gates for same-pitch drum hits take priority when a target cannot fit.

`dry-run` shows starts, velocities and gates before and after applying the template. Groove reads back every edited clip and checks its note count, note fields and loop length. It uses one-tick steps with the bridge's `write-notes` command. For sequence-following Main clips, chance notes, and clips whose original notes exceed the write-notes range, Groove uses the bridge's epoch-checked `REPLACE` command to preserve the applicable note and loop settings. The bridge can read up to 2048 notes per clip.

`undo` restores the last apply for that bridge endpoint and project epoch. The JSON snapshot saves each track and row, loop length, pitch, tick, velocity, duration and probability. It lives in `GROOVE_STATE_DIR`, `$XDG_STATE_HOME/mpc-groove` or `~/.local/state/mpc-groove`. Run undo with the same transport and on the same sequence. If a write is interrupted, Groove tries to restore clips still matching the snapshot or a recognised partial batch. `undo` can retry an interrupted restore. If the live clip has changed since apply, Groove retains the snapshot for review. The bridge epoch is scoped to the running MPC app, so use snapshots in the session that created them.

## WAV extraction

Give `groove-extract` a mono or stereo PCM WAV trimmed to its 4/4 downbeat. Use `--bars 1`, `2` or `4` and the loop's BPM if you have it. The extractor detects energy rises in three frequency bands, averages timing and loudness by grid slot, and uses neutral settings for slots without a hit. It normalises accent strength against the median hit and compresses it into a 50–150% velocity factor. Supplied BPM also lets it average several complete repeats of the requested cycle. When BPM is omitted, the duration and bar count give the estimate and the onsets give a grid-fit confidence score. Timing and confidence are most meaningful with clean trims and distinct transients. Reports go to stderr and the JSON goes to stdout or `-o`.

```sh
groove-extract drums.wav --bars 2 --resolution 16 > drums.json
groove --ssh root@192.168.2.2 dry-run ./drums.json --all --amount 60
```

## Groove JSON

Grooves repeat every 1, 2 or 4 bars at 8, 16 or 32 slots per bar. The `slots` array has `bars × resolution` entries, beginning at the downbeat. Offsets are signed native MPC ticks at 960 PPQ. A sixteenth is 240 ticks. Velocity and length percentages run from 0 to 400. Omit `length_pct` for a 100% length factor.

```json
{
  "version": 1,
  "name": "Late Eighths",
  "bars": 1,
  "resolution": 8,
  "slots": [
    { "offset_ticks": 0, "velocity_pct": 104 },
    { "offset_ticks": 24, "velocity_pct": 89, "length_pct": 90 },
    { "offset_ticks": 0, "velocity_pct": 100 },
    { "offset_ticks": 18, "velocity_pct": 92 },
    { "offset_ticks": 0, "velocity_pct": 103 },
    { "offset_ticks": 23, "velocity_pct": 90 },
    { "offset_ticks": 0, "velocity_pct": 100 },
    { "offset_ticks": 20, "velocity_pct": 91 }
  ]
}
```

Save templates in `GROOVE_DIR`, `$XDG_DATA_HOME/mpc-groove/grooves` or `~/.local/share/mpc-groove/grooves` to list and load them by filename stem. An explicit file path can load any template. The JSON files in [`grooves/`](grooves/) are the source for the 11 compiled presets.

## Tests and licence

`make test` runs the C engine tests, generates known-offset WAVs under `build/test-wavs`, and exercises preview, apply, rollback and undo against a temporary fake socket. With the bridge sources present, it also builds the real `mpc-clip-ctl` and runs the bridge's protocol tests. A standalone checkout can run the same Groove tests using the included test-only client. `make test-bridge CLIP_BRIDGE=/path/to/mpc-clip-bridge` selects the real client explicitly.

See the [plugin design](docs/PLUGIN-PLAN.md) for the on-MPC UI and live capture plan. Groove is released under the [MIT licence](LICENSE). The native CLI uses [JSON for Modern C++ 3.12.0](third_party/nlohmann/LICENSE.MIT).
