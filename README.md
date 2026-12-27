# REAPER MPE Editor

A C++ REAPER extension for macOS and Windows that draws per-note pitch curves inside REAPER's **existing MIDI editor**. Edit mode stays on across strokes and note selections. No replacement editor or audio effect is involved.

## Try it

1. Restart REAPER after installation. For a first test, use a MIDI item containing a few overlapping notes.
2. Set the instrument to MPE lower zone (manager channel 1, members 2–16), with **±48 semitone member-channel pitch bend range**. The extension does not configure the synth.
3. Open the built-in MIDI editor in standard piano-roll mode with all pitch rows visible. Show all MIDI channels.
4. Run **MPE: Toggle per-note pitch editing** from the **MIDI Editor** or **Main** action list. It can be assigned to a shortcut or toolbar button; the button reflects whether editing is on. The old prototype action ID is preserved in Main, so existing shortcuts still work.
5. Every visible note in the active take shows a black pitch curve. Notes without pitch data have horizontal lines. Click a note to show its white handles with black outlines. Click a handle to select it and fill it solid black. Hovering changes only the cursor. Selecting a point leaves the MIDI and undo history unchanged.
6. In Smooth mode, drag a segment up or down to move it. Alt/Option-drag to bend it. Press F to repaint a section in Freehand mode. Release to commit. Up raises pitch, down lowers it: **one piano-roll row = one semitone**, following vertical zoom. The overlay stays on, so select another note and continue.
7. Click **Off**, press **Escape**, or run the toggle action again to return to native note editing. Pitch data remains ordinary MIDI and plays without the extension.

Use **MPE: Toggle faint pitch curves when not editing** in the MIDI Editor or Main action list to show or hide the preview. It defaults to on and REAPER remembers your choice across restarts. You can assign it to a shortcut or toolbar button. Turning it off removes the preview overlay and its scroll timer. Editing still shows the per-note curves.

When MPE editing is off and the preview is enabled, faint lines show pitch bends on member channels 2–16 in the active take. Notes at neutral pitch stay unmarked. The preview keeps REAPER's normal mouse and keyboard controls available and caches the visible curves between changes to the MIDI or viewport. A separate viewport check follows native scrolling and zoom even when REAPER leaves the project revision unchanged. It checks less often while idle and skips takes without pitch bends.

## Pitch toolbar

The pitch toolbar appears at the top left of the MIDI ruler while MPE editing is active. Click **◀** to collapse it to a single arrow and **▶** to expand it. Labels shorten in narrow editors. The uncovered ruler keeps REAPER’s native cursors, clicks and drags, as do the piano keys, CC lanes and scrollbars. The note grid stays clear of buttons.

The extension leaves your REAPER toolbars intact. To add any of these actions to your own toolbar, right-click the MIDI piano roll toolbar, choose **Customize toolbar**, click **Add** and search for **MPE:**.

| Control | MPE action | Shortcut while editing |
| --- | --- | --- |
| Off | Toggle per-note pitch editing | Escape exits |
| Freehand | Select Freehand | F |
| Smooth | Select Smooth | S |
| Vibrato | Select note vibrato | V |
| Segment | Select segment vibrato | G |
| Snap | Toggle pitch snap to semitones | N |
| Flat | Reset selected note to flat pitch | 0 |

Choosing a drawing or vibrato tool turns on editing. The active tool and pitch snap buttons light up even when you switch by keyboard. Snap is independent of REAPER’s time grid. Clicking Snap while editing is off enables both editing and pitch snap. Flat only resets the selected note while editing is on.

## Mouse controls

Handle sizes follow **Preferences → Appearance → Envelope point size scaling** and **Scale non-selected**. With both set to 1.0, the white centre matches the 6-pixel diameter of MIDI CC points at standard display scale. A 1-pixel black outline brings the total diameter to 8 pixels. The scaling settings resize the centre while the outline stays 1 pixel thick. Changes apply while the editor is open. The grab radius stays at least 7 pixels and expands for larger handles. When targets overlap, the closest point wins.

Smooth starts with REAPER’s MIDI CC mouse modifiers. **Right-click in the piano roll while editing** to switch between MIDI CC and track-envelope mouse modifiers. The extension remembers this choice. Right-click a point or segment to see its editing commands.

These gestures assume REAPER 7.86’s default MIDI CC assignments. Use Option for Alt and Command for Ctrl on macOS.

| Gesture on the selected note | Result |
| --- | --- |
| Drag a point | Move it in time and pitch. The first and last points stay at the note boundaries. |
| Shift-drag a point | Move without snapping to the time grid. |
| Ctrl-Shift-drag a point | Lock to the first dominant axis. |
| Double-click a point | Return that point to the note’s original pitch. |
| Drag a segment in Smooth | Move both ends by the same pitch interval. Both stop together at the pitch limit. |
| Alt-drag a segment | Adjust Bézier tension. On a level segment this creates an editable peak if there is room. |
| Alt-double-click a segment | Make that segment linear, keeping the two pitches and times. |
| Shift-click a segment | Insert a point. Keep dragging to position it. |
| Double-click away from a point, within the note’s time span | Insert a point. Shift-double-click away from the line bypasses the time grid. |
| Alt-click an interior point | Delete it and reconnect its neighbours. |
| Alt-drag from a point or empty space | Erase crossed interior points in one undo step. Start away from a segment to avoid bending it. |
| Ctrl-drag a segment | Repaint that section freehand. |

**Time snapping** follows the MIDI editor’s snap button and grid division, including swing. It applies to inserting and moving points. **Snap (N)** separately controls semitone snapping. If the snapped position falls outside the note or on an existing point, use a finer grid or bypass time snapping. Interior points stay at least one MIDI tick apart.

**Custom assignments.** Change assignments in REAPER’s Preferences under Mouse Modifiers. The extension reads them at the start of each gesture and leaves REAPER’s preferences untouched. MIDI CC mode uses the MIDI CC event and MIDI CC segment contexts. Envelope mode uses Envelope point and Envelope segment. Both use MIDI CC lane assignments away from the curve. Supported actions include moving, axis constraints, copying points, ignoring snap, insertion, deletion, individual resets, segment movement, curvature and fine vertical envelope edits. Segment moves operate on the two bounding points regardless of time selection. Drawing uses the extension’s stroke tools. Freehand reserves plain dragging over a segment for painting when the default move action is assigned. An unassigned segment double-click falls back to the CC lane double-click for insertion.

Custom actions, scripts, property dialogs, marquee selection and operations on groups of selected points are unsupported. Unsupported assignments on the selected curve do nothing. Vibrato and Segment vibrato retain their own gestures.

**Point storage.** Each completed edit is one undo step. The extension stores anchors and shapes as non-playing MIDI metadata and restores them on reopen or undo when the note and generated MIDI still match. It can reconstruct up to 64 handles from existing MIDI. Editing a dense imported curve through its handles may approximate it.

**REAPER’s pitch bend lane** uses one pitch point per handle when you edit a curve with handles. Four handles give you four pitch points. Adjacent segments share the middle points, and REAPER’s native shapes and Bézier tension control the transitions. You can insert a handle between two points if there is a free MIDI tick between them. Existing MIDI stays untouched until you edit it. Editing the handles of an older sampled curve can slightly change the bend between them as it switches to native interpolation. Vibrato still uses its own pitch samples.

**Freehand** simplifies each new stroke when you release the mouse. The on-note handles use the same points as REAPER’s pitch bend lane. A straight stroke across a whole note needs only two points. Curved strokes use short straight segments, and Snap keeps each pitch change at the tick where you drew it. If a note still needs more than 64 points, the lane keeps the extra detail and the editor shows a simplified set of handles.

Repainting part of a note preserves pitch events on either side. The editor can add points at the edges of your stroke to keep the new bend local. A vertical stroke changes one MIDI tick. For a full reset, use Flat (0). A new Smooth stroke still extends its first and last values to the note boundaries. You can draw vertically or backwards. Drawing over an earlier time replaces that section with the newest stroke. Dragging beyond the right edge keeps the endpoint following the mouse vertically. An ordinary single click without dragging only selects. You can audition the result after releasing the stroke. Drawing does not stream live MIDI.

**Snap (N)** rounds Freehand pitches, Smooth stroke endpoints and newly placed or dragged handles to the nearest semitone. Snapped Freehand strokes hold each pitch. Smooth transitions and vibrato can pass through pitches between semitones. Toggling Snap leaves existing MIDI unchanged.

**Cursors.** The overlay requests [REAPER’s named cursors](https://www.reaper.fm/sdk/cursors/cursors.php) for the current mouse assignment, including overrides in the REAPER resource folder’s `Cursors` directory. Point movement uses the four-way cursor, segment movement uses vertical arrows, and Bézier adjustment uses horizontal arrows. Drawing, insertion, deletion and copying use their own cursors. An axis-constrained drag switches to the corresponding directional cursor once the axis is established. Vibrato uses the four-way cursor for its two controls. If a host cursor is unavailable, the extension uses a system cursor.

The plugin filters F, S, V, G, N, 0 and Escape at the macOS application’s `sendEvent:` entry, before REAPER/SWELL translates native shortcuts; S changes tools without slicing, and Escape disables MPE editing while keeping the MIDI editor open. Modified shortcuts such as Cmd-S remain available to REAPER, and text fields retain normal typing.

**Vibrato** applies to the whole note with V or to a single segment with G. To add vibrato after a bend, double-click in Smooth or Freehand to put a handle at the end of the bend, press G and click the section to its right. G shows the original handles so you can return to each segment independently. With only the two endpoint handles, the segment spans the whole note. Applying V again replaces segment settings across the note.

Both tools use the same controls. Drag up/down for depth (0–200 cents) and right/left for rate (2–10 Hz). **Shift-drag right/left to move the start later/earlier; Shift-drag up/down to lengthen/shorten the ramp-in.** Start and ramp are percentages of the chosen note or segment. A tooltip beside the pointer shows all four settings during the gesture. Defaults are 35 cents, 5.5 Hz, start at 15%, ramp over 35%. Each release is one undoable replacement, rather than another additive pass. The original pitch baseline and vibrato settings are saved as non-playing MIDI sequencer metadata in the take, so they survive editor closure and project saves. Playback remains ordinary pitch bend MIDI. A short release fades back to the baseline at the end of the selected span. Each application uses at most 4,096 sample intervals. REAPER connects new vibrato points with linear pitch bends. Existing stepped vibrato stays unchanged until edited.

The editor reads saved whole-note vibrato from 0.2.0. Vibrato without saved settings, including plain imported MIDI, is treated as existing pitch data. Editing a vibrato curve with Freehand, Smooth, or Flat removes its editable vibrato layer. Native edits that change the stored note identity or generated bend events invalidate that layer; a subsequent vibrato application uses the current pitch curve as its baseline. Very dense original curves are sampled into a bounded baseline when the layer is first created.

**Undo:** Cmd-Z undoes the last edit; Cmd-Shift-Z redoes it while edit mode is on. Each committed curve is one undo step. Native edits, undo, and redo are re-read so displayed curves reflect the MIDI take rather than a separate saved drawing.

## Mapping and channels

The overlay shows pitch bends on MPE member channels 2–16. Channel 1 is the lower-zone manager. Its shared pitch bends stay in REAPER’s pitch bend lane and are excluded from both the faint preview and the editable curves. You can still edit a note on channel 1. Its first per-note edit moves it to an available member channel without copying the shared bend.

The overlay reads the active take's editor zoom and scroll state and attaches to the piano-roll child view. It follows scroll/zoom with a 60 Hz common-run-loop viewport timer, a coalesced update immediately after native wheel/trackpad delivery. Layout refresh is separate from MIDI-content polling. Per-channel binary-search lookups avoid rescanning all bend events for each rendered pixel. A view change during a stroke cancels that stroke. Scrolling passes to the native editor. Changing the active editor, take, or project closes edit mode.

The implementation uses the undocumented `CFGEDITVIEW`/`CFGEDIT` item-chunk layout fields, following the approach used by [js_Mouse editing scripts](https://github.com/ReaTeam/ReaScripts/blob/master/MIDI%20Editor/js_Mouse%20editing%20-%20Slice%20notes.lua). It requires the **js_ReaScriptAPI** extension to locate piano-roll child 1001. It does not use that extension to create a separate editor. Both beats and seconds timebases map stroke samples back to PPQ; tempo changes in a seconds view are handled through REAPER's time conversion APIs.

A note already on a member channel retains that channel when it has no overlapping note on the same channel. Otherwise the extension allocates a member channel containing no notes or channel events anywhere in this take. Repeated edits reuse the assigned channel. When no safe channel remains, the edit is refused. Edited curves no longer add resets at note-off: extending a note holds its final pitch. Instead, on channels edited by this plugin, notes without an explicit initial bend receive a neutral pitch bend before note-on. Existing initial bends are preserved, and overlapping voices on the same channel are not reset underneath one another. Generated start resets are tagged so native note moves relocate them safely. A 100 ms background check reconciles the active MIDI take even with the overlay off; it waits until mouse editing and playback/recording stop and does not create a separate undo step. Muted notes receive muted resets. Older untagged end resets are preserved because they cannot reliably be distinguished from intentional pitch data; if one is already inside an extended note, redraw that note's curve to replace it. Only pitch bend messages within the selected note's interval on its destination channel are replaced, using one bulk raw-MIDI write. Unrelated event bytes and flags are retained, and associated Bezier metadata is removed only with a replaced pitch event. A complete raw MIDI snapshot is validated against the note count before any mutation. The reader grows its reusable buffer whenever REAPER leaves the output size equal to capacity—even if the API reports success. This native behaviour occurs when a buffer is too small; accepting that buffer caused the earlier size-dependent failure. Both the generated stream and post-write note count are checked, and only a validated snapshot may be used for rollback.

MIDI sorting is disabled during the edit batch and performed once after the bulk write. Undo capture is limited to item changes. The released frame reuses the edited controls and updates the in-memory model directly rather than reconstructing handles or enumerating all MIDI again. Handle clicks use cached state when the project revision is unchanged; painting and active gestures do not serialize the take.

Calls exceeding 16 ms are recorded by operation name and elapsed time in `/tmp/reaper_mpe_performance.log`. This log contains no MIDI or project contents.


## Current limitations

- The active take is rendered; other takes visible behind it are not overlaid. Repeated loop-source occurrences, drum/notation modes, hidden/folded rows and scale-remapped rows are not supported. Use a standard piano roll with every pitch row visible.
- Allocation checks this take, not other items, pooled-source instances, sustain pedal state, or instrument release tails. It reserves at most 15 newly allocated member channels. It does not redistribute existing shared-channel pressure, CC74 or other expression when a note is moved to a new channel.
- Pitch rendering uses MIDI's channel state. If existing notes share a channel, their bends are shared until independently edited onto separate channels. Muted notes' curves are shown dimmed.
- Bézier segments use REAPER’s native CC shape and tension. Pitch bends use 14-bit MIDI values. Events at the same MIDI tick are coalesced. Curve endpoints stay before note-off so redraws do not leave stray events on the next note.
- Later native move/copy/resize operations do not automatically carry attached expression: these are channel MIDI events. Turn edit mode off for native note manipulation. Re-enable it to see the resulting MIDI.
- The mock host and isolated REAPER tests use controlled viewport geometry. Real window layout, docking, display scaling and instrument playback require interactive testing.

## Build and install

The shell scripts below build/install on macOS 11+ with Apple Command Line Tools, REAPER, and js_ReaScriptAPI. They produce an ad-hoc signed universal Apple Silicon/Intel dylib. Windows uses the CMake instructions below or the prebuilt x64 release archive.

```sh
./scripts/bootstrap.sh
./scripts/build.sh
./scripts/install.sh
```

Install defaults to `~/Library/Application Support/REAPER/UserPlugins/reaper_mpe_editor.dylib`. A custom UserPlugins directory can be passed as the first install argument. The previous dylib is backed up with a `.previous` suffix. Restart REAPER after installing/updating. To uninstall, quit REAPER and remove the dylib.

`build.sh` runs mathematical regression tests, builds/signs the plugin, then loads that actual dylib into an in-memory host for integration tests:

- Curve mapping, pitch saturation, freehand and cubic interpolation, tick coalescing.
- Vibrato fade-in/out, peak depth, cycle rate, deterministic variation, linear interpolation and independent segment edits across a tempo change.
- Mouse assignment lookup and remapping, grid snapping and bypass, individual resets, segment movement and eraser sweeps.
- Semitone snapping, partial Freehand replacement, and preservation of untouched pitch events and their flags.
- Three-semitone joins in both directions at five vertical zoom levels, in both drawing modes.
- Minimal flat/straight/eased handles, backward and vertical strokes, note-edge tracking, repeated complex smooth edits with bounded sample counts, handle ordering and bounds, smooth interpolation without overshoot, and actual mouse-driven handle edits preserving endpoint pitch and generating the expected MIDI values.
- Blank/existing/muted bend rendering data, interpolation, multi-take layout parsing.
- Persistent Cocoa overlay, native tool actions, keyboard and toolbar state synchronisation, handle colours and live point scaling, vibrato tooltip lifetime, repeated curve replacement, overlapping-note channel isolation, unrelated controller preservation.
- Undo transaction boundaries limited to item state, exact-stream rollback on write failure, stale-stroke rejection, and assertions that each edit uses one bulk write and one final sort.
- Handle-click assertions for zero chunk reads, MIDI hashes or full enumerations when state is unchanged; release assertions for no full model reload.
- Regression for REAPER returning success with an unchanged, unfilled buffer: retry at a larger capacity before any write.
- `tests/native_probe.mm` exercises the actual built plugin against native REAPER APIs in an isolated resource/project. A 96-note, roughly 22,000-controller fixture (264 KiB raw MIDI) passes 30 mixed freehand/smooth/vibrato edits with all original note attributes preserved. User fixtures and isolated resources remain in ignored `build/`.
- Raw MIDI byte/flag preservation, initial event ordering, Bezier cleanup, malformed-buffer rejection, and a 50,000-event replacement.
- Application-entry event filtering with a test application that processes shortcuts before Cocoa view dispatch: plain/Shift F/S, repeat/release consumption, modified shortcut forwarding, text entry, and Escape swallowing after overlay removal.
- Native accelerator fallback, timer cleanup, and immediate scroll mapping updates without MIDI-content changes.

Source layout: `src/plugin.mm` contains the REAPER/Cocoa integration; `src/plugin_win.cpp` contains the Win32 overlay; `src/curve.h` contains curve and allocation logic; `src/view_state.h` parses editor geometry. Tests live in `tests/`.

Official Cockos REAPER SDK and WDL headers are downloaded into ignored `third_party/`. Original license notices remain intact. Tested SDK revision: `c0eafe87863b2bf69c5c822760f1b32a753b211b`; WDL revision: `61c5553aad0d257775a4dd7bf36b8be617ec8281`.

## GitHub Actions and releases

`Build and release` builds on pushes to `main`, pull requests, version tags and manual dispatch. macOS builds a single ad-hoc signed universal dylib; Windows builds an x64 DLL with a statically linked runtime. Both run the portable engine tests; macOS also runs Cocoa keyboard and mock-host integration tests; Windows verifies DLL loading, exports and clean unload. Native REAPER is not installed on CI runners.

Pushing a new `v*` tag publishes a GitHub prerelease after both platform jobs pass. For a stable release, verify the downloads and mark the release as latest on GitHub. Each release contains platform ZIPs, installation instructions, SDK/WDL notices, and SHA-256 checksums. The first release is `v0.1.0`. The Windows overlay draws into a transparent child window so playhead updates can repaint the piano roll independently. If the host cannot create a layered child, the overlay falls back to direct painting with a final redraw on transport stop. Windows CI simulates playhead strips, partial paints and resizing in a native test window.

CMake build (macOS with CMake or Windows with Visual Studio 2022 C++ tools and CMake):

```sh
python scripts/bootstrap.py
cmake -S . -B build/cmake
cmake --build build/cmake --config Release
ctest --test-dir build/cmake -C Release --output-on-failure
```

On Windows use `-G "Visual Studio 17 2022" -A x64` when configuring. On macOS add `-DCMAKE_BUILD_TYPE=Release '-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0` for a universal release build. Windows installation: copy `reaper_mpe_editor.dll` to the `UserPlugins` directory opened by **Options > Show REAPER resource path**, then restart REAPER. Windows uses Ctrl-Z/Ctrl-Shift-Z for undo/redo; F/S/V/0/Escape and mouse tools match macOS.
