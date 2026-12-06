# Groover 1.1.0

Groover bakes groove templates into your MPC note clips. Pick a groove, tap Apply, and it rewrites the notes on your chosen track through the free [Clip Bridge](https://github.com/stampman3000-jpg/mpc-clip-bridge/releases/latest) addin (required); Undo restores them. It is not a realtime groove effect.

> **Groover needs the free [MPC Clip Bridge](https://github.com/stampman3000-jpg/mpc-clip-bridge/releases/latest) addin (1.4.0 or later)** and a rooted MPC. Groover asks Clip Bridge to rewrite your clips, so install Clip Bridge first. Without it, Groover can browse grooves but can't apply them.

The first listen test targets a Gen 1 MPC One on MPC OS 3.10.1.12.

## Install Clip Bridge first

Groover edits note clips through **MPC Clip Bridge 1.4.0+** (`/run/mpc-ext.sock`). [Download Clip Bridge](https://github.com/stampman3000-jpg/mpc-clip-bridge/releases/latest) and follow its README. Install and enable Clip Bridge on your rooted MPC before using Groover. If Clip Bridge is not running, Groover loads normally for browsing templates, shows `Groover needs Clip Bridge 1.4+ to edit clips - see README`, and disables **Apply** and **Undo** until the bridge is available.

## Play with a groove on the MPC

1. Unzip the archive for your device (`Groover-1.1.0-mpc-armv7.zip` for Gen 1, `Groover-1.1.0-mpc-aarch64.zip` for Gen 2). Copy the whole `Stampman3000 - VST - Groover` folder from `portable/` into `VST2 Plugins` at the root of the drive. Use armv7 for the original MPC One and aarch64 for Gen 2.
2. Open a scratch project with a drum pattern. Add Groover as an insert. Pick a **Category** (`Swing`, `Shuffle`, `Jazz`, `Hip Hop`, `African`, `Funk`, `Other/User`, plus any subfolders you create in `Groover/`) and then a **Groove** within it (for example **Swing 58%**). Q-Links are arranged in four spatially aligned columns:
   - **Col 1**: Category, Groove, Rescan
   - **Col 2**: Amount, Velocity, Quantize, Base
   - **Col 3**: Timing (Humaniser), Vel % (Humaniser), Seed, Tight Beats
   - **Col 4**: Target, Apply, Undo
3. Set **Target** to **Selected**, a live project track by name (for example `3: Digifex` — populated from Clip Bridge, skipping audio tracks, and verified against track reorders before writing), or **All**. When Clip Bridge is offline, Target falls back to the fixed `Track 1`–`Track 8` / `Tracks 1–8` / `All` list. Groover works on the currently selected Main or Clip Matrix row and shows that row in the preview.
4. Set **Amount** to 100%, **Velocity** to 0%, **Quantize** to 0% (or 100% to pull loose notes straight before applying the groove), and **Base** to **Auto** for the first listen. Tap **Apply**, read the preview line, then tap **Apply** again when prompted. The preview shows the affected track/clips, note count, and timing shift range in ticks. **Undo** asks for the same deliberate second tap.

On the plugin, **Amount** sets timing and gate depth from 0–200% and **Velocity** independently sets how much of the accents to apply from 0–100% (try Amount 0% with Velocity 100% to apply accents to the existing rhythm). **Base** (`Auto`, `1/4`, `1/8`, `1/8T`, `1/16`, `1/16T`, `1/32`) chooses the grid resolution notes snap/match against — `Auto` uses the groove's own native grid (or `"base"` stored in JSON/`.agr`). When **Base** differs from the groove's native grid (for example applying a 16th groove at `1/8` or `1/16T`), Groover linearly resamples the groove's step offsets and velocities across the cycle so the feel transfers cleanly without jumping. **Quantize** (`0–100%`) pulls notes toward the chosen **Base** grid *before* the groove is applied (`100%` = straight then grooved, `0%` = groove added on top of played timing). Processing order is always **Quantize → Groove (Amount) → Velocity → Humaniser**, and one **Undo** restores the originals.

The **Humaniser** section adds repeatable Gaussian microtiming (**Timing**, shown in ticks and ms at the current tempo) and **Vel %** variation using **Seed** (plus **New Seed** to pick a fresh seed). Enable **Tight Beats** to keep beat 1 and backbeats (beats 2 and 4) tighter while offbeats breathe. Humaniser stacks after the groove when both are set, and a single **Undo** restores the original notes. The insert passes audio through at full float precision.

## Drop a WAV on the Mac

Run `make droplet` on a Mac with the Xcode Command Line Tools and Python 3.9 or later. Drag a mono or stereo PCM WAV onto `build/Groover Extract.app`, check the suggested BPM and bar count, and pick **Save Groove**. Enter **Downbeat in ms** to set the downbeat from the WAV start if the guess sounds wrong. The app puts a new `.json` in `~/Documents/MPC Grooves/`. Repeated drops get numbered filenames.

On first load, Groover creates a top-level `Groover/` folder at the root of your drive (for example `/media/EOS_DIGITAL/Groover/`, visible in the MPC file browser and from a computer) with a short `README.txt`. Copy `.json` templates (including those from **Groover Extract** on Mac), `.mid`/`.midi` drum loops, or XML Ableton `.agr` groove files into that `Groover/` folder (the in-plugin `Groover/` and legacy `Groove/` folders beside `groover.so` are also scanned as fallbacks). Each subfolder inside `Groover/` becomes its own **Category** after the built-in categories (sorted alphabetically, up to 32 folders), while loose files in the root stay under `Other/User`. If a saved project references a folder that was later removed, Groover falls back cleanly to `Other/User`. Tap **RESCAN** in Groover (or reopen the plugin) to load new files; up to 512 valid user grooves load off the audio thread, and unparseable files are skipped safely with a status count.

### Converting binary Ableton `.agr` libraries on Mac

Newer Ableton Live libraries store some `.agr` files in Ableton's binary (`AB1E5678`) serialisation instead of XML. Convert an entire folder tree on your Mac with `tools/groover-agr-convert` — it decodes both binary and XML `.agr` files into Groover `.json` (preserving `TimingAmount`, `VelocityAmount`, `RandomAmount`, `Base`, and `Quantize` plus subfolder names):

```sh
./tools/groover-agr-convert "/path/to/Your/Grooves" -o ~/Documents/MPC-Grooves-Out
```

Copy the resulting subfolders into `<drive>/Groover/` on the MPC and each folder appears as its own Category.

For the exact playback and save/reopen checks, see [TESTING-ON-MPC.md](TESTING-ON-MPC.md).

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

## Build the candidate and native CLI

```sh
make candidate OPEN_MPC=../open-mpc
make droplet
```

`make candidate` builds the two local ZIPs in `dist/`. Use an Open MPC checkout with the wrapper and skin tools. This candidate was built with Open MPC `186718d`. Host skin generation uses Python and Pillow. The Docker builds use `arm32v7/gcc:11-bullseye` and `arm64v8/gcc:12-bookworm`.

- Shared VST2 flags are `-O2 -fPIC -fvisibility=hidden -pthread` with C11 (GNU C11 for the wrapper) and C++17. Linux links `-shared -static-libgcc -static-libstdc++ -Wl,--exclude-libs,ALL -Wl,--no-undefined`.
- Gen 1 uses `-march=armv7-a -mtune=cortex-a17 -mfpu=neon-vfpv4 -mfloat-abi=hard`. Its plugin is `build/armv7/plugin/groover.so`.
- Gen 2 uses `-march=armv8-a -mtune=cortex-a55`. Its plugin is `build/aarch64/plugin/groover.so`.

The same Docker targets build static CLI executables at `build/armv7/groove` and `build/aarch64/groove`. On the MPC, the CLI uses the installed `/data/mpc-addins/clip-bridge/mpc-clip-ctl` and `/run/mpc-ext.sock` by default. Run WAV extraction on the computer.

```sh
./groove --local dry-run swing-58 --tracks 1 --amount 75
./groove --local apply swing-58 --tracks 1 --amount 75
./groove --local undo
```

## Timing and undo

Groove picks the nearest grid step, including the first step of the next template cycle where appropriate. At 100% the timing target is that grid step plus the template offset. Below 100%, Groove blends the timing toward that target. Above 100%, it continues scaling the offset beyond the grid. With the CLI's `--keep-feel`, Groove adds the scaled offset to the original start. CLI `--amount` also scales accents by default. Set `--velocity-amount 0..100` to control them independently, as in the plugin. Tick and MIDI limits, original note order, and separate starts and gates for same-pitch drum hits take priority when a target cannot fit.

`dry-run` shows starts, velocities and gates before and after applying the template. Groove reads back every edited clip and checks its note count, note fields and loop length. It uses one-tick steps with the bridge's `write-notes` command. For sequence-following Main clips, chance notes, and clips whose original notes exceed the write-notes range, Groove uses the bridge's epoch-checked `REPLACE` command to preserve the applicable note and loop settings. The bridge can read up to 2048 notes per clip.

Both editors restore the last apply for that bridge endpoint and project epoch. The snapshot saves each track and row, loop length, pitch, tick, velocity, duration, and probability. The plugin keeps it in `Groover/.undo/`. The CLI uses `GROOVE_STATE_DIR`, `$XDG_STATE_HOME/mpc-groove`, or `~/.local/state/mpc-groove`. Undo from the same editor and sequence. If a write is interrupted, Groove tries to restore clips that match the snapshot or a recognised partial batch. Undo can retry an interrupted restore. If the live clip has changed since apply, Groove retains the snapshot for review. Use snapshots in the MPC session that created them.

## WAV extraction

Give `groove-extract` a 4/4 drum-loop PCM WAV. Use `--bars 1`, `2` or `4` and the source BPM if you have it. Groove uses the first strong hit as the downbeat and fits a linear tempo change when the onsets support one. It warns when the fitted change exceeds 1%. Louder hits carry more weight in a slot's timing average. The separate velocity profile uses relative loudness, normalised against the median hit and limited to 50–150%. Empty slots are neutral.

With no `--bpm`, Groove estimates tempo from loop duration and bar count and scores the onset grid fit. A score below 0.60 or an ambiguous half/double tempo requires an explicit BPM. Supply BPM to combine complete repeated cycles. Use `--inspect` to see a suggested BPM and bar count before extracting.

```sh
groove-extract drums.wav --bpm 92 --bars 2 --resolution 16 -o drums.json
groove --ssh root@192.168.2.2 dry-run ./drums.json --all --amount 60
```

Use `--downbeat-ms` for a fixed downbeat and `--strong-onset` to adjust which hits count as strong. `--timing-weight 0` gives hits equal timing weight. `--drift-warning-pct`, `--no-drift-fit`, `--min-confidence`, and `--ambiguity-margin` tune the tempo decisions. Run `groove-extract --help` for the ranges. Reports go to stderr, and template JSON goes to stdout or `-o`.

## Groove JSON

Grooves repeat every 1, 2 or 4 bars at 8, 16 or 32 slots per bar. The `slots` array has `bars × resolution` entries, beginning at the downbeat. Offsets are signed native MPC ticks at 960 PPQ. A sixteenth is 240 ticks. Velocity and length percentages run from 0 to 400. Omit `length_pct` for a 100% length factor. An optional `"category"` field (`Swing`, `Shuffle`, `Jazz`, `Hip Hop`, `African`, `Funk`) groups the groove in the plugin; files without it appear under `Other/User`.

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

Save templates in `GROOVE_DIR`, `$XDG_DATA_HOME/mpc-groove/grooves` or `~/.local/share/mpc-groove/grooves` to list and load them by filename stem. An explicit file path can load any template. The JSON files in [`grooves/`](grooves/) are the source for the compiled presets. A groove may include `category`, `source`, and `credit`. Without `category`, it loads as `other`. The words are `swing`, `shuffle`, `jazz`, `hiphop`, `african`, `funk`, and `other`.

The factory list is grouped in that order. It keeps the original 11 presets, adds 32 templates summarised from the [Groove MIDI Dataset](https://magenta.tensorflow.org/datasets/groove) (Google LLC, CC BY 4.0), and adds a few research sketches. The dataset is not in this repository. Names, feel notes, and credits are in [docs/GROOVE-LIBRARY.md](docs/GROOVE-LIBRARY.md). The groove knob runs from 0 to 99 so the factory list and up to 32 user grooves still fit.

## Tests and licence

`make test OPEN_MPC=../open-mpc` runs the C engine, WAV, CLI, and actual VST2 entry point tests. The socket tests run offline against a fake bridge. With the bridge sources present, Make builds the real `mpc-clip-ctl` and runs the bridge protocol tests. The test-only client covers the standalone case. `make droplet-test` executes the native app's extraction path with a sample WAV and a scratch folder, then verifies the bundle signature.

See the [plugin design](docs/PLUGIN-PLAN.md) for the UI, worker, and live capture plan, and [NOTICE](NOTICE) for Groove MIDI Dataset (CC BY 4.0) attribution. Groover is under the [MIT licence](LICENSE). The C++ code uses [JSON for Modern C++ 3.12.0](third_party/nlohmann/LICENSE.MIT). The plugin builds against the [MIT Open MPC wrapper](vst/OPEN-MPC-LICENSE.txt).

☕ If this saves you time, you can [buy me a coffee](https://paypal.me/johnnybarter1).
