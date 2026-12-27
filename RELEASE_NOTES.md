# REAPER MPE Editor 0.5.0

Smooth is now the starting tool. With REAPER’s default MIDI CC mouse modifiers, **drag a segment to move it** and **Alt/Option-drag to bend it**.

## What’s new

- **Edit vibrato points in Smooth.** Moving a point keeps the linear pitch bends and preserves the vibrato samples beyond the neighbouring handles, even when REAPER’s default CC shape is Square.
- **Follow REAPER’s mouse modifiers.** Right-click in the piano roll to choose MIDI CC or track-envelope point and segment assignments. Changes in Preferences apply on the next gesture. The extension remembers your choice and never edits your REAPER mouse assignments.
- **Edit one point or segment.** Double-click a point to return it to the original note pitch. Alt/Option-double-click a segment to straighten it. The right-click menu also offers these commands.
- **Snap in time.** Moving and inserting points follows the MIDI editor grid when snap is on. Shift-drag a point to bypass it. N continues to control pitch snapping independently.
- **Erase several points at once.** Alt/Option-drag from empty space or an interior point. Both endpoints are protected, and Undo restores the entire sweep.
- **Select a point.** White handles with black outlines turn solid black when selected. Hovering changes only the cursor, which follows the assigned action and respects custom REAPER cursors.
- **Larger handles.** The white centre defaults to 6 pixels across, matching a MIDI CC point. The black outline brings the total diameter to 8 pixels. Both envelope point scaling settings in REAPER’s Appearance preferences still apply.
- **Switch tools without moving labels.** The pitch toolbar uses colour and an underline to show the active tool. Moving from the note grid to the exposed ruler restores REAPER’s cursor without a click.
- **Collapse the pitch toolbar.** The tools appear in the MIDI ruler only during pitch editing. Click the arrow to collapse or expand them. REAPER handles cursors and mouse input everywhere on the exposed ruler, keyboard, CC lanes and scrollbars.
- **Keep your custom layout.** The extension leaves REAPER’s toolbars unchanged. Freehand, Smooth, note and segment vibrato, pitch snap and Flat remain available as MIDI Editor actions. The active tool and snap buttons follow keyboard changes. Vibrato settings appear beside the pointer during edits.

The README lists default gestures and supported remaps. Custom commands, scripts, property dialogs and multi-point selection are outside this release. Freehand still paints across the curve. Press F to use it.

## Installation

In REAPER, choose **Options > Show REAPER resource path**. Quit REAPER and copy the plug-in for your system into the `UserPlugins` folder, replacing the previous version.

- **Windows x64** requires 64-bit REAPER on Windows 10 or later. Use `reaper_mpe_editor.dll` (unsigned).
- **macOS universal** supports Apple Silicon and Intel on macOS 11 or later. Use `reaper_mpe_editor.dylib` (ad-hoc signed, unnotarized). Install js_ReaScriptAPI if needed.

Restart REAPER, open a MIDI item and run **MPE: Toggle per-note pitch editing**. Set your instrument to MPE lower zone with a **±48 semitone member-channel bend range**.
