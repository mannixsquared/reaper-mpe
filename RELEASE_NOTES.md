REAPER MPE 0.2.0 adds editable vibrato, segment shaping, and a read-only pitch preview to REAPER’s MIDI editor.

- In Smooth mode, drag a segment up or down to change its curvature while keeping both handles fixed. Double-click to add a handle.
- Revisit a note’s vibrato to adjust its depth and rate without stacking another pass. Shift-drag to change the start and ramp-in. The take stores the settings for subsequent edits.
- With MPE editing off, faint pitch curves follow scrolling and zoom while REAPER’s normal note tools stay available.
- Neutral pitch resets now go at the start of untuned notes on managed channels. Extending a newly edited note holds its final pitch. Redraw an older curve to clear a previous reset if it now falls inside the note.

Downloads:

- **macOS universal:** Intel and Apple Silicon, macOS 11+. Install `reaper_mpe_editor.dylib` in REAPER's `UserPlugins` folder. Requires js_ReaScriptAPI.
- **Windows x64 preview:** Windows 10+ and 64-bit REAPER. Install `reaper_mpe_editor.dll` in `UserPlugins`. CI checks the build and shared core behavior. Live Windows REAPER interaction still needs testing.

Restart REAPER, open a MIDI item, and run **MPE: Toggle per-note pitch editing**. Use an MPE lower-zone instrument with a **+/-48 semitone member-channel pitch-bend range**.

This is an early preview. See the included README for current limitations. SHA-256 checksum files accompany both ZIP archives. The macOS binary is ad-hoc signed, not Apple-notarized; Windows binaries are unsigned.
