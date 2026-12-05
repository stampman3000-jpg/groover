# Groove plugin plan

Target the Gen 1 MPC One with the Open MPC SDK. Start with the preset picker and verified clip edits, then add live capture once the CLI timing has had a hardware listen test. Keep the C groove engine and JSON format shared between the CLI and plugin.

## Screens and controls

**Groove.** Show the current template, amount from 0 to 200%, and a compact before/after timeline in native ticks. Indicate clipped or shortened notes in the preview. Keep explicit Preview, Apply and Undo actions on touch buttons. After Apply, show the clip and note counts returned by verification.

**Tracks.** Offer This Track, Chosen Tracks and All. Resolve This Track from the bridge's current selected column and row. Chosen Tracks opens a list of note tracks with checkboxes and the destination row. All uses populated note clips in that row. Show the selected row and target count before Apply.

**Capture.** Select 1, 2 or 4 bars and 8th, 16th or 32nd-note resolution. Show stereo input level, Armed, Recording and Analysing states, then the recovered groove with Rename and Save. Arm on the next host bar boundary, use host tempo as the first choice, and return to the Groove screen for audition and apply.

Use one bank of four physical Q-Links per page on the MPC One. In the layout generator, verify the bank focus against the physical controls.

- Groove bank, top to bottom. Template, Amount, Apply To, Keep Feel.
- Tracks bank, top to bottom. Track cursor, Row, Apply To, Amount. Use a touch selection or pad action to toggle the cursor track.
- Capture bank, top to bottom. Bars, Resolution, Tempo Source, Input Meter view. Keep Arm, Cancel and Save as deliberate button presses.

Reserve a harmless first host parameter as in Recorder and append subsequent IDs. Keep Apply, Undo and capture triggers outside automatable continuous parameters. Test parameter restore, repeated Q-Link events and modal focus on the hardware.

## Bridge and snapshot worker

Follow the MIT-licensed TrackBoy `mpc_ext_client` pattern of a low-priority worker that owns the Unix socket, bounded I/O, a write queue, and a published read snapshot. Pass the worker raw 960-PPQ notes. The UI and audio callbacks only publish requests or read prepared status. The bridge serves requests on the MPC UI thread, so synchronous socket I/O in either callback can stall processing.

1. Open `/run/mpc-ext.sock` on the worker. Check `HELLO` capabilities, epoch, readiness and revision. Read `TRACKS`, `LIST` and the chosen `READ` clips with loop lengths. Refresh lightweight selection state for the This Track scope.
2. Prepare preview and snapshot off the audio thread. Store each track and row's note fields and loop metadata under the endpoint and epoch before the first edit. Use the current CLI's before/after verification and interrupted-edit rules.
3. Send epoch-pinned `REPLACE` requests with native tick, velocity, gate and probability. Preserve the existing loop mode and length. Use the protocol's 512-note batches, one outstanding request at a time. Verify complete note readback and effective length before showing success.
4. Undo checks the current epoch, target clip identity and its applied contents, then restores the original notes and verifies them. Surface stale snapshots or partial failures with the affected track and row.

## Live capture and armv7 budget

Use Recorder's float passthrough and peak-meter pattern, and Tributary's host-clock alignment as design references. Implement the capture code independently for MIT. Allocate a stereo capture buffer on the worker at Arm. The audio callback copies the dry input and updates a downsampled meter. The worker analyses captured frames after the last block, so file access, WAV conversion and UI drawing stay off the callback. Abort a bar-locked take cleanly if the host changes tempo or transport during capture.

- Cap each capture at 8 MiB of float32 stereo audio. Four bars at 48 kHz and 60 BPM take about 5.86 MiB. Compute the required frames at Arm and show the available bar counts for the current sample rate and tempo.
- Budget another 2 MiB for the streaming analysis windows and current clip working set. With the current C struct layout, 2048 notes take about 24 KiB per note array. Work on one clip at a time and spool multi-track undo to disk.
- Target under 1% additional armv7 audio-callback CPU during capture, measured with the same block size and DSP chain before and after inserting Groove. Target analysis within two seconds for a four-bar 48 kHz loop on one Cortex-A17 core. Run extraction and bridge updates at worker priority.
- Exercise the SDK host-sim, check pass-through and callback timing, then audition negative and positive offsets, row 0 and Clip Matrix lengths, Capture and Undo on the Gen 1 MPC One. A catalogue build also needs verified armv7 and aarch64 entries and build flags.

## Extraction questions for the hardware pass

- How much front padding, downbeat phase ambiguity and tempo drift occur in real MPC loop exports? Should capture ask for a downbeat or detect one?
- How should a soft but early hat be weighted when a louder kick shares its slot? Compare the current single slot average with separate band weights on real loops.
- What confidence threshold should suggest entering BPM by hand, especially for sparse, shuffled or half-time loops?
- How well does attack timing survive compression, tails across the loop boundary, and recording latency? Compare the extracted offsets with MIDI source timing and an MPC playback recording.
