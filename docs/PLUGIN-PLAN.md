# Groover plugin plan

Groover 1.0.0 is an Open MPC VST2 insert for the Gen 1 MPC One and Gen 2 builds. The insert and CLI share the C engine, JSON reader, clip transaction, and verification. WAV extraction runs on the Mac for this candidate.

## Screens and controls

**Groove.** Show the current template, Amount from 0 to 200%, Target, and Velocity from 0 to 100%. The first Apply tap previews the selected row, affected clips and hits, and the range of timing shifts. The second tap submits the edit and shows the verified clip count. Undo uses the same two-tap gesture.

Resolve Selected from the bridge's current selected column and row. Track 1 through Track 8 pick a numbered track. Tracks 1–8 and All use populated note clips in the active row. The worker also lists up to 32 valid user grooves from `Groover/` beside the module (with `Groove/` as fallback). Saved settings identify the chosen template by filename, so recall survives reordering in the picker.

Each factory preset carries a category string: `swing`, `shuffle`, `jazz`, `hiphop`, `african`, `funk`, or `other`. User grooves use the same words. A file with no category loads as `other`. The compiled list is grouped in that order. See [GROOVE-LIBRARY.md](GROOVE-LIBRARY.md).

The first bank of four Q-Links maps to Groove, Amount, Target, and Velocity. Touch arrows step through templates. Apply and Undo are touch buttons with a neutral saved value, and are excluded from automation and project chunks. The second tap is eligible only after the first preview is ready and the duplicate-touch interval has passed. Restoring a chunk or changing a setting clears confirmation. This uses Recorder's inert first parameter and reserves every existing parameter index for future builds.

## Bridge and snapshot worker

Follow the MIT-licensed TrackBoy `mpc_ext_client` pattern of a low-priority worker that owns the Unix socket, bounded I/O, a write queue, and a published read snapshot. Pass the worker raw 960-PPQ notes. The UI and audio callbacks only publish requests or read prepared status. The bridge serves requests on the MPC UI thread, so synchronous socket I/O in either callback can stall processing.

1. Open `/run/mpc-ext.sock` on the worker. Check `HELLO` capabilities, epoch, readiness and revision. Read `TRACKS`, `LIST` and the chosen `READ` clips with loop lengths. Refresh lightweight selection state for the This Track scope.
2. Prepare the preview off the audio thread. On confirmation, store each track and row's note fields and loop metadata in `Groove/.undo/`, under the endpoint and epoch. Use the same before/after verification and interrupted-edit rules as the CLI.
3. Send epoch-pinned `REPLACE` requests with native tick, velocity, gate and probability. Preserve the existing loop mode and length. Use the protocol's 512-note batches, one outstanding request at a time. Verify complete note readback and effective length before showing success.
4. Undo checks the current epoch, target clip identity and its applied contents, then restores the original notes and verifies them. Surface stale snapshots or partial failures with the affected track and row.

## Live capture and armv7 budget

The planned Capture page offers 1, 2 or 4 bars and 8th, 16th or 32nd-note resolution. Show stereo input level and the Armed, Recording and Analysing states. Start on the next host bar, then return to the Groove screen for audition and Save. Map the Q-Links to Bars, Resolution and Tempo Source. Use touch for Arm, Cancel, and Save.

Use Recorder's float passthrough and peak-meter pattern, and Tributary's host-clock alignment as design references. Implement the capture code independently for MIT. Allocate a stereo capture buffer on the worker at Arm. The audio callback copies the dry input and updates a downsampled meter. The worker analyses captured frames after the last block, so file access, WAV conversion and UI drawing stay off the callback. Abort a bar-locked take cleanly if the host changes tempo or transport during capture.

- Cap each capture at 8 MiB of float32 stereo audio. Four bars at 48 kHz and 60 BPM take about 5.86 MiB. Compute the required frames at Arm and show the available bar counts for the current sample rate and tempo.
- Budget another 2 MiB for the streaming analysis windows and current clip working set. With the current C struct layout, 2048 notes take about 24 KiB per note array. Work on one clip at a time and spool multi-track undo to disk.
- Target under 1% additional armv7 audio-callback CPU during capture, measured with the same block size and DSP chain before and after inserting Groove. Target analysis within two seconds for a four-bar 48 kHz loop on one Cortex-A17 core. Run extraction and bridge updates at worker priority.
- Exercise the SDK host-sim, check pass-through and callback timing, then audition negative and positive offsets, row 0 and Clip Matrix lengths, Capture and Undo on the Gen 1 MPC One. A catalogue build also needs verified armv7 and aarch64 entries and build flags.

## Extraction defaults for the hardware pass

- The Mac extractor uses the first strong onset and a manually settable downbeat. A coherent linear tempo fit warns above 1% drift.
- Timing weights onsets by strength. Accents have an independent velocity profile and depth control.
- Grid confidence below 0.60 or half/double ambiguity requires a supplied BPM. Audition the thresholds with sparse, shuffled, and half-time loops.
- Compare extracted offsets with source MIDI on an export with compression, loop tails, or recording latency.
