# Groover

Groover applies repeating microtiming and velocity templates and Gaussian humanisation to MPC note clips. Clip editing needs the public MPC Clip Bridge 1.4.0 or later. The Mac/MPC CLI and the insert share the native C engine.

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

## Packaging and releases

- Before packaging, check the staged `Plugin Skins/browser_images/soundsmode.png` for a current 270 × 110 PNG. Generate and commit a matching tile change if the tile is missing or stale. Verify it in both zips. Save tile-only changes for the next release that needs them.
- `make candidate` stages the folder-only deploy zips under `dist/`. Each has the plugin folder at the archive root. Use `file32` only for Gen1 and `file64` only for Gen2, with numeric `X.Y.Z` and the existing four-character identity `Grv1`. Exclude `.sh` files and `.DS_Store`.
- For the catalogue zips, use Open MPC's `tools/release.py` for each `build/<arch>/plugin/groover.so` with the generated `vst/build/skin/Stampman3000 - VST - Groover` skin and `vst/build/pluginlist-entry.xml`. Use `groover` as the catalogue ID. Check both archives with `tools/catalog_check.py --catalog` and check that the package documents the Clip Bridge requirement. Use `pluginList-arm-64bit` for Gen2 legacy registration. [Open MPC release guide](https://open-mpc.github.io/workflow.html)
- Keep source and build flags public. When authorised, tag the exact commit used to build both architectures. Publish fixes under a new version beside the existing archives.

## Rules

- Run builds, tests, local edits, local commits and local Docker without asking. Ask Johnny before any MPC access, pushes, remote changes, tags, releases, PRs or public changes.
- Commit as `Stampman3000 <stampman3000@gmail.com>`. Keep personal details, LAN IPs, binaries, generated WAVs, bridge snapshots, build outputs and release archives out of git.
- Treat the bridge, TrackBoy, Recorder, Tributary and Open MPC checkouts as read-only references. Use the public bridge checkout for tests. Keep this repo standalone and MIT-licensed.
