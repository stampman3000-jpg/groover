# Listen test for Groover 1.1.0

The full 47-preset library, with a one-line feel note and Groove MIDI Dataset (CC BY 4.0) credits, is in [docs/GROOVE-LIBRARY.md](docs/GROOVE-LIBRARY.md). Swing 58%, Swing 62%, and Pushed Hats are the same templates as before.

1. Use `Groover-1.1.0-candidate-mpc-armv7.zip` on the original MPC One (or `Groover-1.1.0-candidate-mpc-aarch64.zip` on Gen 2). Extract it and copy `Stampman3000 - VST - Groover` into `VST2 Plugins` at the root of the drive. Refresh the plugin list or restart the MPC if Groover does not appear. Clip Bridge 1.4.0+ should already be running (if it is not, Groover will show `Groover needs Clip Bridge 1.4+ to edit clips - see README` and disable Apply/Undo).
2. Save a copy of a project with a straight 16th-note hat line and a kick and snare in Main. Put a bass or percussion pattern on another track. Add Groover as an insert, leave the groove alone, and play the project. Listen for a level change, clicks, or delay as you bypass the insert and switch it back on.
3. Check the night-mode UI, categories, and Q-Link highlights:
   - Tap **Category** arrows (or turn Col 1 Q-Link 1) to cycle through `Swing`, `Shuffle`, `Jazz`, `Hip Hop`, `African`, `Funk`, and `Other/User` — all 7 categories are populated across the 47 factory presets.
   - Tap **Groove Template** arrows (or turn Col 1 Q-Link 2) to pick a groove in that category.
   - Press the MPC Q-Link button to step through the four Q-Link columns (Template bar, Groove panel: Amount/Velocity/Quantize/Base, Humaniser panel, Target/Apply/Undo deck) and confirm each highlight box tightly frames its exact controls with even padding.
4. Check **Dynamic Target**, **Base**, and **Quantize**:
   - Turn **Target** (bottom right) and confirm it lists `Selected`, then your real project drum/MIDI/keygroup/plugin tracks by name (e.g. `1: Drums`, `3: Digifex`), skipping audio tracks, followed by `All`.
   - Pick your drum track by name, choose **Swing** → **Swing 58%** (or **Swing 62%**), **Amount 100%**, **Velocity 0%**, **Quantize 0%**, and **Base Auto**, with Humaniser **Timing** and **Vel %** at 0. Tap **Apply** once. Check that the OLED status bar shows `Preview: <N> notes on Track <T> (Row <R>), ...` and the notes stay put. Wait for `Tap Apply again to write`, then tap **Apply** again. Listen for the offbeat hat swing while the kick and bass keep their place.
   - Try switching **Base** from `Auto` to `1/8` and `1/16T` (and **Quantize** to `50%` or `100%` on a loosely played clip) to hear the grid resampling and pre-groove quantize, then confirm one **Undo** restores the originals.
5. Tap **Undo** twice, waiting for `Tap Undo again to restore` between taps. Listen for the original straight hats again. Try **Amount 110%** or **200%**, and turn **Amount** and **Velocity** with the Q-Links while the loop plays to confirm there are no audio stutters.
6. Test the **Humaniser** on its own and stacked with a groove:
   - Set Groove **Amount** to 0% and **Velocity** to 0%. Turn Humaniser **Timing** up to ~12 ticks (check that the readout shows both ticks and ms for the project's tempo) and **Vel %** to ~20%.
   - Tap **Apply** twice and listen: the hats and hits should feel gently looser in timing and dynamics without any notes jumping out of order.
   - **Undo** twice to restore the straight pattern, then turn **Tight Beats** ON (cyan LED lit) and apply again with the same **Seed**: the kick on beat 1 and snare on 2 & 4 should stay much tighter while the hats breathe.
   - Tap **New Seed** and confirm **Seed** changes to a new number; apply again and listen for a different pocket.
   - Now stack **Swing 62%** (Amount 100%) + Humaniser (**Timing 8t**, **Vel % 15%**, **Tight Beats ON**). Tap **Apply** twice, listen for swing + subtle human feel, then tap **Undo** twice and confirm one Undo restores the original straight notes.
7. Try **Tracks 1–8** and **All** with populated tracks of different loop lengths, and repeat on a populated Clip Matrix row. Confirm that the preview names the active row, loop lengths stay intact, and Main notes are untouched when editing a Clip Matrix row.
8. Test **User Grooves** and **Folder = Category**:
   - Check that Groover created a top-level `Groover/` folder on your drive (e.g. `/media/EOS_DIGITAL/Groover/`) containing `README.txt`.
   - Drop a `.json` template (for example extracted with **Groover Extract** or converted with `tools/groover-agr-convert` on Mac), a `.mid` drum loop, and an XML Ableton `.agr` groove into `Groover/` — put some inside subfolders like `Groover/MPC/` and `Groover/SP 1200/`.
   - Tap **RESCAN** in Groover (top right) and check the status line (`User grooves: N loaded, K skipped`).
   - Turn **Category** past `Other/User` and confirm each subfolder appears as its own category (`MPC`, `SP 1200`), while loose root files stay under `Other/User`. Audition at **Amount 100%** and verify **Undo** restores the original pattern.
9. Tap **Apply** once, then save and reopen the project while the preview is pending. Confirm that no edit was written on load, and that Category, Groove, Base, Quantize, Target, Amount, Velocity, and Humaniser settings all recall cleanly.
10. Note what you heard and which MPC OS version you used.
