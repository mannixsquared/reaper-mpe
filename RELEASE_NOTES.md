REAPER MPE 0.3.0 lets you repaint part of a pitch curve, snap pitches to semitones and apply vibrato between two handles.

## What’s new

- **Freehand (F)** replaces only the time you draw across. Drag in either direction to touch up a bend. Use **Flat (0)** to reset the whole note.
- **Snap (N)** rounds Freehand pitches, Smooth stroke endpoints and handle positions to the nearest semitone. It starts off. Toggling it leaves existing MIDI unchanged.
- **Segment (G)** applies vibrato between the handles around your click. To add vibrato after a bend, double-click in Smooth or Freehand to place a handle where the bend ends, then press **G** and click to its right. Each segment remembers its settings. **V** still applies vibrato to the whole note.
- **Smoother vibrato** uses linear interpolation between MIDI points. Existing stepped vibrato stays unchanged until you edit it. The editor can read whole-note vibrato settings saved by 0.2.0.
- **Faint pitch curves** follow active scrolling and zooming at the edit overlay’s refresh rate. The preview skips drawing on takes with no pitch bends or only neutral resets.

Freehand, Smooth and Flat edits remove the note’s editable vibrato settings. Freehand keeps the pitch events outside the stroke.

## Installation

- **macOS universal** supports Intel and Apple Silicon on macOS 11 or later. Copy `reaper_mpe_editor.dylib` to REAPER’s `UserPlugins` folder. Install js_ReaScriptAPI if needed.
- **Windows x64 preview** requires 64-bit REAPER on Windows 10 or later. Copy `reaper_mpe_editor.dll` to `UserPlugins`. The Windows build and shared tests run in CI. Live Windows REAPER interaction still needs testing.

Restart REAPER, open a MIDI item and run **MPE: Toggle per-note pitch editing**. Use an MPE lower-zone instrument with a **±48 semitone member-channel pitch-bend range**.

Each ZIP has a SHA-256 checksum file. The macOS plug-in is ad-hoc signed and lacks Apple notarization. The Windows plug-in is unsigned. See the included README for controls and limitations.
