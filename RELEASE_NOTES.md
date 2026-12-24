**REAPER MPE 0.4.0** makes pitch bends easier to edit in REAPER’s pitch bend lane and fixes gaps in the Windows overlay during playback.

## What’s new

- **Fewer pitch points.** A straight line between handles or a standard Smooth bend now uses just two points. REAPER interpolates between them using its native Linear, Slow start/end, Fast start or Fast end shapes. Custom curves use extra points where needed. Older projects keep their existing MIDI until you edit a curve.
- **Windows playback fix.** The playhead could leave gaps in pitch curves and toolbar text until you clicked in the editor. The overlay now draws separately from the piano roll so both stay visible during playback and after you stop.
- **Show or hide faint curves** with **MPE: Toggle faint pitch curves when not editing** in the Main or MIDI Editor action list. The preview starts on and remembers your choice across restarts. Turning it off also stops the preview scroll timer. Curves remain visible while editing.
- **Channel 1 bends** stay in REAPER’s pitch bend lane and keep their original playback behaviour. Only MPE member channels 2–16 supply bend data for the per-note curves. This prevents ordinary channel 1 bends from appearing exaggerated.

## Installation

In REAPER, choose **Options > Show REAPER resource path**. Quit REAPER and copy the plug-in for your system into the `UserPlugins` folder, replacing the previous version.

- **Windows x64** requires 64-bit REAPER on Windows 10 or later. Use `reaper_mpe_editor.dll` (unsigned).
- **macOS universal** supports Apple Silicon and Intel on macOS 11 or later. Use `reaper_mpe_editor.dylib` (ad-hoc signed, unnotarized). Install js_ReaScriptAPI if needed.

Restart REAPER, open a MIDI item and run **MPE: Toggle per-note pitch editing**. Set your instrument to MPE lower zone with a **±48 semitone member-channel bend range**.
