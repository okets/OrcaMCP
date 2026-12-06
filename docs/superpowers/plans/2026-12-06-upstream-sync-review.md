# Upstream sync review, 2026-12-06

Range: `aefb6b3d66..upstream/main` (1a94122410), 476 non-merge commits. Four read-only reviews (GUI; libslic3r;
printers, network and CI; upstream's new MCP server against ours). A trial `git merge-tree` of `mcp` against
`upstream/main`: 26 files, about 88 conflict hunks (Plater.cpp 36, GUI_ObjectList.cpp 16, Plater.hpp 6, IMSlider.cpp 3).

## Waited-for pull requests and the Design tab

- **#17404 (by-object gantry direction): still open**, no activity since 2026-11-11. Keep avoiding the right side of
  the plate in by-object mode on the Creator 5 Pro.
- **#17825 (our fix CJ): merged** upstream 2026-11-24 (e56fd1ed44). Drop ours in the merge.
- **Design tab:** still off unless `enable_cad_feature` (or `--cad`). 39 commits: its commands moved onto upstream's
  MCP server (88 commands, unlisted), `src/slic3r/GUI/CAD/McpControl.cpp` and `tools/orca_cad_mcp_bridge.py` deleted,
  a few sketch fixes (constraints, loop areas, degrees of freedom, thread bores). The CLAUDE.md check commands grep a
  label (`CAD feature (experimental)`) and paths that no longer exist: update them.

## Major new features

### 1. Upstream's official MCP server (#17819, merged 2026-11-26)

Opt-in (`mcp_enabled` off by default), port 13619 by default (inside our 13618-13627 range), bearer token in
`<datadir>/mcp/token`, discovery file `<datadir>/mcp/server.json`, stdio bridge `orca-slicer --mcp-stdio`, Preferences
"AI features" group, client entry name `orcaslicer` (ours `orca-slicer`, so no file is overwritten, but a client can
hold both). 139 slicer commands: about 76 overlap ours, about 63 are new to us:

- GUI driving: `widget_list` (whole UI tree incl. ImGui, gizmos, web pages), `widget_click`, `widget_set_value`,
  `keyboard_press`, `mouse_gesture`, `dialog_answer`, `dialog_auto_answer`, `gizmo_pick_file`, `webview_run_javascript`.
- Capture: `window_screenshot`, recordings (ScreenCaptureKit on macOS 14.4+, own windows only). Touches the
  "never capture the screen" default: the user's call.
- Scripts and replays: `script_run` (Python with the `orca` API), `replay_export`, `replay_run`, `--run`.
- Others: `preferences_get/set`, `settings_list_pages`, `calibration_generate_test`, `object_add_text/svg`,
  `object_measure`, `object_simplify`, `object_center`, `object_scale_to_fit`, `plate_duplicate`, plugin management,
  `printer_test_host`, `window_set`.

Ours has what theirs lacks: off-screen `render_plate_view`, direct painting, texture displacement, mesh health,
`pick_facet`, Flashforge, colour mixing, instances, `next_steps`, wait caps.

Underneath, upstream moved much of the Plater our tools call into `GUI/Operations/` with `Ops::Prompts` arguments
(`split_object`, `new_project`, `reload_from_disk`, `export_stl`, `load_shape_object`, `change_filament` /
`delete_filament`, the CGAL repair, `save_project`). That refactor is most of the merge's cost whatever we decide.

Options: (A) both servers on; (B) keep ours, theirs compiled but off; (C) re-host our tools in their catalog
(weeks); (D) B plus wrappers that call their commands in-process from our server.
**Recommendation:** B now (and move their default port to 13628, outside our range), D as a later increment for the
GUI-driving, dialog and script families. Merge: 2-4 agent-days; port and Preferences 0.5 day; D 2-4 days.

### 2. Planar bucket fill in painting (7ce113621b, #15787)

Fills every face parallel to the clicked one within 0-10 mm, optionally connected only, in colour, support, fuzzy
skin and painted-modifier painting. Tool: `paint_object` `selection: "planar"` with a `pick_facet` seed,
`plane_offset_mm`, `connected`. 3-4 h. **Do it.**

### 3. Filament slots independent of toolhead count (bd9f5261ab, #17847)

The sidebar adds and deletes slots on every FFF printer; deleting on a multi-tool printer asks "shift the tool
numbers?" (`confirm_tool_shift`). Our `add_filament_slot` refusal (`fixed_slots`, OrcaMCPFilamentSlots.cpp) and text
are now wrong, and suppression would answer the new prompt silently. Tool: drop the refusal, add `allow_tool_shift`
to `delete_filament_slot` and report the shift. 2-4 h. **Required with the merge.**

### 4. Filament changes in spiral vase mode (e78a5d39b2, #17054)

Upstream now prints them (flat change layer, spiral resumes) and removed its static vase clear. This reverses carried
fix BI's vase rule: `CustomGCode::tool_changes_off` (vase), `add_layer_gcode`'s refusal, `layer_gcodes`'
`inactive_reason`, and BH's vase-toggle clear (`clears_plate_layer_gcode`) must follow upstream. 4-6 h with tests.
**Required with the merge.**

### 5. Split keeps negative parts and modifiers (77dbd7dbdc, ae92e7d071)

Every piece gets the modifiers it overlaps, painted modifiers follow their part. `split_object`'s `dropped_volumes`
now names kept volumes, its description is wrong, and `splits_to_several_objects` refuses a case upstream now splits.
Upstream's `keep_z` / `SplitResult` can replace our `MCP_PROMPT_SPLIT_FLOATING`. 2-3 h. **Required with the merge.**

### 6. Co-extruded colours (9c0d948575, #17541)

A slot can hold two or more solid colour blocks. `set_filament_color` takes one hex and flattens multi-colour slots.
Tool: `colors: [...]`, `kind: solid|coextruded|gradient`. 2-3 h. **Do it.**

### 7. Text bent along an arc (8ce5eb7b12, #17943)

We have no text or SVG tool at all (an old gap). A new `add_text` (text, font, height, depth, `arc_radius_mm`) is
8-12 h; upstream's `object_add_text` / `object_add_svg` could also arrive through option D. **Later.**

## Smaller gaps and changes

- `move_object` `center_on_plate`, upstream's Center button (ce7f703e68). 1-2 h.
- Printed layer count: upstream now skips layers with no extruder (2be8e9e955); `get_print_estimate`'s copied
  `count_layers` drifts from the G-code. 1-3 h.
- `test_print_host`: the connection dialog's Test button. 1-2 h.
- Printer plugin manifests `printer_plugins`, `printer_asset_plugins` (9b886b5346): refuse writes in `apply_config`. 1 h.
- Existing bug: `get_valid_config_keys`' `per_object_keys` lists `wall_filament`, `sparse_infill_filament`,
  `solid_infill_filament`, which do not exist (`*_filament_id`). 1 h.
- Flashforge non-ASCII file names (30d283fe75): take the sanitizer; live-check that the slice table still attaches.
- Printer model ids renamed (3143363b63, Creator 5 Pro now `flashforge-flashforge-creator-5-pro`): live-check the
  device binding.
- `match_project_to_printer` for other printer agents' filament sync (Happy Hare, Snapmaker U1, QIDI Box). M, later.
- Simplify / subdivide mesh tools (old gaps; subdivision changed in ab4c87ed45). M, later.
- Upstream signatures that simplify our hooks: primitive size (CG), `export_stl` returning files (BA/BE),
  `export_gcode_3mf(bool, path)` (AZ), `load_modifier(..., error)`, `set_volume_type(..., Prompts)`.

## Carried fixes

- Fixed upstream, drop ours after checking: CJ, AK (074be951e5), AO (16cc702d8d), AP (bd9f5261ab), CG (spelled
  differently, so its probe reads 0), BN (#17237; keep our BP gate and BO).
- Partly fixed, reconcile: AT/AQ (821b602c4d covers feature keys and layer ranges, not support, wipe tower or tool
  changes), AG (upstream notifies every instance as new, ours as place-only: keep ours), BH (static vase state gone),
  BI (79d5833e28 counts a part's feature filaments; 5a5b8c2d99 touches `Print::extruders`).
- Still ours: AU, AV, AY (upstream adds a `cancel_slicing()` that clashes by name), AZ, BC, BF, BG, BO, BP, Y, the
  HttpServer items (M, N, R, AJ, BT; upstream's HttpServer unchanged), AI (upstream added a non-GUI
  `fix_model_with_cgal` called from a worker on the live object: route it through our three steps).

## Build and CI

- Full deps rebuild on every platform: wxWidgets pin moved, new `dep_AsyncMqtt`, OpenCV flags, patch re-unpack.
- `build_all.yml`: upstream's new `mcp_sweep_linux_x86_64` job looks for `OrcaSlicer_Linux_*` artifacts and would
  fail on ours: adapt or drop. Take the slice-check fingerprinting steps.
- Upstream's new Python tests in `scripts/tests/` will run in our Python tests workflow: check they pass.
- Two shutdowns (`stop_automation` vs our `shut_down` + `_Exit`) and two modal hooks to order in GUI_App/MainFrame.
