# Groover

Groover 1.1.0 applies repeating microtiming and velocity templates (plus Gaussian humanisation) to MPC note clips through the public MPC Clip Bridge. The native C engine is shared by the Mac/MPC CLI and the MPC insert.

## Map

- `src/groove.c` and `src/groove.h` contain the portable, allocation-free timing, Groove Pool (`Base` grid + linear resampling + pre-groove `Quantize`), and Gaussian humaniser engine. Keep tick math at 960 PPQ and preserve the exact 0% behaviour.
- `grooves/` is the preset source. `tools/build_presets.py` generates the compiled table under `build/` (including optional `category`, defaulting to `Other/User`).
- `src/cli.cpp` owns CLI arguments and preview output. `src/edits.cpp` owns shared planning (Quantize -> Groove -> Velocity -> Humaniser), snapshot recovery and readback verification. `src/bridge.cpp` owns the local and SSH transports and epoch-pinned writes.
- `src/plugin.cpp` owns the VST engine adapter (`groover.so`), dynamic bridge-backed Target list with reorder safety, dynamic folder categories (up to 32 subfolders after `Other/User` with safe fallback), and worker thread. `src/user_import.cpp` / `src/user_import.hpp` handle background scanning and parsing of up to 512 user `.json`, `.mid`/`.midi`, and XML Ableton `.agr` grooves from `<drive>/Groover/` (with in-plugin `Groover/` and `Groove/` as fallbacks). `vst/` contains the Open MPC config, parameter lock, layout, and `skin_post.py` night-mode hardware skin with aligned 4-column Q-Link bounds. Keep parameter indices and UID stable.
- `tools/prepare_wrapper.py` generates the float passthrough wrapper from the checked-out MIT Open MPC SDK. Keep sockets, file access and edit work off the audio and UI paths.
- `src/groove_extract.py` is the offline PCM WAV extractor. `tests/test_extract.py` generates the audio fixtures. `tools/groover-agr-convert` is the Mac-only CLI that decodes binary (`AB1E5678`) and XML Ableton `.agr` files into Groover `.json` (never commit third-party `.agr` files or decoded copies).
- `tools/GrooveExtract.swift` is the native Mac droplet (`Groover Extract.app`). It saves locally to Documents. `TESTING-ON-MPC.md` is the hardware checklist.

## Test and build

- `make test OPEN_MPC=../open-mpc` runs host tests with temporary files and a fake Unix socket, including the real VST2 entry point. Use `make test-bridge CLIP_BRIDGE=/path/to/mpc-clip-bridge` for the bridge's real client and protocol harness.
- `make candidate` builds both plugin/CLI architectures in Docker and packages both local ZIPs. `make droplet-test` builds and exercises the Mac app on a sample WAV.
- Keep bridge coverage for unequal lengths, Main sequence-following mode, probability, epoch changes and interrupted multi-track operations. A successful apply always needs readback.
- Apply and Undo report zero and stay out of session chunks. Chunk restore, option changes, or expired previews revoke confirmation. Keep the VST cold-load, confirm and restore tests green.

## Rules

- Builds, tests, local edits, local commits, local Docker and read-only SSH probes are preapproved. Ask Johnny before MPC writes, SCP, deployment, addin installation, pushes, remotes, releases, PRs or public changes.
- Use the Stampman3000 commit identity from the global instructions. Keep personal details, binaries, generated WAVs, bridge snapshots, build outputs and release archives out of git.
- Treat the bridge, TrackBoy, Recorder, Tributary and Open MPC checkouts as read-only references. Use the public bridge checkout for tests. Keep this repo standalone and MIT-licensed.
