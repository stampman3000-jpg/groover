# Groove

Groove applies repeating microtiming and velocity templates to MPC note clips through the public MPC Clip Bridge. The native C engine is independent of the bridge and can be linked into a future plugin.

## Map

- `src/groove.c` and `src/groove.h` contain the portable, allocation-free timing engine. Keep tick math at 960 PPQ and preserve the exact 0% behaviour.
- `grooves/` is the preset source. `tools/build_presets.py` generates the compiled table under `build/`.
- `src/cli.cpp` owns arguments, preview, readback verification and undo snapshots. `src/bridge.cpp` owns the local and SSH transports and epoch-pinned writes.
- `src/groove_extract.py` is the offline PCM WAV extractor. `tests/test_extract.py` generates the audio fixtures.
- `docs/PLUGIN-PLAN.md` describes the future on-device plugin.

## Test and build

- `make test` runs the host tests with temporary files and a fake Unix socket. Use `make test-bridge CLIP_BRIDGE=/path/to/mpc-clip-bridge` for the bridge's real client and protocol harness.
- `make mpc-armv7` and `make mpc-aarch64` build the native CLI in Docker. An MPC listen test is a separate hardware step.
- Keep bridge coverage for unequal lengths, Main sequence-following mode, probability, epoch changes and interrupted multi-track operations. A successful apply always needs readback.

## Rules

- Builds, tests, local edits, local commits and local Docker are preapproved. Ask Johnny before MPC access (including SSH, SCP, deployment and addin installation), pushes, remotes, releases, PRs or public changes.
- Use the Stampman3000 commit identity from the global instructions. Keep personal details, binaries, generated WAVs, bridge snapshots, build outputs and release archives out of git.
- Treat the bridge, TrackBoy, Recorder, Tributary and Open MPC checkouts as read-only references. Use the public bridge checkout for tests. Keep this repo standalone and MIT-licensed.
