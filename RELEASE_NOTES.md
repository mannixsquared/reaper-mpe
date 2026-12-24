**REAPER MPE 0.4 Beta** addresses reports that the playhead leaves vertical gaps in pitch curves and toolbar text on Windows. The overlay now draws on a separate layer so REAPER can repaint the piano roll during playback.

## What to test on Windows

1. Turn on pitch editing and play across several notes with bends or vibrato. Watch the curves and toolbar as the playhead passes.
2. Stop playback **without clicking in the editor**. Check that the curves and text are still intact.
3. Turn off editing and repeat with the faint pitch curves visible.

The automated Windows test simulates playhead redraws. We still need feedback from live REAPER sessions. If you see gaps, please include a screenshot, your Windows and REAPER versions, display scaling, and whether the MIDI editor was docked.

## Pitch curve changes on both platforms

- **Show or hide faint curves** with **MPE: Toggle faint pitch curves when not editing** in the Main or MIDI Editor action list. The preview starts on and remembers your choice across restarts. Turning it off also stops the preview scroll timer. Curves remain visible while editing.
- **Channel 1 bends** stay in REAPER’s pitch bend lane and keep their original playback behaviour. Only MPE member channels 2–16 supply bend data for the per-note curves. This prevents ordinary channel 1 bends from appearing exaggerated.

## Installation

In REAPER, choose **Options > Show REAPER resource path**. Quit REAPER and copy the plug-in for your system into the `UserPlugins` folder, replacing the previous version.

- **Windows x64** requires 64-bit REAPER on Windows 10 or later. Use `reaper_mpe_editor.dll` (unsigned).
- **macOS universal** supports Apple Silicon and Intel on macOS 11 or later. Use `reaper_mpe_editor.dylib` (ad-hoc signed, unnotarized). Install js_ReaScriptAPI if needed.

Restart REAPER, open a MIDI item and run **MPE: Toggle per-note pitch editing**. Set your instrument to MPE lower zone with a **±48 semitone member-channel bend range**.

To revert, reinstall [REAPER MPE 0.3.0](https://github.com/mannixsquared/reaper-mpe/releases/tag/v0.3.0) using the same steps.
