# CLAUDE.md - OrcaMCP Project

This file provides guidance to Claude Code when working with the OrcaMCP project.

---

## Project Vision

**Goal:** Enable Claude Code to control all aspects of OrcaSlicer through natural language commands.

OrcaMCP adds an MCP (Model Context Protocol) server to OrcaSlicer, allowing AI assistants to:
- Load and manipulate 3D models
- Configure print settings
- Slice and export G-code
- Send prints to printers
- Visualize the build plate

### Why This Matters

Traditional 3D printing workflow requires manual interaction with slicer software. OrcaMCP enables:
- **Natural language control**: "Load this STL, orient it for minimal supports, slice at 0.2mm layer height"
- **Local-first AI**: No cloud dependency - runs entirely on your machine
- **Full automation**: Complete slicing workflows via Claude Code CLI
- **Visual feedback**: Turntable previews show results of operations

### Testing Guidelines

**IMPORTANT:** When testing OrcaMCP functionality, always use the MCP tools directly (`mcp__orca-slicer__*`), NOT direct HTTP calls via curl. The MCP interface is what we're testing - direct HTTP bypasses the bridge and doesn't validate the full integration.

---

### Platform Build Commands

**Windows:**
```bash
cmake --build . --config %build_type% --target ALL_BUILD -- -m
```

**macOS:**
```bash
cmake --build build/arm64 --config RelWithDebInfo --target all --
```

**Linux:**
```bash
cmake --build build/arm64 --config RelWithDebInfo --target all --
```

### Build System
- Uses CMake with minimum version 3.13 (the deps 3.10); upstream's CI builds with CMake 4.3 on every platform
- Primary build directory: `build/`
- Dependencies are built in `deps/build/`
- Windows builds use Visual Studio generators
- macOS builds use Xcode by default, Ninja with -x flag
- Linux builds use Ninja generator

### Testing
Tests are located in `tests/` using Catch2 framework:
- `tests/libslic3r/` - Core library tests
- `tests/fff_print/` - FFF slicing tests
- `tests/sla_print/` - SLA tests

```bash
cd build && ctest --output-on-failure
```

---

## Architecture

```
┌─────────────────┐         ┌──────────────────────┐         ┌─────────────────┐
│   Claude Code   │  stdio  │  orcamcp-bridge.py   │  HTTP   │   OrcaSlicer    │
│      CLI        │◄───────►│     (Python)         │◄───────►│  13618-13627    │
└─────────────────┘         └──────────────────────┘         └─────────────────┘
                                                                      │
                                                                      ▼
                                                             ┌─────────────────┐
                                                             │  OrcaMCPServer  │
                                                             │                 │
                                                             │ - JSON-RPC 2.0  │
                                                             │ - Tool registry │
                                                             │ - Thread-safe   │
                                                             └─────────────────┘
```

### Key Design Decisions

| Decision | Choice | Rationale |
|----------|--------|-----------|
| Transport | HTTP + stdio bridge | OrcaSlicer is a GUI app; pure stdio doesn't work. `/mcp` is also MCP's Streamable HTTP, so a client can connect without the bridge, to one running instance and its 117 tools (`docs/setup/configuration.md`) |
| Server location | Embedded in OrcaSlicer | Reuse existing HTTP server, from port 13618; several instances each take their own port (see "Several instances at once") |
| Protocol | JSON-RPC 2.0 over HTTP | Standard MCP protocol |
| Threading | Main thread via CallAfter | OpenGL/GUI operations require main thread |

---

## Implementation Status

**Status**: Complete & Tested ✓

### MCP Tools (117 in the app, 121 reachable)

The registry holds 121: the app serves 117 through `tools/list`, and four are registered as
bridge-only and served by the bridge: `start_orca`, which launches OrcaSlicer and so cannot be
answered by it, `wait_for_slice`, a wait the app's one request thread could not do without
stalling every other call, and `list_instances` / `select_instance`, which choose the running app
the bridge talks to.
Every tool's category is the row it sits in below. To regenerate the counts after adding a tool:

```bash
grep -hA1 -E '^\s*register_(bridge_)?tool\(\{' src/slic3r/GUI/OrcaMCP/*.cpp | grep -coE '^\s*"[a-z0-9_]+",'
```

| Category | Tools |
|----------|-------|
| **Scene** | `get_scene_info` (plates, each with `plate_index` and `is_current` (the plate per-plate tools act on; `index` kept), objects, each with `object_id` (the index every tool takes; `object_index` the same, kept; `internal_id` the app's ObjectID, stable while the app runs, taken by no tool -- it was `id`, which an agent passed as the object_id), `filaments_used` — read that, not `extruder_id` — and `texture_layers` / `needs_bake` / `model_uv` (texture displacement state, cheap: no selector; also in `load_model`'s `loaded_objects` and `get_object_info`, whose volume rows add `model_uv`, `texture_layers`, `texture_paint_layers`), `mesh_warning` (the object list's warning icon, with its reason; `with_model_object_features` adds the mesh-health numbers), and each plate's full occupancy: object footprints with brim, the prime tower, excluded bed areas and `exclusion_regions` (every exclusion region as the 3D view resolves it, upstream's `get_bed_excluded_regions_by_extruder`: outline, footprint, Z range, `extruders`, `legacy`; collision volumes also in `occupancy` as `exclusion_volume`); `unplaced_objects`: every object with an instance on no plate, and which (`unplaced_instances`); each plate's own `settings` in `set_plate_settings`' argument shape and the `effective` bed type, print sequence and spiral vase; each plate's `layer_gcodes` (the layer slider's pauses, filament changes, custom and template G-code: `layer`, null while its layers are not known -- on a plate other than the current one too --, `z_mm`, `type`; a filament change's `active`, false with `inactive_reason` where the G-code has nothing for it -- by object, objects on several filaments, one filament in the project, an older mode, the filament already printing there, above the last layer --, null while not known (another plate; before a slice, above where the slicer's layers must reach: the objects' top scaled by Z shrinkage less half their largest layer, `layers_reach_mm`; a variable layer height's largest stored or per nozzle, `Slicing::max_layer_height_from_nozzle`); probes BI, BJ); each plate's `print_order` / `print_order_differs` / `print_order_note` (a by-object plate's instances in the order that will print, as `Print::sequential_print_clearance_valid` works it out, which may put an object later than its list place; the current plate only, after pending settings are applied and while the pipeline is idle, else `print_order_unknown`: `not by object`, `not the current plate`, busy, nothing to print); an object with several instances on a plate is listed once; `open_dialogs` / `system_dialog_open` / `untracked_modal_loop`: a dialog waiting for the user), `new_project`, `load_project` (both cancel a running slice; refused while the startup restore prompt waits), `restore_unsaved_items` (that prompt's answer: `restore: true` loads the crashed session's backup as the project, `false` deletes it for good (`backup_deleted`); the description tells the agent to ask the user when it cannot tell which; dialogs suppressed, the call waiting until the answer is carried out; refused with no prompt open), `save_project`, `export_3mf` (both save through the GUI's own Save steps, `Plater::save_project_as`: named after the file only once it is written, then marked saved; probe BK), `export_stl` (the app's Export all objects as one STL / as STLs, or with `object_ids` the object menu's Export as one STL / as STLs, whose file and folder dialogs `output_path` answers: STL or DRC, negative parts cut away, `one_file_per_object` into a folder, never overwriting there; `files` lists what was written; the user's selection put back, no undo step; a file not written is an error, probe BA) |
| **Models** | `add_primitive_object` (a primitive as its own object, the canvas's Add Primitive: `shape`, optional `size` as `add_volume`'s; one undo step; `object_id` of the new last object), `load_model` (`import_options` chooses a STEP, AMF or CAD 3MF import's keep names, sort, load as and name clean-up for the call, refused for other files, the saved choice for what it leaves out; a 3MF is always geometry only: never its presets, never a rename; `.gcode` / `.gcode.3mf` only onto an empty scene, as a preview; returns `loaded_objects` in `get_scene_info`'s object shape, `filaments_added`; `multipart: merge\|separate`), `auto_orient` / `arrange_objects` (the current plate's objects -- `arrange_objects` also `plate_index`, made current first as the plate's own Arrange icon does, or `all_plates` as the A key does; a locked plate refused; the arrange menu's options `spacing_mm`, `auto_rotate`, `allow_multiple_materials`, `align_to_y_axis`, `avoid_calibration_region`, `reset_options` saved as the menu saves them (align to Y in memory only), reported as `arrange_options`; answered once the job has been applied, with `objects`, each one's placement and `previous_object_id` when the arrange re-sorted the objects, and `object_id_changes`: every object in the scene the arrange renumbered, those on other plates too, or `finished: false` past the wait's cap, `status: cancelled` when the app cancelled it; see "Waiting for a UI job"), `get_object_info` (incl. every volume with its type, filament, and `bounding_box` / `position` in plate mm on instance 0; a painted modifier's `host_volume_id`, `depth_mm`, `painted`, `settings` and coverage), `get_mesh_health` (mesh errors behind the object list's warning icon: the icon state, its tooltip less the GUI's "click the icon" line, open edges, recorded repairs, shells, per object and per volume; an object with open edges gets `next_steps` to `repair_mesh`), `repair_mesh` (the object list's own Repair, upstream's `repair_mesh` (CGAL 6.2), on every platform: each volume repaired in place -- cracks welded, shells oriented, holes filled, self-intersections and shells of fewer than 4 facets removed -- never split or deleted, one no solid can be built from left as it is and named; the object dropped onto the bed; `volume_id` for one volume, `keep_painting` (default: the app's setting, stated as `keep_painting_from`); an open gizmo is closed only when there is a repair to apply (`closed_toolbar_tool`; closing a painting gizmo records its own undo step, as for the user); one undo step, none for nothing to repair; a negative or out-of-range `volume_id` is refused; answers `before` / `after` (`get_mesh_health`'s numbers, `volumes`, `painted`, `position`), `repair` (upstream's `MeshRepairStats`, summed, with `volumes_repaired`) and the placement; refused while the pipeline is busy, a job runs or the app's own Repair runs; nothing applied past the call's wait cap; `plate_index` / `all_plates` repair every object of a plate or of the project, as the plate menu's Fix All / Fix All Plates (locked plates included; the current plate unchanged): planned one after another within the one wait cap, those finished applied under one undo step, per-object `result` and `counts` as the app's notification counts them, `next_steps` for objects not reached; see "Mesh repair"), `get_object_components` (loose parts, stray shells: every shell of each model part), `rename_object` (the object list's rename: `volume_id` for a volume; a one-part object's part follows the object's name; a name empty or with a character the list refuses is refused), `set_object_printable`, `split_object` (the object list's Split: `to: objects` -- one object per solid part, or per shell of a one-part object, which splits too when it holds modifiers; every non-part volume goes to the pieces its box overlaps, or the first when none, a painted modifier to its part's pieces that hold its paint (`carried_volumes` lists the copies; a painted modifier no piece holds: `dropped_volumes`); `keep_height` answers the app's floating-pieces prompt (`MCP_PROMPT_SPLIT_FLOATING`); the pieces are the last objects -- or `to: parts`, one part per shell of `volume_id`; `keep_painting` as `repair_mesh`), `add_volume` (the list's Add Part / Negative Part / Modifier / Support Blocker / Enforcer: a primitive `shape`, beside the object, of `size` (mm, the shape's own fields: cube x/y/z; cylinder, cone, disc diameter/height; sphere diameter; torus inner_diameter/tube_diameter), a tenth of the bed's longest side without it (no size dialog), which moves the instance's rotation and scale into the volumes (`instance_transform_moved_to_volumes`; probe AK), or a `file_path`, which answers the list's file chooser; `type: painted_modifier` the list's Add Painted Modifier, on a model part (`host_volume_id`, default the first; `depth_mm`), no shape, painted nowhere until `paint_object` paints it), `set_volume_type` (the list's Change Type; volumes re-sort, so the answer gives the new `volume_id`; the last solid part stays a part; a part with painted modifiers on it turned into anything else answers `orphaned_painted_modifiers`, which print nothing, and a `delete_object` next step), `assemble_objects` (the list's Assemble: two or more objects into one multi-part "Assembly", each object's first instance; a cut piece refused), `merge_parts` (the list's Mesh boolean: parts unioned, negative volumes subtracted, modifiers / part settings / layer ranges / brim ears not carried, every instance merged into one mesh; `boolean` says when the union failed), `mesh_boolean` (the Mesh Boolean gizmo's union, difference and intersection, upstream #17789: one object's parts (`object_id`, `volume_ids`, `tool_volume_ids`) or whole objects on one plate, none cut (`object_ids`, `tool_object_ids`); the gizmo's own capture, plan and apply (`MeshBooleanOps.cpp`, item CN), the boolean on the HTTP thread within the call's wait as `repair_mesh`'s repair; one "Mesh Boolean" undo step; `delete_input` for a difference's tools or an intersection's others; `new_object_ids`, `deleted_*_ids`, `object_id_changes`), `invalidate_cut_info` (the list's Invalidate cut info, for every piece of the cut), `reload_from_disk` (the list's Reload from disk of an object or `volume_id`, or without `object_id` the plate menu's Reload All: each part takes its file's mesh as it is now; a file found neither where it was loaded from nor beside the object's file is refused, naming it, unless `file_path` answers the app's locate dialog -- once: a file still missing after it cancels the reload before any change; a cut piece refused, as the object list's menu item is off for one, and Reload All, as the app's, takes a cut piece's parts loaded from a file (those the cut went through name none); `reloaded` lists the parts loaded anew; a file that fails to load is named and the rest still reload; one undo step, taken only before the first change -- probe BC), `replace_volume_with_file` (the list's Replace 3D file for one part, `file_path`, or with `folder` Replace all with 3D files, parts whose file of their source's name the folder holds; one undo step per part replaced, as the menu takes them, each once its file loaded; the file must hold one part; a cut piece refused; `replaced`). Every part tool: one undo step, none for a change of nothing; an open toolbar tool closed right before the change (`closed_toolbar_tool`); refused while an arrange or orient runs; see `docs/tools/reference.md` |
| **Transforms** | Every transform, and `get_object_info`, reports each instance's placement (`instance_placement`: its plate and whether it is inside it), `plate_index` (instance 0's plate), `plate_indices` and `on_bed` (every instance inside the plate it is on). `move_object` (`center_on_plate: true` centres the object, or `volume_id`, in X and Y on the plate its first instance stands on, else the current plate, as the move gizmo's Center button; no `x`, `y`, `z` or `relative` with it; `centered_on_plate`), `rotate_object` (a change in degrees; `relative: false` is refused), `scale_object`, `mirror_object`, `flatten_object` (the named object only, which replaces the selection, as the GUI's Orient does for a selection; an object with an instance on a locked plate is refused; answered once its orient has been applied), `drop_to_bed` (the app's Drop: the lowest point -- the parts', for an object -- to Z=0, up or down; the whole object's instances together by the lowest, then a floating one dropped unless its auto drop is off; `instance_id` that instance, then any other still above the bed too unless its auto drop is off; `volume_id` the volume within the object on instance 0, then the object's drop (`dropped_to_bed_mm`); one undo step "Move object", none when resting already; only the target object's instances are dropped after, where the GUI's move drops every floating object), `clone_object` (answered once its arrange has been applied, with `objects`, its ids as they are after it and `object_id_changes`; one undo step with the copies), `set_instance_count` (the GUI's Set number of instances without its number dialog: new instances a small step from the last one, as Add instance puts them -- `next_steps` names `arrange_objects` of every plate when one stands on no plate, of their plate when they overlap -- a lower count removes the last ones; 1 to 1000; one undo step, none for the same count; refused for an object with an unprintable instance or a cut piece, as the menu is), `fill_bed_with_instances` (the GUI's Fill bed with instances on the plate of `instance_id`, made current first, then that plate's arrange, which its finalize starts: answered once both are applied, `instances_added`, `instances_on_no_plate` (what the arrange could not fit, with `next_steps` to place or remove them), `object_id_changes`; one undo step, where the GUI takes two; takes the arrange menu's options), `cut_object` (the app's horizontal cut, put in as the cut tool's: the pieces on the plate and in the object list, `new_object_ids`, one undo step), `delete_object` (the object list's Delete, one undo step; `volume_id` for one volume -- not the last solid part, nor a cut object's solid part; a cut piece's siblings lose their link, `cut_info_invalidated_for`; `instance_id` for one instance -- not the only one, not with `volume_id` -- whose later instances move down one, on their plates too (probe AM)), `transform_objects` (rotate, scale, mirror and transform drop a resting object back onto the bed like the GUI; an explicit Z is kept). `move_object`, `rotate_object`, `scale_object` and `mirror_object` take `volume_id`: that volume changes within the object in plate axes on instance 0, about its own centre, then the object drops as the GUI drops it after a part changed (`dropped_to_bed_mm`) |
| **Plates** | `add_plate`, `select_plate`, `delete_plate` (these three refused while an arrange, orient or bed fill runs), `order_objects` (the plate menu's Order By: `by` name / filament / height / size, `descending`, the current plate, `plate_index` or `all_plates`; each plate's objects sorted within the list positions it holds, which on a by-object plate is the print order; the app reverses a list already in the order, so the tool sorts again until the direction asked is the one it has; already in it: `changed: false`, no undo step; one undo step else; answers `plates` with each plate's `object_ids` and `object_id_changes`), `set_prime_tower_position`, `set_plate_settings` (a plate's `name`, `locked`, `bed_type`, `print_sequence`, `first_layer_filament_order`, `other_layers_filament_order`, `spiral_vase`, as its settings dialog, name editor and lock icon change them; only what is given, one undo step, none for no change; a rename of a plate whose slice uses `{plate_name}` runs the plate's own rename refresh and answers `slice_invalidated: true`; a plate whose slicing settings change is made current first; `spiral_vase: on` is the dialog's Enable answered Yes: every object on the plate gets the vase's object settings, object-wide (`vase_settings_applied`, with `also_on_plates`; probe AN); a plate's own bed type only on Bambu Lab printers; custom filament orders refused with mixed filaments; a value the plate already has never refused, so `settings` round-trips; refused while an arrange, orient or bed fill runs) |
| **Config** | `get_presets` (`installed: false`: what the Setup Wizard offers -- printers of the installed vendors not enabled, of a vendor not installed when `vendor` names it (`vendors_not_installed`), filaments not enabled that suit the printer), `install_presets` (the wizard's install without its window: `PresetBundle::apply_vendor_config` in the cloud sync's merge mode, then what its Finish runs; a vendor's profiles laid into the data folder, models, nozzles and filaments enabled, the selection kept and no printer selected (`next_steps` names `select_preset`); answers `vendors_added`, `filaments_enabled`, `selection_kept` (printer, print preset, slots; `selection_changed` names each preset the reload replaced, one the printer no longer shows), `filament_maps_restored` (the reload resets each slot's extruder map; the install puts it back), `project_settings_changed`; refused while slicing, a UI job, unsaved preset changes, or presets the project carries of its own (a 3MF's), which its reload would drop -- save_project, new_project, install, load_project), `get_edited_presets` (25-48 KB), `get_config_values` (no arguments: the selected printer, print and per-slot filament presets with dirty flags, ~400 B; `keys`: just those settings, grouped by `apply_config` type, with `dirty` saved values and `unavailable`, why a tab hides or greys one out; `dirty_only`), `select_preset` (`type: printer` returns the resulting `filaments`, each with its observed `color_source`: `unchanged`/`remembered`/`default`/`other`; `type: filament` without `slot` refused with more than one physical slot, since it changed no slot), `apply_config` (the plugin manifests `printer_plugins`, `printer_asset_plugins` and `plugins` refused into `rejected_values`, the app keeps them itself; `filament_slot`: the slot whose preset the filament settings change, pointed at as its Edit does -- required with more than one physical slot; a preset other slots share refused unless `include_sharing_slots`, and a switch that would discard the Filament settings' unsaved changes refused; `filament` in the answer: the preset and the slots it reached; project `curr_bed_type` through the sidebar's bed-type list, as the user picks it: the plates that follow it lose their slice, the printer remembers it; a type the printer does not offer, and any change on a printer with one bed type, rejected; a value the settings' own rules change right after it is written is reported in `rejected_values` with what it is now, not as applied; `unavailable`: written keys a tab hides or greys out, with its reason; an excluded bed area (`bed_exclude_area`) whose edges cross is rejected, as the settings field rejects it), `clone_preset`, `save_preset` (the settings tab's own Save with the name given: a filament preset saved under a new name takes over the slots on the old one, `slots` in the answer), `delete_preset`, `reset_preset`, `get_preferences` / `set_preferences` (the Preferences dialog's preferences through upstream's one table of them, `Ops::preferences()` / `Ops::set_preferences` (`Operations/PreferenceOps`), which the dialog and upstream's own MCP server use: `ui_color_set` (the colour-blind colour sets), `use_12h_time_format`, `preview_dim_previous_layers` and every other row; all checked before any is written, each then doing what its control does; a key the dialog marks refused (language, login region, network plug-in, file associations, upstream's MCP switch and port) refused with its reason; `OrcaMCPPreferenceTools.cpp`), `get_valid_config_keys` (`category: per_object` names the six per-feature filaments by their real keys, `outer_wall_filament_id` ... `bottom_surface_filament_id`, each a key the config defines) |
| **Per-Object** | `get_object_config`, `set_object_config`, `reset_object_config` (each takes `volume_id` for a part or modifier; an object takes its tab's keys -- object and region settings and `extruder` --, a part region settings only, any other key refused into `rejected_values` with the reason; negative and support volumes take none; the object list's settings row follows; a setting naming a filament slot -- `extruder`, support, wipe tower, the per-feature `*_filament_id` -- takes 0 or a slot the project has, a physical one for support and the wipe tower, as the app's lists offer, here, in `set_object_layer_range` and in `apply_config`) |
| **Layer Ranges** | `get_object_layer_ranges`, `set_object_layer_range` (a range with `range_spiral_mode` on, the print's `spiral_mode` off, gets one wall, no shells, no infill, no alternate extra wall, as the range's settings page sets them: `spiral_settings_applied`, `range_spiral_settings` in `OrcaMCPLayerRanges.cpp`; `set_object_config` refuses `range_spiral_*`, which the app offers on a height range only), `delete_object_layer_range` |
| **Filaments & colour** | `get_filaments`, `add_filament_slot` (the sidebar's + button: after the last physical slot, mixed slots move up, in each plate's own filament mapping too (probe AW); `color`, `preset`; on every printer, as the + button now is; on one that maps a slot's number to its tool, check the slots still match its tools), `delete_filament_slot` (a slot's Delete, objects and paint to slot 1, or with `merge_into` its Merge with; the layer list's tool and colour changes to the slot move to `merge_into`, or without it are dropped, a pause or custom G-code stays (probe AV); `renumbered`, `objects_changed` (the objects that printed with the slot); deleting or merging a slot a mixed slot is made of needs `allow_breaking_mix` (the app warns only for a merge into that mix, probe AP); `tool_numbers_shifted` when later slots now print from the tool of the slot before them, which on a printer that maps a slot's number to its tool needs `allow_tool_shift` (the app's tool-shift question) or is refused; refused for the last physical slot, and for slot 1 or the edited preset's only slot while the Filament settings hold unsaved changes). Both: every plate loses its slice; not an undo step (as in the app) and undo does not reverse them -- an undo right after brings back the objects' old slot numbers without the slots, so a change that renumbered anything answers `undo_warning` and a `get_scene_info` next step; refused while slicing or while a UI job runs, `set_object_filament` (whole-object form clears the volumes' own slots and reports `effective_filaments`; a volume's slot beats the object's), `set_mixed_filament`, `delete_mixed_filament` (also with one physical slot left, probe AR; an error, not a success, when the app deleted nothing), `set_filament_color` (a slot's plate colour as the picker makes it, upstream #17541: `color` for one flat colour, or `colors` -- 2-7 along the strand -- with `kind` coextruded or gradient; saved for the selected printer so a switch away and back keeps it; a solid over a multi-colour slot answers `flattened: true`; `apply_config` edits the preset instead; `get_filaments` reports each slot's `colors` and `color_kind` in the same words), `get_flush_volumes`, `set_flush_volumes`, `auto_calc_flush_volumes`, `get_toolchanger_config`, `suggest_color_mix`, `get_color_palette` |
| **Painting** | `paint_object` (`selection: state` repaints every facet now in `match_filament` / `match_state`; `selection: planar`, seeded as `connected`, every face parallel to the seed's facet within `plane_distance_mm` (0-10) of its plane, or only those connected to it with `connected_only`, as the painting tools' planar fill (upstream #15787); `angle` refused outside `connected`; `mode: painted_modifier` paints a painted modifier's area on its part (`volume_id`; a `pick_facet` seed on the part taken as its own; `depth_mm` with a selection or alone), synced onto its part's current mesh first), `remap_paint` (renumbers painted filaments at once, `{"1": 2, "2": 3}`, never chained; one undo step; `facets_before` / `facets_after`; `notes` names the `set_object_filament` call for unpainted facets on a moved base filament; `mode: texture` + `texture_layer` renumbers one texture layer's mask), `get_object_paint` (`mode: texture` / without `mode`: `texture.layers` per volume, `painted_facets`, `coverage_percent`, `stale`; `mode: painted_modifier`: the object's painted modifiers, each with host, depth, coverage and settings), `clear_object_paint` (`mode: texture` clears one `texture_layer`'s mask or all eight, layers kept, a texture panel open on the object closed first (its own undo step); without `mode` only the four paint modes; `mode: painted_modifier` clears painted modifiers' areas, the volumes kept), `set_brim_ears`, `pick_facet` (`texture_layers`: the slots whose mask paints the hit facet) |
| **Texture displacement** | `get_texture_library` (the textures a layer can use, by id: built-in, imported, installed packs; `color` says which carry colours a layer can print), `get_texture_displacement` (an object's layers in slot order with every setting, `inactive_settings`, the paint of each model part, `stack_options`, `needs_bake`, `free_layers`, `stack_volume_id`, `ignored_stacks`; `volume_id` limits paint to one part), `delete_user_texture` (an imported texture only; layers using it keep their image, `still_used_by`), `get_texture_unwrap` / `set_texture_unwrap` (an unwrap layer's islands, neighbours and seams; seams -- by vertex pair, by path between plate points, by cutting a chart --, island placement, join, unjoin, average scale and vertex edits, in the UV pane's order; seam changes renumber the charts, so island edits go in a second call; one undo step named as the pane names it), `bake_texture_displacement` (turn the painted layers into geometry as the panel's Bake does: capture, plan on copies, apply on the main thread like `repair_mesh`; options stored in the stack and `stack_options` accepted back; facet counts before and after per part, mixed filament slots a colour bake adds -- not undone with it, `undo_warning` --, `budget_limited`, `unmoved_parts`; one undo step; nothing changes past the call's wait), `prepare_texture_mesh` (`remesh`, `subdivide` adaptive or uniform, `smooth`: the Pro mode tools; same threading, one undo step named as the panel names it), `set_texture_displacement` (add, edit, move or remove one layer of an object's stack: texture by id or `file_path` -- an identical library image is reused, `imported_texture.reused` --, every panel setting, projection from a view or a projection frame, `adjust_image`; one undo step, none for no change, `changed`; an open paint panel is closed right before the step; nothing prints until baked) |
| **Slicing** | `slice_all` (`status`: slicing_started, or not_started with a `reason`: `busy_slicing` — the pipeline is busy (slicing, exporting, uploading or stopping), nothing is started, call `wait_for_slice` then `slice_all` again — or already_sliced / busy_job (an arrange or an orient holds the app: poll `get_slicing_status` until `ui_job` is null) / invalid (the app refuses the plate as it stands: its validation, with its message, an object partly off the plate, a filament check, missing plugins, a broken mixed filament, or a failed last slice; `message` says which) / nothing_to_slice (nothing printable on the plates -- partly off one or too tall -- and no refusal the app gives words for, which comes first) / no_printer (the selected printer is the built-in default: none installed yet, as on a new data folder an agent's launch leaves without its wizard, or none selected; checked first, since the default's own validation names the wrong fix; `next_steps` get_presets or select_preset, and `export_gcode` refuses the same way; `OrcaMCP::no_printer_message`) / unknown), `cancel_slice` (the Cancel on the app's slicing notification, which runs the same `Plater::cancel_slicing`: stops the slice, ends a Slice All run -- between two plates too -- and records the cancel; `cancelled: false` when nothing sliced; an export or upload refused; answered once the app took the cancel in, with `slice_run` (outcome `cancelled`) and `restored_selected_plate`; no undo step; probe AY), `wait_for_slice` (bridge-only: polls `get_slicing_status` until the run is over, capped 15 s below `ORCAMCP_TIMEOUT`, or a quarter below it under 60 s; `outcome` done / ended_early / cancelled / incomplete / not_slicing / timed_out / app_gone), `get_slicing_status` (`busy` / `busy_reason`: the one busy test slice_all and wait_for_slice share; `ui_job`: `arranging` / `orienting` (a tool's job past its wait), `other` (the GUI's), or null, kept apart from `busy`; per-plate `percent` (each plate entry has `plate_index`, `index` kept), `stage` text, and `slice_run.outcome` for the last `slice_all` run: running / done / ended_early / cancelled (`cancelled_at_plate`, `cancelled_by`) / incomplete, with `skipped` empty plates, which never keep a run from `done`; `state` follows that run; per-plate `gcode_check`: the check the slice ran on its own G-code, `{ok: true}` or `problems` codes and a `message`; `above_printable_height` adds `highest_layer_z_mm`, `printable_height_mm` and a `hint`; `last_export`: the plain G-code export `export_gcode` started last, `writing` / `written` / `failed` with `error` / `cancelled` / `dropped`), `export_gcode` (a `.gcode` path: the selected plate, sliced, written in the background, which the call waits for on the HTTP thread as the UI-job tools wait (`wait_for_gcode_export`: `tool_wait_cap`, released by a quit; the plater tells a `GcodeExportOutcome` how the export ended when it takes the completion in), answering success with `bytes`, or error with the app's words; past the cap `export_started`, `finished: false`, next_steps wait_for_slice, and the call stops waiting: a later failure shows the app's dialog and `last_export` records it; probe BM; a `.gcode.3mf` path: the plate sliced file, of the selected plate or with `all_plates` of every plate with a printable object, written at once through the app's Export plate sliced file, `plates` in the answer, the project not renamed; refused when a plate's `gcode_check` failed or it has no slice result, as the GUI's Export items are off; probe AZ), `get_print_estimate` (`time_by_feature`: seconds per feature, walls split, travel, tool changes, other and unattributed, summing to the total; `printed_layers` = the G-code's layer count, from the layers its moves change to (a height whose tool ordering prints nothing is left out, as the file's total since upstream 2be8e9e955, so it can be below `object_layers`); `object_layers` / `support_layers` split; `layer_count` deprecated, now the printed count too), `add_layer_gcode` / `delete_layer_gcode` (a pause, filament change, custom or template G-code at a sliced layer, as the Preview's layer slider adds and deletes it, by its rules: nothing on a by-object plate, a filament change only where the slicer takes one (`CustomGCode::tool_changes_off`: several filaments, the plate's objects printing with one as its Print counts them; not vase mode -- upstream #17054 prints a vase plate's changes) and to a slot the project has; custom text and a change's filament edited in place (`replaced`), other kinds deleted first; `layer` 1-based or `z`; the checks that need no layer first, then the plate made current and pending settings applied (`plate_made_current` in every answer after that, with `slice_invalidated`), its layers read only from a slice of them as they are now (`plate_layer_zs`: each object's slicing and support step stamps, `SliceLayersStamp`); the plate loses its slice (`next_steps` slice_all) and its layers stay known until the next slice; written to `Model::plates_custom_gcodes`, then what the slider's change runs (`Plater::on_layer_gcodes_changed`, probe BB); not an undo step, as the slider's are not) |
| **Visualization** | `render_plate_view` (named cameras `iso/top/front/back/left/right/low`, fit to plate or object, default 3-view contact sheet, plate outline + 10 mm grid + origin + object labels + hatched excluded areas and collision volumes (a height-limited one drawn at its height; in a layer plan dashed when not at that layer), `objects_in_frame` / `uniform_image` metadata, `layer_view: first_layer` plan with brim, supports and rafts, and `layer_view: {layer}` / `{z}` for any sliced layer from the G-code, filtered by `features` / `filaments`, `color_by` feature or filament, with its height, filaments, extruded areas and per-object `objects_at_height` (object and support layer, overhang coverage); coordinates are bed mm; drawn from the 3D view whatever tab shows; images in the system temp directory; a view is strict (an undeclared key, an unknown `fit` form refused with -32602); close-ups: `fit` also takes `{box}` and `{point, radius_mm}` (bed mm, or `frame: plate_local`), `camera_mode: exact` keeps the eye (`fov_deg`, or `projection: orthographic` with `ortho_height_mm`), and every `camera` answers `camera_mode`, `projection`, `fov_deg`, `mm_per_pixel` (about 0.040 at 512 px for a 6 mm radius point), `moved` / `requested_position` (fit mode backs the eye off until the near plane is 100 mm out, so `moved` is usually true), `near_mm` and `plate_index`; a returned `camera` is replayed as a view at its resolution, on its own plate only; `light`: one raking directional light (`from: left|right|top|bottom|front` + `elevation_deg`, relative to each view's camera, or `{azimuth_deg, elevation_deg}` / `{direction}` in bed axes; the answer gives the bed-axes light and `applied`, false when the optional `mcp_render` shader fell back to `thumbnail`: `shader_fallback`, true on every entry then); `paint` (`support`, `seam`, `fuzzy_skin`, `color`, `texture`, `painted_modifier`: each painted modifier's area on its part in a colour of its own, the legend naming its settings) tints the painted facets over grey with a `tint_legend` (facets and mm2, equal to `get_object_paint`), `texture_layers` picks mask slots, `color_by: filament` draws filament colours with `color_source`; `section` (`"app"`, `{normal, point}`, `{normal, ratio}` or `{plane, at_mm}`: the normal's side is cut away in the shader, cut faces from the unioned parts less negative volumes, dark grey, `section_area_mm2`; the same arithmetic as the 3D view's section view, `GLCanvas3D::section_view_plane`, item CC); `texture_preview` draws each painted textured object as its bake would make it, without the triangle budget, in memory only (no undo step, no dirty flag), cached by content key (4 objects, 2 M triangles, dropped on a project reset), a part over 1 M triangles `too_large`, a slow object `timed_out` and drawn unbaked, one a `fit` leaves out or the wait never reached `not_reached`, refused with `section`, texture `paint` or `layer_view`; `color_by: relief` (signed distance from the pre-texture surface in bed mm, scale the 99th percentile; reference the preview's unbaked mesh or the mesh this session's `bake_texture_displacement` displaced, kept 8 parts / 256 MB), `detail` (angle between neighbouring facets, any mesh) and `triangle_size` (longest edge, log scale, with per-2 mm-slab medians), each with `relief_range_mm` / `detail_range_deg`; a view's `compare_with` names a picture this process saved (last 64, canonical path, size and time checked, layer plans refused) and draws before | now | difference with `changed_fraction` and `changed_box`), `get_preview_base64`, `set_gcode_view_type`, `show_view` (what the user sees, on the user's request: the tab, through the tab bar's `MainFrame::select_tab` with the plater's view event run inside the call (`process_queued_events`: never `wxEvtHandler::ProcessPendingEvents` on its own, which on an empty queue left the queue's lock held and deadlocked the next slice), and the View menu's camera (`default`, `iso`, `top`, `bottom`, `front`, `back`, `left`, `right`), `zoom_to` plate / bed / objects, or `object_id` selected and zoomed to (Prepare only); the camera only in Prepare and Preview; `preview` slices an unsliced selected plate as the tab does (`slice_started`, recorded as a slice of that plate; `next_steps` wait_for_slice) and closes an open toolbar tool (`closed_toolbar_tool`); answers `user_view` {tab, camera {view, projection, target, zoom}, plate_index}, the one description of the window a later screenshot or pointing tool reuses (`OrcaMCPViewTools.cpp`); with no arguments it only reports; no undo step) |
| **Printers** | `get_printers` (`is_online` is not a live check; `current_print_host.last_status_age_s` is), `select_printer`, `add_physical_printer` (incl. optional Obico URL/token for Flashforge), `discover_printers`, `send_to_printer` (refused when a plate it would send failed its `gcode_check`; `file_name` may name a folder, "Models/PETG/Cube.gcode", on a host that uploads into folders, refused on any other (`OrcaMCPUploadPath.cpp`, item CO); the material station defaults off under manual filament change; a Flashforge's `leveling_before_print`, `flow_calibration`, `time_lapse`: the agent's call, and left out, leveling and flow calibration run from 4 h estimated on a Creator 5 / 5 Pro only (the printer's `pid`; other models `not_offered_by_model`, an explicit true still sent); `print_options` says what was sent and why, all three off with `start_print: false` (`upload_only`); `printGcode` carries `timeLapseVideo` only when asked, unconfirmed on a stored file; an explicit true refused where it would be ignored -- `direct: false`, `start_print: false`, another host, no local-API credentials -- and so are `use_material_station: true` and a `material_mappings` list, except with `start_print: false`), `get_printer_status` (`last_print_started_here`: the last print this OrcaMCP instance started there, its options and the slots it fed from (`fed_from`), recorded only once the printer accepted a start, also in the unreachable error; `printer.controls`: what `printer_control`'s set_* actions change, as the printer reports it; `printer.raw` is the Device page's allowlist of the printer's own fields, never its cloud register codes or a field a later firmware adds; `printer.telemetry_valid` false, with each culprit in `implausible_telemetry`, when a job or control number is no reading (firmware 1.9.9's first half second of a print, states `downloading` and `unzipping`: fans in the millions, or every integer in range and only the floats integer bits; `FlashforgeApi::PrinterStatus::implausible_telemetry`): progress, times and `controls`' numbers null, `raw` as sent, `next_steps` to read again, and the set_* actions and the Device page's settings buttons refused until one reads right; a failure names host:port and the next step, with the last known material station as `cached`), `printer_control` (job, light and temperatures, and the Device page's controls: `set_filtration`, `set_fans` 0-100 %, `set_print_speed` 50/100/125/166 % while a job runs, `set_z_offset` ±1 mm in 0.025 mm steps (the steps are MCP's rule only: the page nudges from any offset); every action built by the page's own `build_console_operation` with its limits; a status lacking a field a command sends back refused rather than sent as 0; a `set_*` action reads the printer's status first and sends the fields it does not change as reported, answering `sent` and `before`; an argument of another action refused), `list_printer_files`, `print_printer_file` (the same options, gated on the file's `printingTime`), `match_project_to_printer` (falls back to the printer's last status, applied only with `allow_cached: true`; a loaded station slot the project lacks is `in_project: false`, and `next_steps` names `add_filament_slot` where the printer takes more slots) |
| **Adaptive** | `apply_adaptive_layer_height`, `clear_adaptive_layer_height` |
| **History** | `undo`, `redo` (refused while an arrange, orient or other UI job runs: the app's own undo does nothing then, `Plater::priv::undo_redo_blocked_by_job`) |
| **Info** | `get_server_info` (every tool's name by category; `section: tool_summaries` gives each tool's one-line summary, `section` fetches the rest of the docs; `server.instance`: which instance answers, as in its registry entry), `quit_app` (closes the app with no dialog; discards unsaved changes and closes an open dialog unanswered unless `discard_changes=false`; refuses while a system file chooser or alert is open), `start_orca` (bridge-only: launches only the installed app or `ORCAMCP_APP_PATH`, never a build in a source folder; launches nothing when the session's instance runs, or exactly one runs and none is chosen (`already_running`), nor when several run and none is chosen (`several_running`, with the list); `new_instance: true` always launches another, and takes the new instance that carries the launch's token (`ORCAMCP_LAUNCH_ID`), whatever wrapper `ORCAMCP_APP_PATH` is; a launch that exits with a failure first is reported at once; the answer names the instance: pid, port, program, data folder, open project), `list_instances` (bridge-only: every running instance with its pid, port, version, program, data folder, open project (name, path, unsaved), `state` live / busy, `selected`, `shares_data_dir_with`; an OrcaMCP older than 2.5.0.6 as `legacy`; `using`, `stale_entries_ignored`), `select_instance` (bridge-only: by exactly one of `pid`, `port`, `project` (name, any case, or full path); `previous`, `tool_list_changed`) (see "Several instances at once") |

### Tool list: one source for every tool's text

Every tool's name, category, summary, description and schema lives in its registration in
`src/slic3r/GUI/OrcaMCP/`: `register_tool({...})`, or `register_bridge_tool({...})` for a tool the
bridge answers itself (`start_orca`, `wait_for_slice`, `list_instances`, `select_instance`). Nothing else holds tool text; everything agents see is
generated from that registry:

| Where agents see it | Generated by |
|---------------------|--------------|
| `tools/list` while the app runs | `OrcaMCPServer::handle_tools_list` (bridge-only tools left out) |
| `get_server_info`'s catalogue: every tool's name by category in the default response, each one's summary in its `tool_summaries` section | `OrcaMCPServerInfo.cpp`, on every call |
| The bridge's list while the app is down, and its own tools' text either way | `scripts/orcamcp_tools.json`, the golden file |
| `initialize`'s `instructions` (the bridge always answers `initialize` itself, from the golden file's `instructions`; the app's copy is for direct HTTP clients) | `OrcaMCP::server_instructions()`, `OrcaMCPServerInfo.cpp` (see "Server instructions and next steps") |
| `initialize`'s `protocolVersion`: the client's when OrcaMCP speaks it, else the newest it speaks (the bridge's from the golden file's `protocol_versions`) | `OrcaMCP::supported_protocol_versions()`, `OrcaMCPProtocolVersions.cpp` |

Regenerate the golden file with the command in "Adding New Tools", step 4, below.

**`get_server_info`'s default response has a 6 KB cap**, and it holds as tools are added because the
default lists tool names only, by category: about 19 bytes a tool (2,988 bytes at 85 tools, on
2026-09-28; with every summary in it, it was 6,011 and full). The one-line summaries are the
`tool_summaries` section (4,914 bytes then), fetched by name, sized in the section index and part of
`section: all`. A new tool needs nothing more than its registration. When the default nears the cap,
move content into a section; never raise the cap.

The schema is also what a call is held to. Before the handler runs, `tools/call` refuses with
JSON-RPC **-32602** (`OrcaMCP::tool_arguments_error`, `OrcaMCPToolArguments.cpp`, against the schema
as `tools/list` publishes it):

- an argument the schema does not declare (every top-level schema says `additionalProperties: false`;
  `tools/list` adds it where a registration leaves it out), and a key of a nested object whose own
  schema says `additionalProperties: false` (`set_object_config`'s items, `set_object_layer_range`'s
  settings, `transform_objects`' entries and their `position`/`rotation`/`scale`,
  `apply_config.settings[]`, `set_brim_ears.points[]`, `printer_control.nozzles[]`, both
  `material_mappings[]`, `paint_object`'s `box`/`sphere`, `pick_facet.ray`);
- a required argument, or a nested object's required key, left out;
- `arguments` that is not an object (absent and `null` both mean no arguments).

The message names the tool, what is wrong, and what the object takes:
`scale_object has no argument "scale". Its arguments: object_id, include_preview, preview_resolution, preview_views, uniform, x, y, z.`,
`set_object_config: settings[0] has no key "unit". Its keys: key, value.` No type, range or enum is
checked; that stays the handler's job, and a nested value is looked into only when it is what its
schema describes (a settings list sent as its JSON text passes as it is). So a handler may read a
required argument directly, and every argument it reads must be declared: any other is refused
before the handler sees it. The bridge holds its own two tools to their schemas in the golden file
the same way, with the same words (`argument_error`, top level only: neither takes a nested object).

**A value a tool would act on as something else is refused, not reinterpreted.** Past the schema,
a handler that cannot do what a value asks answers with its own error (`{"status": "error",
"message"}` naming what to send instead), before it changes anything or takes an undo step:
`rotate_object relative: false`, one bound of `delete_object_layer_range`, an empty or malformed
`reset_object_config keys`, `clone_object count < 1`, an unknown `cut_object keep` or
`get_valid_config_keys category`, `scale_object uniform` without `x`, and `printer_control
set_temperature` with nothing to set, or any argument of another action
(`tests/slic3rutils/test_mcp_argument_values.cpp`, `test_mcp_printer_control.cpp`,
`[McpArgumentValues]`); and a `flatten_object` the orient job would not scope to the object
(`flatten_refusal`, `flatten_selection_refusal`; `tests/slic3rutils/test_transform_frames.cpp`,
`[orcamcp][transform_frames]`). A call that asks for no change stays a success with `changed: false`
or a zero count: a transform with no axes, `apply_config` / `set_object_config` with no settings, the
adaptive tools with no `object_ids`. An empty list that would be read as something else is refused
instead: `reset_object_config`'s `keys: []` (which meant every override) and `set_temperature`'s
`nozzles: []` (a command with nothing in it).

**Anything a tool returns in the shape a request takes must be accepted back**: an agent edits a
list by sending back the one a response gave it. So a strict nested object declares, as accepted and
ignored, the extra fields its response twin carries: `set_brim_ears.points[]` takes `z` (the
`brim_ears` of `set_brim_ears` and `get_object_paint`), both `material_mappings[]` take
`color_delta_e` (what a send reports). Adding `additionalProperties: false` to a nested object, or a
field to a response in a request's shape, means checking the other side, with a test that feeds the
response entry back through `tool_arguments_error` ("What a tool returns, sent back" in
`test_mcp_tool_arguments.cpp`).

What the tests enforce, with no app running:

- `tests/slic3rutils/test_mcp_tool_list.cpp` (`[orcamcp][tools]`, run by CI's unit-test jobs on
  every platform):
  - a registration without a category does not compile, and a duplicate name or an app tool
    without a handler throws;
  - `tools/call` refuses a bridge-only or unknown tool with JSON-RPC error -32602;
  - `tests/slic3rutils/test_mcp_tool_arguments.cpp` (`[McpToolArguments][orcamcp][tools]`): every
    app tool refuses an argument it does not take, and each required argument left out, with -32602
    naming it, before its handler runs; the nested cases above; arguments that are not an object;
    every required name is a declared property; each response entry in a request's shape is taken
    back; the walk's depth is the schema's, not the value's;
  - every summary is one line of at most 40 characters;
  - the golden file equals the registry: any name, category, summary, description or schema
    that differs fails, naming the tool and the field;
  - `get_server_info`'s default response names every tool by category, bridge-only ones included,
    names only, reports `SoftFever_VERSION`, stays under 6 KB, and its section index matches the
    sections; its `tool_summaries` section gives every tool's summary under its category;
  - every tool name `get_server_info` mentions, in structured fields or prose, is a real tool
    (`tests/slic3rutils/mcp_tool_references.hpp`, reusable for other text), and so is every one a
    tool's own summary, description and schema text names (a schema's enum values, and the few
    response fields and status words descriptions name, are not tool references);
  - `initialize` answers the server instructions, which fit in 2048 ASCII characters (and under
    1,600, to leave room), name only real tools, and name the tools agents missed without them; the
    golden file's copy matches.
- `scripts/tests/` (`python3 -m unittest discover -s scripts/tests -t scripts`, run by the fork's
  `Python tests` workflow on pushes to `mcp`): the bridge's offline and online lists are identical
  in names, descriptions and order; no bridge tool's text appears in the bridge; every
  bridge tool has a Python handler and every handler a tool; a missing or malformed file never
  stops the bridge, which then offers a fallback `start_orca` whose description names the file;
  `start_orca` and `wait_for_slice` refuse an argument their schema in the file does not declare,
  in the app's words, and no bridge tool takes a nested object; the Windows path rewrite forwards
  arguments that are not an object untouched, for the app to refuse (`test_bridge_arguments.py`);
  `initialize` answers the file's instructions, app or no app, and still answers without them for a
  file that has none (`test_bridge_instructions.py`). No Python test contacts or launches an app, nor
  depends on the shell's environment: each loads the bridge through `bridge_test_support.load_bridge()`,
  which gives it none of the shell's `ORCAMCP_*` settings (a test that needs one passes it:
  `load_bridge(ORCAMCP_PORT="13625")`; `test_bridge_environment.py`), an empty instance registry, a
  default address nothing listens on, and a launch that raises (on 2026-09-28 a test of
  `start_orca` launched the user's installed app); the fake instances are the tests' own servers. The
  one comparison with a running app, `test_tools_schema.py`'s, is opt-in: it runs only with
  `ORCAMCP_LIVE_SCHEMA_TEST_PORT` set to the port of a build started for it, and asks that port alone.
- `tests/slic3rutils/test_mcp_scene_description.cpp` (`[McpSceneDescription]`): every object
  description carries `object_id` (and `internal_id`, never `id`), every plate `plate_index` and
  `is_current`; and `docs/tools/reference.md`'s `get_scene_info` example (after its
  `<!-- get_scene_info example` marker) has exactly the keys the response's builders write, at the top
  level, per plate, per object and in `prime_tower`. Change the response and the example with it.
  CI's test jobs check out `docs/tools` for it; a reference-only change does not start CI, so run
  `[McpSceneDescription]` locally.
- CI: Build all also runs on a change to `scripts/orcamcp_tools.json` alone, since only its C++
  tests can compare the file with the registry.

Adding a bridge-only tool: a `register_bridge_tool({...})` in `OrcaMCPServer::register_bridge_tools()`
(same fields as any tool, no handler), its Python handler in `BRIDGE_HANDLERS` in
`scripts/orcamcp-bridge.py`, then regenerate the golden file.

### Server instructions and next steps

Claude Code loads MCP tool schemas lazily: an agent sees only the tool **names** until it picks one,
and a tool's description only after it chose that tool. The one text it sees before loading anything
is the server's `instructions`, from `initialize`. In the 2026-09-26 session every tool an agent
loaded was picked by exact name, and the ones nothing named (`get_mesh_health`,
`get_object_components`, `paint_object`, `wait_for_slice`) were missed until the user pushed back.

- **Where they live.** `OrcaMCP::server_instructions()` (`OrcaMCPServerInfo.cpp`) is the one copy:
  `OrcaMCPServer::handle_initialize` answers it, and `tools_manifest()` writes it into the golden
  file's `instructions`, which the bridge's `initialize` answers. The bridge answers `initialize`
  itself even while the app runs, so what a client shows is always the golden file's copy; the
  `[orcamcp][tools]` golden-file test keeps the two equal.
- **The limit is 2048 characters; the text stays under 1,600.** Claude Code cuts a server's
  instructions at 2048 characters ("... [truncated]", measured on another server's on 2026-09-28), so
  they are ASCII (characters = bytes) and most important first. They are 1,301 (2026-09-29), shortened
  on the user's word so later tools fit: `get_server_info` first, `get_scene_info`, one line per job
  naming only its key tools, `next_steps`, and the footguns (`send_to_printer` starts the print,
  `save_project` without a path overwrites, `new_project` and `load_project` discard). A tool whose name
  says its job needs no line: in an A/B test on 2026-09-29 (36 fresh `claude -p` agents, six tasks needing
  tools the text does not name, texts naming 0, 7 or 10 more tools) every text found every tool, by name
  from the deferred list, at the same cost. Name a tool here only when its name hides its job, or for a
  footgun. Tests hold them to
  2048 (the hard cut) and 1,600 (raise only deliberately: a line that needs more room means another goes,
  or moves to `get_server_info`), and check every snake_case name in them.
- **Next steps.** A response whose result implies a follow-up carries `next_steps`:
  `[{"tool", "arguments" (left out when none), "why"}]`, built by `add_next_steps` from the builders in
  `OrcaMCPNextSteps.cpp`, never by hand in a handler. At most one step per tool (`arguments` names the
  first object, `why` all of them). `tests/slic3rutils/test_mcp_next_steps.cpp` (`[McpNextSteps]`)
  checks every builder's steps name real tools with `arguments` that pass `tool_arguments_error`
  against the tool's schema. Which responses carry which steps: `docs/tools/reference.md`, "Next
  Steps". A new step goes in a builder there, with its case in that test.

---

## Documentation Index

For detailed documentation beyond this quick reference, see the `docs/` folder:

| Document | Description |
|----------|-------------|
| [Architecture Overview](docs/architecture/overview.md) | System design with detailed diagrams |
| [Threading Model](docs/architecture/threading-model.md) | GUI thread requirements and patterns |
| [Transport Layer](docs/architecture/transport-layer.md) | HTTP + stdio bridge design |
| [ADRs](docs/adr/) | Architecture Decision Records |
| [Tools Reference](docs/tools/reference.md) | Every tool, with parameters and examples |
| [Workflows](docs/tools/workflows.md) | Common multi-tool patterns |
| [Adding Tools](docs/contributing/adding-tools.md) | How to add new MCP tools |
| [Code Style](docs/contributing/code-style.md) | C++ and Python conventions |
| [Building](docs/setup/building.md) | Cross-platform build guide |
| [Configuration](docs/setup/configuration.md) | Claude Code and environment setup |
| [Troubleshooting](docs/setup/troubleshooting.md) | Common issues and solutions |

---

## Quick Start

### Test the MCP Server

```bash
# Check server info
curl -s http://localhost:13618/mcp | jq .

# List available tools
curl -s -X POST http://localhost:13618/mcp \
  -H "Content-Type: application/json" \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}}' | jq .

# Get scene info
curl -s -X POST http://localhost:13618/mcp \
  -H "Content-Type: application/json" \
  -d '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"get_scene_info","arguments":{}}}' | jq .
```

### Claude Code Configuration

The project includes `.mcp.json` for automatic configuration:

```json
{
  "mcpServers": {
    "orca-slicer": {
      "command": "python3",
      "args": ["./scripts/orcamcp-bridge.py"]
    }
  }
}
```

---

## Build Commands

```bash
# Build everything (first time)
./build_release_macos.sh

# Build only slicer (after deps built)
./build_release_macos.sh -s

# Copy to Applications
cp -R build/arm64/src/Release/OrcaSlicer.app /Applications/
```

---

## Release Workflow

**CRITICAL: Always use `release.yml`, never `build_all.yml` for releases!**

### The One Rule

**To release: push a `v*` tag whose value exactly matches `SoftFever_VERSION` in `version.inc`.**

That's it. Do not click "Run workflow" on `build_all.yml`, `build_orca.yml`, or any sub-workflow. Tag-push triggers `release.yml` automatically, which calls the build pipeline and publishes a GitHub Release.

### Why version.inc and the tag MUST match

`release.yml` downloads artifacts by exact name (see `release.yml:91-107`):

- `OrcaMCP_Mac_universal_V<version>`
- `OrcaMCP_Linux_ubuntu_2404_V<version>`
- `OrcaMCP_Windows_V<version>`

The `<version>` portion is `tag` minus the `v` prefix. The build job names those artifacts by reading `SoftFever_VERSION` from `version.inc` (see `build_orca.yml:52`). If `version.inc` ≠ tag, the download step silently misses, and the release job fails after a ~1-hour build. This is what caused the failed `v2.3.2.14` and `v2.3.2.13` runs.

### Workflow Architecture

```
release.yml  (tag push v*, or manual)
  ├─ build_check_cache.yml × 4 (macOS arm64, macOS x86_64, Linux, Windows)
  │    └─ build_deps.yml         (only if deps cache miss)
  │         └─ build_orca.yml    (the actual app build, names artifacts from version.inc)
  ├─ build_orca.yml              (macOS Universal: combines arm64 + x86_64)
  └─ create_release job          (downloads named artifacts, publishes Release)

build_all.yml  (CI on push/PR/cron — NEVER for releases)
  └─ same build_check_cache.yml chain, but no Release publish
```

Active workflows you should never invoke for a release:
- `build_all.yml` — CI nightly + per-push builds
- `build_orca.yml`, `build_check_cache.yml`, `build_deps.yml` — `workflow_call` only, not direct dispatch

### Creating a New Release

1. **Bump version** in `version.inc`:
   ```bash
   # Edit version.inc and change SoftFever_VERSION
   # e.g., "2.3.2.10" -> "2.3.2.11"
   ```

2. **Commit and push** the version bump:
   ```bash
   git add version.inc
   git commit -m "Bump version to 2.3.2.11"
   git push origin mcp
   ```

3. **Create and push a tag** — value MUST match `SoftFever_VERSION` exactly, prefixed with `v`:
   ```bash
   git tag v2.3.2.11   # ← must match version.inc
   git push origin v2.3.2.11
   ```
   This automatically triggers `release.yml` which builds AND creates a GitHub Release.

### Alternative: Manual Release Trigger

```bash
gh workflow run release.yml -R okets/OrcaMCP -f tag=v2.3.2.11 -f draft=true
```

### Workflow Differences

| Workflow | Trigger | Creates Release? | Use Case |
|----------|---------|------------------|----------|
| `build_all.yml` | Push to main, PR, schedule, manual | No (artifacts only) | CI/testing |
| `release.yml` | Tag push `v*`, manual | Yes (with assets) | **Production releases** |

### Recovery: Replace Release Assets

If you ran `build_all.yml` instead of `release.yml`, you can recover by downloading artifacts and updating the release:

```bash
# 1. Download artifacts from the build run
gh run download <RUN_ID> -R okets/OrcaMCP

# 2. Delete old release assets
gh release delete-asset v2.3.2.10 OrcaMCP-v2.3.2.10-windows-x64-installer.exe -R okets/OrcaMCP

# 3. Upload new assets
gh release upload v2.3.2.10 ./path/to/new/artifact.exe -R okets/OrcaMCP
```

---

## Key Files Reference

| File | Purpose |
|------|---------|
| `src/slic3r/GUI/OrcaMCP/OrcaMCPServer.hpp` | MCP server class definition |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPServer.cpp` | Most tool implementations; filament and printer tools live in OrcaMCPFilamentTools.cpp / OrcaMCPPrinterTools.cpp |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPServerInfo.cpp` | `get_server_info`: the catalogue generated from the registry, and the documentation sections |
| `scripts/orcamcp_tools.json` | Golden tool list, generated from the registry; the bridge serves it offline (see "Tool list") |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPlateUtils.cpp` | Plate rendering (`render_plate_view`), turntable previews. Draws into its own framebuffer. |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderMath.cpp` | Pure render math: pixel projection, palette, camera presets and fit (`frame_camera`), plate-view filter and blank-image hint, grid (unit-tested in `tests/slic3rutils/test_render_math.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPImageFiles.cpp` | Where render and preview images are written (the system temp directory), which files are ours, and what `get_preview_base64` may read (unit-tested in `tests/slic3rutils/test_mcp_image_files.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderOverlay.cpp` | 2D overlays on finished renders: outline, grid, origin, labels, excluded areas |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderRequest.cpp` | `render_plate_view`'s request read first, apart from the app: `read_render_request` (views, fits, camera forms, `light`, `section`, `paint`, `color_by`, `texture_preview`, `compare_with`; every refusal is thrown before anything is drawn) and `ShaderSettings` (unit-tested in `tests/slic3rutils/test_render_request.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderSchema.cpp` | `render_plate_view`'s schema and description, built from the parts (`overlays_schema`, `fit_schema`, `view_schema`, `views_schema`, `layer_view_schema`); views are strict (`test_mcp_tool_arguments.cpp` holds the sent-back case) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderLight.cpp` | The raking light: camera-relative `from` and bed-axes forms, the light each view used (`light_json`), shader settings worked out per camera from the render's emission so a lit face draws near 0.9 and a shadowed one near 0.28 (unit-tested in `tests/slic3rutils/test_render_light.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderPaint.cpp` | Paint in renders: tints, the painted facets of each part (`compute_paint_facets`), `tint_legend_json`, filament colours and `color_source` (unit-tested in `tests/slic3rutils/test_render_paint.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderSection.cpp` | `section`: reading the plane, the shader's clipping plane, the cut faces (parts sliced at the plane, unioned, negative volumes subtracted) and their report (unit-tested in `tests/slic3rutils/test_render_section.cpp`, `[RenderSection]`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPTexturePreview.cpp` | `texture_preview`: the preview's input (`preview_input`, as the texture panel previews), the content-key cache (`PreviewCache`, `texture_preview_cache()`), the report; the capture and draw are in `OrcaMCPPlateUtils.cpp` (unit-tested in `tests/slic3rutils/test_texture_preview.cpp`, `[TexturePreview]`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRelief.cpp` | `color_by` relief, detail and triangle_size: distances in bed mm, the facet angles and edge lengths, scales, legends, slabs, and `BakeReferences`, the meshes this session's bakes displaced (dropped with the previews) (unit-tested in `tests/slic3rutils/test_relief.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRenderCompare.cpp` | `compare_with`: the records of the last 64 saved pictures (`RenderRecords`) and their refusals, the difference picture and `comparison` (unit-tested in `tests/slic3rutils/test_render_compare.cpp`) |
| `resources/shaders/{110,140}/mcp_render.{vs,fs}` | The render's shader: `thumbnail` plus a clipping plane, a single raking light and a switch for the second light (item CB; `tests/slic3rutils/test_render_shader_files.cpp` holds the defaults to the GLSL) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPFirstLayerPlan.cpp` | Top-down first-layer plan from the sliced `Print` (what prints at the lowest height: bodies or rafts, brim, support, wipe tower) with footprint fallback; `paint_plan`, the canvas every top-down plan draws on |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPGcodeCheck.cpp` | The check a slice runs on its own G-code, read as the GUI's Print/Export buttons read it (`PartPlate::is_slice_result_ready_for_print`): `gcode_check_problems` decodes `gcode_check_result.error_code`, `toolpath_outside` and the bed-surface conflict into named problems; `get_slicing_status`'s `gcode_check` and the refusals of `export_gcode` and `send_to_printer` come from it (unit-tested in `tests/slic3rutils/test_gcode_check.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPLayerPlan.cpp` | The sliced layer plan (`layer_view: {layer}` / `{z}`): layers of the G-code result (`gcode_layers`, by binary search on `layer_id`), height resolution, feature and filament filters, extruded areas, the object and support layers at a height and their overhang, legend and drawing (unit-tested in `tests/slic3rutils/test_layer_plan.cpp`, on synthetic moves and a real slice) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPInstanceBox.cpp` | Cached exact box of one instance (`instance_box`), which every per-plate description reads: `ModelObject::instance_bounding_box` walks every vertex on every call |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPresetConfigUtils.cpp` | Preset/config management |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPExtrusionFeatures.hpp` | The one table grouping extrusion roles into the features MCP tools report (`perimeters`, `infill`, `support`, `support_interface`, `brim`, `skirt`, `prime_tower`, `other`), plus the wall split; shared by `get_print_estimate`'s `time_by_feature` and the layer plan |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPModelLoad.cpp` | `load_model`'s decisions: what a file does to the scene (`load_file_kind`, `load_refusal`), the 3MF load type (`choose_3mf_load`, called by `Plater`'s `determine_load_type`) and the `loaded_objects` report, whose objects are `model_object_summary_json` (`OrcaMCPCommon.cpp`), shared with `get_scene_info` (unit-tested in `tests/slic3rutils/test_mcp_model_load.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPFilamentSlots.cpp` | The filament slots' decisions apart from the app: `add_filament_slot` / `delete_filament_slot`'s refusals, the slots an add or a delete renumbers, the objects whose filaments changed, and which slot's preset `apply_config`'s filament settings edit (`slot_edit_refusal`, `slot_needed_refusal`); the tools run the sidebar's own code in `OrcaMCPFilamentTools.cpp` (unit-tested in `tests/slic3rutils/test_filament_slots.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPresetInstall.cpp` | Printers and filaments not installed, and installing them, apart from the app: the catalogs a bundle offers, the vendors shipped and not installed, a shipped vendor's printers read as the Setup Wizard reads them (any thread), the install plan and its refusals, `get_presets {installed: false}`'s answer (unit-tested in `tests/slic3rutils/test_preset_install.cpp`, on a data and a resources folder of the test's own with a synthetic vendor, through the real `apply_vendor_config`); the install itself is `OrcaMCPPresetConfigUtils::InstallPresets` |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPrintOptions.cpp` | How `send_to_printer` and `print_printer_file` decide a Flashforge's leveling, flow calibration and time-lapse apart from the printer: the parameters read, what a send would drop refused (`ignored_arguments_refusal`: an explicit print option or material-station argument), the print-time gate on a Creator 5 / 5 Pro (`choose_print_options`, `GateFacts`) and the `print_options` report; the options travel as `FlashforgeApi::PrintOptions`, and the last accepted start is `FlashforgeLocalApi::print_start_log` (unit-tested in `tests/slic3rutils/test_mcp_print_options.cpp`, `test_flashforge_api.cpp`, and against a fake printer on 127.0.0.1:8898 in `test_flashforge_local_api.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPrinterControl.cpp` | `printer_control`'s decisions apart from the printer: every action as the Device page's own command params (`printer_control_request`: its refusals, an argument of another action among them) and the controls a status names (`printer_controls_json`); the command itself is built and sent by the page's `build_console_operation` and `run_console_operation` (`FlashforgeConsoleHandler.cpp`, which hold the limits) (unit-tested, to the exact `/control` body, in `tests/slic3rutils/test_mcp_printer_control.cpp`) |
| `src/slic3r/Utils/FlashforgeJobProgress.cpp` | A Flashforge's `printProgress` is file bytes and its `printLayer` runs ahead: the slice table a print sent from the app carries (each layer's first byte and the slicer's time before it, from the processor's `lines_ends` and move times) and how a status is read by it (`apply`: layer, `work_done`, `remaining_s`, `progress_source: "slice"`); built in `Plater::send_gcode_upload` and the printer agent, recorded with the print start, applied in `Flashforge::fetch_status` (unit-tested in `tests/slic3rutils/test_flashforge_job_progress.cpp`, and end to end against the fake printer in `test_flashforge_local_api.cpp`) |
| `src/slic3r/Utils/ObicoAgentHandoff.cpp` | Hands a started print's slice table to the flashforge-obico agent (its `POST /api/slice-table`), found at its cameras' address in Obico's webcam list, read over Obico's websocket with the preset's printer token; every step bounded (unit-tested in `tests/slic3rutils/test_obico_agent_handoff.cpp`) |
| `src/slic3r/Utils/ObicoLink.cpp` | Flashforge preset's Obico link: page link object and token-free MCP status (spec `docs/superpowers/specs/2026-09-15-obico-camera-source-design.md`) |
| `src/slic3r/GUI/HttpServer.hpp` | HTTP server with JSON responses; listens on 127.0.0.1 only |
| `src/slic3r/GUI/HttpServer.cpp` | POST body reading, ResponseJson, the stop that waits for handlers and lets replies out |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPNextSteps.cpp` | A response's `next_steps`: the one shape and helper (`add_next_steps`), and the builders that decide which follow-up a result implies (see "Server instructions and next steps"; unit-tested in `tests/slic3rutils/test_mcp_next_steps.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPMeshHealth.cpp` | Mesh health as the object list reports it: the warning icon and its tooltip (less the GUI's click line) through the list's own `mesh_errors_info` (`GUI_ObjectList.cpp`), the numbers behind them, and `get_mesh_health`'s shell lists (unit-tested in `tests/slic3rutils/test_mesh_health.cpp`); the tool itself is `OrcaMCPMeshTools.cpp` |
| `src/slic3r/Utils/FixModelByCgal.cpp` | The object list's Repair in three steps -- capture (main thread), plan (pure mesh work, any thread), apply (upstream's loop, main thread) -- which the object list, the cut gizmo and `repair_mesh` all run (see "Mesh repair" and probe AI; unit-tested in `tests/slic3rutils/test_mesh_repair.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPartEdits.cpp` | The part and mesh-edit tools' decisions apart from the app: how a call's `volume_id` and flags are read (given as null or anything else: refused, never read as left out), the UI-job refusal every object edit shares, volume type names, each tool's refusals (the object list's own), a split's pieces, the trial read of a file `add_volume` loads, which settings an object and a part take, cut siblings, and one volume's transform in plate axes with the GUI's drop after it (unit-tested in `tests/slic3rutils/test_part_edits.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPartTools.cpp` | The part tools (`split_object`, `add_primitive_object`, `add_volume`, `set_volume_type`, `assemble_objects`, `merge_parts`, `invalidate_cut_info`) and the `volume_id` forms of move / rotate / scale / mirror / delete / rename: each runs the object list's own action, after selecting as a click does (not an undo step) and closing an open toolbar tool |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPExports.cpp` | What `export_gcode`'s sliced-file form and `export_stl` decide before the app writes: which file a path asks for, which plates a `.gcode.3mf` holds, and their refusals (unit-tested in `tests/slic3rutils/test_mcp_exports.cpp`); the exports themselves, through the app's File > Export actions, are `OrcaMCPExportTools.cpp` |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPLayerGcode.cpp` | G-code at a layer by the Preview's layer slider's rules -- what it offers where, the mode and filament it records, edit and delete -- over a plate's `CustomGCode::Info` (unit-tested in `tests/slic3rutils/test_layer_gcode.cpp`); `add_layer_gcode` / `delete_layer_gcode`, the plate's layer heights (`plate_layer_zs`) and `get_scene_info`'s `layer_gcodes` are `OrcaMCPLayerGcodeTools.cpp` |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPendingEvents.cpp` | Handling, inside a tool call, the events an action of the app's queued for one handler (`process_queued_events`): each event queued then, never on an empty queue -- `wxEvtHandler::ProcessPendingEvents` there returns with the queue's lock held, and the slicing thread's next post waited forever holding the slicing process' mutex, so the main thread did at the slice's next stop (unit-tested in `tests/slic3rutils/test_mcp_pending_events.cpp`, on a bare handler) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPUserView.cpp` | `show_view`'s decisions: tab and View menu camera names, the named view a camera looks along, and its refusals (unit-tested in `tests/slic3rutils/test_mcp_user_view.cpp`); the tool and `user_view`, the one description of what the user's window shows, are `OrcaMCPViewTools.cpp` |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPSourceFiles.cpp` | What `reload_from_disk` and `replace_volume_with_file` reload or replace, and their refusals (unit-tested in `tests/slic3rutils/test_mcp_source_files.cpp`, with the app's own `reload_sources`); the tools, running the object list's Reload from disk / Replace 3D file with the call's path answering their dialogs, are `OrcaMCPSourceFileTools.cpp` |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPArrangeTools.cpp` | `arrange_objects` (one plate, `plate_index`, or `all_plates`), `set_instance_count` and `fill_bed_with_instances`, and where the arrange menu's options are kept and written; their decisions apart from the app in `OrcaMCPArrangeOptions.cpp` (the options, their keys and refusals) and `OrcaMCPInstanceEdits.cpp` (instance refusals, crowded copies) (unit-tested in `tests/slic3rutils/test_arrange_options.cpp`, `test_instance_edits.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPlateTools.cpp` | `set_plate_settings` (the plate settings dialog's OK, the name editor, the lock icon) and the plate settings `get_scene_info` reports; the decisions -- reading and refusing a plate's settings, the global bed type's refusals, the vase settings -- in `OrcaMCPPlateSettings.cpp` (unit-tested in `tests/slic3rutils/test_plate_settings.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPMeshRepair.cpp` | `repair_mesh`'s decisions apart from the app: its refusals, which step a plan leads to, the words for each, and its answer (unit-tested in `tests/slic3rutils/test_mesh_repair.cpp`); the tool's three steps are in `OrcaMCPMeshTools.cpp` |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPTextureDisplacement.cpp` | The texture tools' decisions apart from the app: every layer setting with its bounds, `layer_json` / `read_layer_request` (the answer's shape is accepted back), `inactive_settings`, the texture library list, `texture_stack_json`, the unwrap request and answer (`unwrap_json`, `read_unwrap_request`), the bake and prepare requests and plans (`read_bake_request`, `bake_options`, `read_prepare_request`, the uniform-subdivision cap), the paint-mask reports (`mask_has_paint`, `needs_bake_fast`), `texture_state_of` and the `texture_changes` of mesh edits (`add_texture_changes`, `rekey_texture_state`) (unit-tested in `tests/slic3rutils/test_mcp_texture_displacement.cpp`, `[McpTexture][orcamcp]`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPTextureTools.cpp` | `get_texture_library`, `delete_user_texture`, `get_texture_displacement`, `set_texture_displacement` (image import and reuse, `edit_stack`: refusals, then library writes, then the panel closed, then one snapshot) and `get_texture_unwrap` / `set_texture_unwrap` (capture on the main thread, edit on copies on the HTTP thread, apply on the main thread, re-planned once when closing the panel changed the input) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPTextureBakeTools.cpp` | `bake_texture_displacement` and `prepare_texture_mesh`: capture, plan, finish (see "Texture bake: the plan off the main thread"); `register_texture_bake_tools` |
| `src/slic3r/GUI/TextureDisplacementObject.cpp` | The texture panel's model-side logic as free functions of a `ModelObject`, with no wx and no app (item BX): stack owner, parts, layer moves and swaps, seam paths, chart cuts, join and unjoin (item BY), the smoothed baked mesh (unit-tested in `tests/slic3rutils/test_texture_color_palette.cpp`, `[TextureObject]`) |
| `tests/slic3rutils/test_mcp_texture_files.cpp` | A textured OBJ's UV channel (`tests/data/textured_cube`) and a texture stack's round trip through a project 3MF, UV channel included (`[McpTexture][3mf]`); `tests/libslic3r/test_3mf.cpp` holds the 3MF format's own cases (item BZ) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPMainThreadGate.hpp` | How a call hands work to the main thread and waits, and how quitting releases it: the gate is `QueuedCalls` (`src/slic3r/Utils/QueuedCall.hpp`), with `call_through` for a tool's json (see "Threading Model"; unit-tested in `tests/slic3rutils/test_mcp_shutdown.cpp`, `test_queued_call.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPQuit.cpp` | Quitting while a modal dialog is open: which dialogs are open, ending the innermost unanswered, holding the close until they are gone, and `quit_app`'s refusals (unit-tested in `tests/slic3rutils/test_mcp_quit.cpp`); the wx side (modal hook, turn timer) is `OrcaMCPQuitApp.cpp` |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPLoginServer.cpp` | Where the cloud login's callback is answered: a second port of the MCP server, on its thread (unit-tested in `tests/slic3rutils/test_http_server.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPCodexToml.cpp` | Codex's `config.toml` read by a real TOML parser (toml++ 3.4.0, `deps_src/tomlplusplus`; the only file that includes it): which lines are table headers and what each names, where `[mcp_servers.orca-slicer]` and its subtables stand, the entry's args, the table's update by statement positions, and the check after every Connect and Disconnect that the edited text reads as the old one everywhere but our entry (`codex_connect_difference`, `codex_disconnect_difference`); a file that is not TOML is refused, never edited (unit-tested in `tests/slic3rutils/test_mcp_client_config.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPPortChoice.cpp` | Which port the MCP server takes: the first of 13618-13627 where nothing accepts a connection at 127.0.0.1 or [::1] (see "Several instances at once"; unit-tested in `tests/slic3rutils/test_mcp_port_choice.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPInstanceRegistry.cpp` | Who this instance is: its entry in `~/.orcamcp/instances` (identity, open project), stale entries, the -32004 check on a call meant for another instance, and the user's notices; `OrcaMCPInstanceRegistryApp.cpp` reads the project from the Plater and shows them (unit-tested in `tests/slic3rutils/test_instance_registry.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPUiJob.cpp` | The UI worker's jobs a tool waits for (arrange, orient): the reported outcome, the wait on the HTTP thread and its answers, `get_slicing_status`'s `ui_job`, the bridge's cap; `OrcaMCPUiJobApp.cpp` starts them and reads the placement they left (see "Waiting for a UI job"; unit-tested in `tests/slic3rutils/test_mcp_ui_job.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPToolArguments.cpp` | Which tool calls reach a handler: an argument the tool's schema does not declare, a required one left out, or arguments that are not an object are refused with -32602 (see "Tool list"; unit-tested in `tests/slic3rutils/test_mcp_tool_arguments.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPRequestGuard.cpp` | Which requests the server answers: no web page's and no DNS-rebound one on `/mcp`, login callbacks only where a login listens (see "Security"; unit-tested in `tests/slic3rutils/test_mcp_request_guard.cpp`) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPTransport.cpp` | How `/mcp` speaks MCP's Streamable HTTP transport, so a standard client (the MCP TypeScript SDK, Claude Code's `type: "http"`) connects without the bridge: a notification is answered 202 with no body, a GET for an event stream 405, a method `/mcp` does not take 405 with `Allow` (unit-tested in `tests/slic3rutils/test_mcp_transport.cpp`); every reply's CRLF head and `Connection: close` are `HttpServer::Response::write_message` (see "Carried upstream fixes", item BT) |
| `src/slic3r/GUI/OrcaMCP/OrcaMCPProtocolVersions.cpp` | The MCP protocol versions OrcaMCP speaks (2025-06-18, 2024-11-05; why not 2025-03-26 or 2025-11-25 is in its header), the one `initialize` answers (the client's when spoken, else the newest), and the 400 for a request whose `MCP-Protocol-Version` header names another; the golden file carries the list for the bridge (unit-tested in `tests/slic3rutils/test_mcp_protocol_versions.cpp`) |
| `src/slic3r/Utils/ThreadCancel.cpp` | The per-request cancel check a quit applies to blocking network calls on the HTTP thread (unit-tested in `tests/slic3rutils/test_thread_cancel.cpp`) |
| `src/slic3r/GUI/GUI_App.cpp` | MCP route registration, HTTP server startup on the first free port, and the shutdown order (`stop_http_server`) |
| `scripts/orcamcp-bridge.py` | stdio-to-HTTP bridge for Claude Code; finds the running instances and sends every call to the chosen one (its "Instances" section) |

### Where the app's data lives

This fork's data directory is named after the fork, **not** after OrcaSlicer:

| Platform | Path |
|----------|------|
| macOS | `~/Library/Application Support/OrcaMCP/` |
| Windows | `%APPDATA%\OrcaMCP\` |
| Linux | `~/.config/OrcaMCP/` |

Physical printers (print host, serial, API key) live in `user/default/machine/<name>.json`
there — `C5P.json` for the Creator 5 Pro. Searching the `OrcaSlicer` directory instead finds
nothing and looks like the printer was never saved.

### Where `~/.orcamcp` comes from, and why a test launch never touches it

`~/.orcamcp` (`%USERPROFILE%\.orcamcp` on Windows) holds the bridge the user's own agent sessions run:
the "Connect" buttons in Preferences point clients at `~/.orcamcp/orcamcp-bridge.py`, and so may a
user's `~/.claude.json`. The app puts its own bridge and tool list (`orcamcp_tools.json`, which the
bridge cannot work without) there at startup, both together, and only when either differs **in content**
(`MCPClientConfig::refresh_shared_bridge_at_startup`): launching the installed app, by hand or by an
agent's `start_orca`, leaves it matching that app. Until 2026-09-28 it copied by file date, so every
dev-build launch -- every agent's live check -- replaced the user's bridge, and the installed app, older by
date, never put its own back.

A test launch never touches it: one with a data folder of its own (`--datadir`, which every test launch
has), or of a build in a source tree (a `CMakeCache.txt` in a folder above the program,
`MCPClientConfig::executable_in_build_tree`). The log says, at info, which it did and why ("MCP bridge:
~/.orcamcp left as it is: ..." or "... copied ..."). An agent's launch of the installed app copies too:
`start_orca` launches nothing else, so skipping those left `~/.orcamcp` on an old bridge after an update
made that way. Connecting a client in Preferences copies by content as well. The entries Connect writes run that bridge with
the app's own Python (`-I`; the system's `python3` 3.9+ on the Linux AppImage, whose own files move every launch), and
each launch that refreshes `~/.orcamcp` also rewrites, atomically, every AI app's `orca-slicer` entry that runs
`~/.orcamcp/orcamcp-bridge.py` but differs from what Connect would write now (`refresh_client_entries_at_startup`):
until 2026-11-18 entries ran `python3`, which failed on macOS's own 3.9 and on most Windows installs. Entries that
run another bridge are never touched. The instance registry
(`~/.orcamcp/instances`) is the one thing a test launch writes there, unless `ORCAMCP_INSTANCES_DIR`
points elsewhere, as the live checks do.

### Running the live printer test

`tests/slic3rutils/test_flashforge_live.cpp` talks to a real Flashforge over the LAN. It skips
itself unless `FF_HOST`, `FF_SERIAL` and `FF_CHECK_CODE` are set, and is excluded from CI by
its `[flashforge-live]` tag. The three values are the `print_host`,
`flashforge_serial_number` and `printhost_apikey` of the physical printer preset above.

**`FF_CHECK_CODE` is a printer access credential — never echo it, never commit it, and never
paste it into a conversation.** Read it out of the preset and hand it straight to the test.

The test is safe to run on an idle machine with an operator present: it toggles the chamber
light, sets one nozzle to 40 °C and the bed to 30 °C, then returns every target to 0. It
deliberately never starts, pauses or cancels a print.

```bash
build/arm64/tests/slic3rutils/RelWithDebInfo/slic3rutils_tests.app/Contents/MacOS/slic3rutils_tests "[flashforge-live]"
```

---

## Adding New Tools

### 1. Register the tool in `OrcaMCPServer.cpp`

Find `register_builtin_tools()` and add:

```cpp
register_tool({
    "my_new_tool",
    ToolCategory::Scene,                    // required: without it the registration does not compile
    "What it does, at most 40 characters",  // get_server_info's tool_summaries line
    "Description of what the tool does",    // tools/list
    {
        {"type", "object"},
        {"properties", {
            {"param1", {{"type", "string"}, {"description", "What param1 does"}}},
            {"param2", {{"type", "integer"}, {"description", "What param2 does"}}}
        }},
        {"required", {"param1"}}
    },
    [](const nlohmann::json& params) -> nlohmann::json {
        return handle_my_new_tool(params);
    }
});
```

The category is one of CLAUDE.md's tool-table rows (`OrcaMCPServer::ToolCategory`). A second tool
with the same name, or one without a handler, throws when the registry is built.

Declare every argument the handler reads: `tools/call` refuses any other, and a `required` one left
out, before the handler runs (see "Tool list"). A nested object is held to its keys only when its
schema says `additionalProperties: false`; add it wherever the handler reads nothing else, and accept
back whatever a response returns in that object's shape.

### 2. Implement the handler

```cpp
json OrcaMCPServer::handle_my_new_tool(const json& params) {
    return run_on_main_thread([&]() -> nlohmann::json {
        // Your implementation here
        // Use wxGetApp().plater() to access the Plater
        // Return JSON result
        return {{"status", "success"}};
    });
}
```

### 3. Add to header if needed

If implementing as a separate method, declare in `OrcaMCPServer.hpp`.

### 4. Regenerate the golden tools file

`scripts/orcamcp_tools.json` is the tool list the bridge serves while the app is down, and it
must match the registry or `[orcamcp][tools]` fails. After adding a tool or changing any tool's
text or schema:

```bash
cmake --build build/arm64 --config RelWithDebInfo --target slic3rutils_tests
ORCAMCP_UPDATE_TOOLS_GOLDEN=1 build/arm64/tests/slic3rutils/RelWithDebInfo/slic3rutils_tests.app/Contents/MacOS/slic3rutils_tests "[orcamcp][tools]"
```

Commit the regenerated file with the change.

---

## Threading Model

The HTTP server runs **one** thread, and it calls the request handler itself, so calls are served
one at a time. All tool handlers use `run_on_main_thread()` which:
- Blocks the HTTP thread until the GUI operation completes
- Required for OpenGL rendering and wxWidgets operations
- Goes through the app's `MainThreadGate` (`OrcaMCPMainThreadGate.hpp`), which queues the work with
  `wxGetApp().CallAfter()` and waits for it. The gate is `QueuedCalls` (`src/slic3r/Utils/QueuedCall.hpp`):
  work that started is waited for, a caller released before its work started never has it run, what
  the work throws is rethrown. The printer agents' bounded GUI-thread calls use it too
  (`run_queued_and_wait`)

```cpp
template<typename Func>
nlohmann::json run_on_main_thread(Func&& func);  // throws McpShuttingDown once the app is quitting
```

### Waiting for a UI job: arrange, orient and bed fill

`arrange_objects`, `auto_orient`, `flatten_object`, `clone_object` and `fill_bed_with_instances` start a
job on the UI worker (an arrange, an orient or a bed fill), whose `finalize` applies it on the main
thread's next idle. They answer only
once it has been applied, with the placement it left (`OrcaMCPUiJob.hpp`, the app side in
`OrcaMCPUiJobApp.cpp`):

- **Started from the main thread, waited for from the HTTP thread.** `start_ui_job` does what
  `Plater::arrange` / `Plater::orient` do (an undo step, then the job) but pushes the job wrapped in a
  `ReportingJob`, which records how it ended in a shared `UiJobOutcome`: finished, cancelled or failed
  by its finalize, dropped when it is destroyed without one (`cancel_all` cleared it before it
  started). `wait_for_ui_job` polls that outcome every 50 ms on the HTTP thread -- never inside
  `run_on_main_thread`, so the main thread stays free to run the finalize -- and a second main-thread
  step then reads the result and draws the preview. A tool refuses to start while the UI worker is
  busy (`ui_job_busy_message`).
- **A bed fill is two jobs, one undo step.** `FillBedJob`'s finalize starts the plate's arrange
  (`Plater::arrange`), which no outcome reports: the tool waits for the fill's outcome, then for the
  worker to be done (`worker_done`, asked on the main thread each turn: it delivers what the worker has
  sent, the arrange's finalize among it, then asks `is_idle`, which counts undelivered messages too),
  within the same cap, so the answer is built after the arrange's finalize has applied the placement;
  its `ui_job` reads `filling_bed`, then `other`. `[McpUiJob]` holds the chained job in its process, so
  the test does not depend on how fast the follow-up runs (it failed on fast Linux and Windows runners,
  whose test loop delivered the follow-up's finalize before its check). The fill is wrapped so its finalize takes no snapshot
  (`FinalizeWithoutSnapshots`): the tool's one "Arrange" step undoes both, where the GUI's Fill bed
  takes two. `clone_object` takes its "Selection-clone" step before copying and starts its arrange
  without one (`start_ui_job`'s `take_snapshot`).
- **The options are the menu's, on every canvas.** `init_arrange_params` reads the arrange options
  of the canvas showing (`Plater::canvas3D()`), and a tool arranges from any tab: the tool writes the
  menu's options (the 3D view's) to the Preview and Assemble canvases too (`save_options`,
  `OrcaMCPArrangeTools.cpp`).
- **An arrange re-sorts every object** (`PartPlateList::rebuild_plates_after_arrangement` sorts the whole
  model by arrange order, and a plate's arrange renumbers the others' orders too), so an object's index can
  change though it did not move: `placement_after_job` reports `previous_object_id`, and the answers of
  `arrange_objects`, `clone_object` and `fill_bed_with_instances` list every renumbered object in
  `object_id_changes` (`object_order` before, `object_id_changes` after).
- **Nothing moves the plates under a job.** A plate's arrange applies its result to the current plate,
  and an arrange of every plate locks and unlocks plates as it runs: `select_plate`, `add_plate`,
  `delete_plate` and `set_plate_settings` refuse while a job runs, and `get_slicing_status` puts back
  a Slice All run's plate only once none does.
- **Refused where the app's Arrange is.** Printing by object with a per-object skirt and a `min_skirt_length`
  other than 0, `Plater::arrange` shows a native box and does nothing (upstream d01410d54e); `arrange_objects`,
  `clone_object` and `fill_bed_with_instances` refuse first (`arrange_refusal_now`, `arrange_skirt_refusal`).
- **One call at a time closes the window.** While a call waits, no other MCP call can run, so none
  lands between the job's result and its finalize (a rotate that the orient would overwrite, a
  delete it would write through).
- **The cap is the bridge's.** The bridge stamps every forwarded `tools/call` with
  `params._meta["orcamcp/wait_cap_s"]`, `wait_for_slice`'s cap (15 s below `ORCAMCP_TIMEOUT`, a quarter
  below it under 60 s; 0 under 2 s, no wait); without it the cap is 105 s. `handle_tools_call` scopes it
  for the call (`ScopedToolWaitCap`). Past it the tool answers `arrange_started` / `orient_started` / `fill_bed_started` with
  `finished: false`, and `get_slicing_status`'s `ui_job` says when the job has ended.
- **A quit releases the wait within one poll.** It checks `this_thread_cancelled()` each turn, the
  request's check that the gate is closed, and answers `finished: false`, "OrcaMCP began quitting": not
  -32002, since the job did start. A gate closed after the job finished, before its answer, is answered
  the same way. The outcome is shared, so a finalize the worker's destruction delivers after the call
  has returned writes to memory that is still there.
- **Unit-tested without the app** in `tests/slic3rutils/test_mcp_ui_job.cpp`, on a real
  `BoostThreadWorker` whose messages the test thread delivers, as the plater's idle handler does.
- **export_gcode's plain `.gcode` waits the same way** (`wait_for_gcode_export`, `OrcaMCPExportTools.cpp`): the
  slicing process writes the file, and the plater tells the call's `GcodeExportOutcome` how the export ended when
  it takes the completion in (`Plater::priv::on_process_completed`); an export the app took off without one
  (a new project) is found by its path's going (`is_export_gcode_scheduled`, asked on the main thread each poll).
  Past the cap it answers `export_started`, `finished: false`, as before v2.5.0.6 it always did, and stops waiting
  (`GcodeExportOutcome::stop_waiting`): from then on a failure shows the app's dialog, and `get_slicing_status`'s
  `last_export` says how the export ended. A completion handed to the call before it stopped is still answered: the
  plater records its end right after routing its error, before its scene update (seconds for a large preview on the
  -O0 build), and only a quit ends the call's wait for it (`wait_for_handed_end`).

### Mesh repair: the repair off the main thread, the model on it

`repair_mesh` runs the object list's own Repair (`FixModelByCgal.hpp`) in three steps
(`OrcaMCPMeshTools.cpp`, its decisions in `OrcaMCPMeshRepair.cpp`):

- **Capture, main thread.** The call is checked (refused while the pipeline is busy, a UI job runs or
  the app's own Repair dialog runs; a `volume_id` outside the object's volumes, negative included, is
  refused), and the meshes, ids and, with `keep_painting`, painting the repair reads are captured
  (`capture_cgal_repair`).
- **Plan, HTTP thread.** `plan_cgal_repair` is pure mesh work on those meshes, never a `Model`, a
  `ModelVolume` or wx: upstream's `Slic3r::repair_mesh` (`MeshRepair.hpp`, CGAL 6.2, TBB-parallel) on a
  copy of each, and for each it changed, the repaired mesh's convex hull and the kept painting remapped
  as `restore_painting` remaps it (`TriangleSelector::remap_painting`: minutes per 10,000 painted facets
  on the -O0 build). The main thread stays free. It stops, within a volume too (repair_mesh's progress
  callback throws), once `this_thread_cancelled()` (a quit) or the call's wait cap (`tool_wait_cap`, the
  bridge's) says so. A volume from which no solid can be built is planned as left alone, with
  repair_mesh's words.
- **Apply, main thread.** The object is found again by pointer and id and checked unchanged
  (`CgalRepairPlan::applies_to`); only a plan that changes some volume and finished within the cap is
  applied. Only then is an open gizmo closed, as the user would close it (the Repair needs it closed:
  its undo snapshot would land in the gizmo's own stack; closing a painting gizmo records its own undo
  step, as when the user closes it). Then one "Repairing model object" snapshot, the end of upstream's
  `ModelVolume::repair` for each changed volume with the plan's mesh, hull (`ModelVolume::set_convex_hull`,
  a setter ours adds to upstream's `Model.hpp`) and painting, and what the object list's Repair does after
  (`ensure_on_bed`, `changed_mesh`, the list), with every instance re-homed as MCP's transforms do. Anything
  else changes nothing and says why. A volume whose painting was written since the capture (a paint tool,
  a gizmo stroke; its facet timestamps say so) has it remapped in place, as `ModelVolume::repair` does,
  rather than given the plan's stale remap; the paint tools refuse while the app's own Repair dialog
  runs, as `repair_mesh` does.

The object list's Repair, and its Fix All (the current plate, or every plate), run the same steps:
every object or volume captured before its first dialog, each planned under the dialog, then, the
dialog still shown but no longer updated (so it lets nothing through), one snapshot and the apply. A
test holds the plan to upstream's `ModelVolume::repair`, painting included (probe AI).

`repair_mesh` of several objects (`plate_index` / `all_plates`, `repair_objects_tool`) runs the same three
steps over every object, never the list's Fix All itself (its `ProgressDialog` is `wxPD_APP_MODAL`): capture
all on the main thread (the plate's `objects_on_plate`, or every object, as `repair_order` sorts them), plan
them one after another on the HTTP thread within one deadline (`tool_wait_cap`; a plan stopped by it, and the
objects after it, are `timed_out` and left alone, as the app's Cancel keeps the plans made so far), then on
the main thread find each object again (`batch_repair_result`: `changed_meanwhile` when it is no longer what
was captured), close an open toolbar tool only if something is to be applied, and apply every plan under one
"Repairing model object" snapshot (`apply_cgal_repair`, `update_after_repair`), none when nothing applies.
The call's start is taken before the capture; plans are held to start + `tool_wait_cap`, and applying stops
once that plus `batch_apply_reserve` (10 s: the bridge leaves 15 s past the cap) has passed, the plans not
yet applied being `timed_out`. An object deleted meanwhile is `deleted_meanwhile` (counted under `failed`).

### Rendering in three steps

`render_plate_view` (`OrcaMCPPlateUtils.cpp`) takes the texture bake's shape, and reads its request before any of it:

- **Read.** `read_render_request` parses and refuses everything (a thrown error naming what to send), with no app.
- **Prepare, main thread** (`PrepareRender`). Resolves fits and cameras, captures what the options read (paint, the section's
  bodies, the texture preview's inputs, relief inputs, the compared record), and answers a `layer_view` at once.
- **Compute, HTTP thread** (`ComputeRender`). The work no frame needs the GUI for -- paint facets, section caps, preview
  plans, relief distances -- runs within the call's wait (`tool_wait_cap`, the bridge's) and stops on `this_thread_cancelled()`;
  what it did not reach is `timed_out` / `not_reached` in the answer, never an error for the whole picture.
- **Draw, main thread** (`DrawRender`). First `scene_unchanged_since`: the objects' pointers and ids, the fit boxes and
  plate box, and what each option captured (paint data, preview stamp, relief inputs); a change answers "the scene changed
  while the picture was being prepared". Then the draw itself into the render's own framebuffer, the `mcp_render` shader
  (or `thumbnail` and `shader_fallback`), and the 2D overlays. Nothing in the project changes.

### Texture bake: the plan off the main thread

`bake_texture_displacement` and `prepare_texture_mesh` (`OrcaMCPTextureBakeTools.cpp`) take `repair_mesh`'s three steps, over the
panel's own jobs' functions (item BW): **capture** on the main thread (`capture_texture_bake`, `capture_texture_prepare`;
refused while the pipeline is busy, a UI job runs, the app's own bake or repair runs, or the object has no layer with an image
or no paint), **plan** on the HTTP thread on copies (`plan_texture_bake`, `plan_texture_prepare`, `plan_remesh`; stopped by
`this_thread_cancelled()` or the call's wait cap, `tool_wait_cap`, which answers `timed_out` with nothing changed), **apply** on
the main thread only if the object is still as it was captured (`texture_bake_applies_to`, which compares part ids, drops and
the preview adjustment). An open toolbar tool (the texture panel) is closed only in the first round and only when something will
change; if closing changed what the plan read (strokes the panel had not flushed), the call plans once more and never closes
twice. The classic pipeline is two phases under ONE `Plater::TakeSnapshot`: the prepare is planned and applied (no snapshot of
its own), the bake input is rebuilt from the prepared model with the resting drops recomputed, planned, and applied. Smoothing
runs on the main thread (`smoothed_baked_mesh` reads the live volume; linear work). A colour bake adds mixed filament slots,
which are not an undo step (`undo_warning`). `set_texture_unwrap` follows the same shape with `apply_unwrap_edit`.

### Shutdown: never wait on something that waits on the main thread

Quitting joins the HTTP thread from the main thread (`GUI_App::stop_http_server` ->
`HttpServer::stop`). A call waiting in `run_on_main_thread` waits for the main thread, so a join with
that call in flight waited forever: on 2026-09-26 `quit_app`, with a script polling
`get_slicing_status`, left the app hung for 15 minutes. The rules that prevent it:

- **One signal.** The main frame's close handler calls `OrcaMCPServer::shut_down()` right where it
  sets `set_closing(true)`, once the close can no longer be vetoed (`MainFrame.cpp`). That closes the
  gate: the waiting call is released with `McpShuttingDown`, work still queued is never run, and
  every later tool call is refused with JSON-RPC **-32002** ("OrcaMCP is quitting, so this call was
  not run. Use start_orca to start it again."), and the instance's registry entry is removed (see
  "Several instances at once"). `McpShuttingDown` is a `JsonRpcError`
  (`OrcaMCPJsonRpcError.hpp`), so it takes the one `JsonRpcError` path. A call whose work has already
  started is waited for, since its work may still use what the caller owns.
- **Never abandon a handler, and still bound the quit.** A handler still running may use what the app
  destroys next, so no handler on the server's thread may block past the quit. Waits on the main
  thread are released by the gate, and every blocking call made for a request gives up once the gate
  is closed: the request's `ScopedThreadCancelCheck` (`src/slic3r/Utils/ThreadCancel.hpp`, installed in
  `GUI_App`'s route) aborts synchronous `Http` transfers within about a second, stops
  `discover_printers`, and ends a `TCPConsole` exchange (legacy Flashforge, MKS) within 100 ms. A new
  blocking call on that thread must honour `this_thread_cancelled()` or go through `Http`/`TCPConsole`.
  What cannot be cancelled -- the Bambu network plugin's calls inside a login callback, and a step of
  `repair_mesh`'s repair between two of its progress reports (its plan uses only its own copies of the
  meshes), and the texture tools' single calls into libraries (a TriangleSelector's constructor, `deserialize` and
  `get_facets_strict`, the unwrap, `cut_mesh_at_steps`: seconds on a very large mesh, on copies; the bake's stages,
  `plan_remesh` and `subdivide_mesh_uniform` now ask the hook from inside, probe CA) -- is bounded:
  `GUI_App::stop_http_server` gives `HttpServer::stop` 5 s, and when a request still holds the thread
  then, the server is left alone and the process ends at once (`end_process_under_running_server_thread`:
  config saved, logs flushed, `std::_Exit(0)`), without the teardown the stuck call could be using.
  MainFrame::shutdown has saved the app config before that point; nothing after it saves user data.
- **Replies get out.** `HttpServer::stop` closes the listeners and idle connections at once, but lets a
  reply that is being written finish, for up to 2 s, so the caller released by the quit reads its
  -32002 rather than a reset.
- **A close inside a tool call's work** (the work pumped the event loop into it) is deferred: the main
  frame's close handler asks `OrcaMCPServer::defer_until_tool_call_returns` and, while the work runs,
  vetoes or returns, to close again once the work has returned. The plater is never reset, nor the
  frame torn down, under a running tool call.
- **A close while a modal dialog runs.** A dialog that nobody suppressed (the startup "restore
  unsaved items?" prompt, a dialog the user opened) runs a nested event loop, and every tool call's
  work runs inside it. A frame closed there is deleted at that loop's idle time and deletes the dialog,
  which lives on its caller's stack: on 2026-09-26 `quit_app` under the restore prompt aborted the app
  ("pointer being freed was not allocated"). So, before anything else, the close handler asks
  `OrcaMCP::hold_close_while_modal` (`OrcaMCPQuit.cpp`, wx side `OrcaMCPQuitApp.cpp`):
  - **Which dialogs.** A `wxModalDialogHook` sees every `ShowModal`, innermost last: the DPIDialogs, the
    ~23 plain `wxDialog` subclasses that never enter `dialogStack` (WipingDialog, FilamentMapDialog,
    ...), and native alerts and file choosers, which only the user can close. Each showing has its own
    id, so a dialog opened at a closed one's address is not mistaken for it.
  - **One per turn, innermost only.** A close that cannot be vetoed ends the innermost dialog, if it is
    the app's, and asks again on a 50 ms timer, not `CallAfter` (wx runs an event posted from a pending
    event in the same pass, before the ended loop has returned). A dialog ended under another is only
    hidden, its loop still running. The close goes on once no dialog is open and the event loop is the
    main one. It gives up after 10 s rather than tear the frame down under a loop that will not end:
    the app stays open, its unsaved changes kept (a forced close clears the dirty flag only once it is
    sure to go on), and every response's `active_warnings` carries a `QuitFailed` error until the next
    `quit_app`. The log has the first turn and every outcome with its reason (`hold_log`), not
    each turn; an ordinary close, nothing open, at debug.
  - **Unanswered, with the dialog's own no** (`end_dialog_unanswered`, `OrcaMCPQuitApp.cpp`): its Cancel
    button if it has one; else its No button, if that still says No or Cancel; else Cancel, what its
    close box returns. Never `wxID_ABORT`: callers that test for No or Cancel only take it for yes. The
    restore prompt tells a quit from a No by `closing_dialogs_to_quit()` and keeps its backup.
  - **A quit request from the system never tears the frame down under a dialog**
    (`session_end_closes_frame`, in GUI_App's `wxEVT_QUERY_END_SESSION` handler): the Dock's Quit, a quit
    Apple Event, a logout. It arrives inside the dialog's loop, where the close tore the frame down and
    aborted, and ending the dialog would answer it for the user. So with a dialog open the app config is
    saved and the logs flushed at once (the system may end the process anyway: a Windows critical
    shutdown ignores a refusal), and the request is refused when it can be, as wx's own macOS handler
    does; the user answers and quits again. With nothing open the frame closes as for any quit.
  - **Nor at the end of the session** (the same `session_end_closes_frame`, GUI_App's `wxEVT_END_SESSION`
    handler), which follows a request the app did not refuse or could not (the process ends as soon as
    it returns). With nothing open wx closes the frame as usual. With a dialog open wx's own handler
    would `Close(true)` the frame inside the dialog's loop, the abort above, so the frame is left alone:
    the config is saved, a warning logged, and the system ends the process.
  - **Two waits, one close.** The hold (a timer turn) and the tool-call deferral above (once the work
    has returned) wait for different things, so they stay two, but both ask the same `close_again`.
- **The cloud login shares the MCP server's thread.** Its callback port is a second listener on the MCP
  server (`HttpServer::listen_also`, `LoginCallbackServer` in `OrcaMCPLoginServer.cpp`), so login
  callbacks and MCP calls are served one at a time, as when they shared one port. A login never
  stops, moves or re-routes the MCP server, never binds its port, and is refused once the gate is
  closed. Anything else that stops or restarts an `HttpServer` from the main thread needs the same
  care.

Both servers listen on **127.0.0.1 only**, on whichever port the MCP server took (see "Several instances
at once"): MCP has no authentication and can start prints.

### Security: web pages never reach MCP

Loopback alone does not keep out the browser, which runs on this machine too: any site could POST a
tool call to `http://localhost:13618/mcp` as a plain-text request (no CORS preflight) and start a
print. So every request passes `OrcaMCP::app_request_guard` (`OrcaMCPRequestGuard.cpp`, installed
with `HttpServer::set_request_guard` in `GUI_App::start_http_server`) before any handler sees it:

- **An `/mcp` request carrying an `Origin` header is refused**: HTTP 403, JSON-RPC **-32003**. Browsers
  send `Origin` on every cross-origin fetch and form post; the bridge, curl and other local MCP clients
  send none. No page in the app calls `/mcp` (Device tab, printer and Obico pages, Home, every script
  under `resources/web`; checked 2026-09-26), so no origin is allowed. A new page that needs MCP
  must be added to the rule deliberately.
- **An `/mcp` request whose `Host` is not `127.0.0.1:<port>`, `localhost:<port>` or `[::1]:<port>` is
  refused** the same way, against DNS rebinding (an attacker's name pointed at 127.0.0.1 makes its
  page same-origin, with no `Origin`, but with that name in `Host`).
- **A cloud-login callback is answered only while a login is in progress, on the port it listens on**
  (`LoginCallbackServer::listens_on`), 404 everywhere else. The login is in progress while its dialog
  is open: `GUI_App::ShowUserLogin` calls `stop_listening()` once `ShowModal()` returns, however it
  ended, which closes the listener. The callbacks are browser navigations from the cloud's page, so
  they get neither rule above; but a page can make the browser deliver a forged one, which would sign
  the user in to someone else's account. The Orca cloud's code callback is also checked against the
  state and PKCE verifier its dialog issued (`OrcaCloudServiceAgent::exchange_auth_code`); Bambu's
  `access_token` and `ticket` callbacks carry no state to check, so closing the route is their only
  guard. `/mcp` is matched on the path alone, so a callback whose query mentions `/mcp` stays a
  callback.
- **No reply carries `Access-Control-Allow-*`**, so no page can read one either.

The bridge sends no `Origin` and names `localhost` or `127.0.0.1` (`scripts/tests/test_bridge_request_headers.py`).

### Several instances at once

"OrcaMCP crashes when a second instance is open" (2026-09-26): the MCP server bound 13618 in
`post_init`, a second instance's bind threw on the main thread, and nothing caught it. Upstream starts
its HTTP server only for a cloud sign-in, on a port the OS just gave it, so the startup bind is ours.
And on 2026-09-27 an agent's `new_project` reached the user's own window: OrcaMCP 2.5.0.5 listens on
`*:13618`, and macOS lets a later `127.0.0.1:13618` bind beside it, so the second instance did not fail
at all. Windows' `SO_REUSEADDR` let two instances share one port outright. A second instance is an
everyday event, not only an agent's: with the "single instance" preference off (the default), opening a
3MF from Finder while OrcaMCP runs starts another copy (`GUI_App::MacOpenFiles` -> `start_new_slicer`);
with it on, a second launch of the same program hands its files over and exits (the lock is keyed by the
program's path, so a dev build and the installed app never count as one). So several instances run at
once, and an agent sees them and chooses:

- **The port** (`OrcaMCPPortChoice.cpp`, called from `GUI_App::start_http_server`, once per session: a
  sign-in asks for the server on every message): the first of 13618-13627 where nothing *accepts* a
  connection at 127.0.0.1 or [::1] within 200 ms (both tried at once; the probe returns as soon as it
  knows), a check that also finds a listener on every interface. A connection refused, or still pending at
  the timeout, is no sign of one: Windows refuses a loopback connection to a closed port only after about a
  second of retries, and a firewall may drop loopback IPv6, while a listener accepts at once (a probe that
  counted a pending one as taken found every port taken on Windows). A bind alone would not tell: it
  succeeds beside a listener on every interface on macOS, and on Windows even with `SO_EXCLUSIVEADDRUSE`
  (Microsoft's table: an exclusive bind to a specific address after another process's `SO_REUSEADDR` or
  default bind to the wildcard succeeds, and takes that address from it). A bind without `SO_REUSEADDR`
  also fails for the closed connections a quit leaves for up to a minute, so a relaunch would lose 13618
  for nothing. A listener bound to another address only cannot take a local client's connection and is not
  looked for. The bind itself is `HttpServer::try_start()` (never throws; `start()` still does, for
  `OAuthJob`), `127.0.0.1` only, exclusive on Windows (`SO_EXCLUSIVEADDRUSE`, probe AJ, so no later
  process takes the port from it); a bind that fails (two instances starting at once, or one of ours,
  which binds 127.0.0.1 exclusively) moves on to the next port. The request guard is built for the port
  bound. No free port: no MCP server, a warning notification, and no cloud sign-in callback either (it
  rides on the MCP server, `OrcaMCPLoginServer.hpp`). A port other than 13618 gets a quiet notification
  naming who holds 13618; Preferences shows the port.
- **The registry** (`OrcaMCPInstanceRegistry.cpp`): each instance writes `~/.orcamcp/instances/<pid>.json`
  (`ORCAMCP_INSTANCES_DIR` for tests) once its server listens: `instance_id` (random, new each launch),
  pid, port, `url` (always `http://127.0.0.1:<port>/mcp`), version, executable, data_dir, `started_at`
  (UTC with milliseconds), `alone_at_start` (no other instance of its program ran on its data folder when
  it started: only such an instance can be a restart), `launch_id` (the token `start_orca` gave the launch in
  `ORCAMCP_LAUNCH_ID`, read once and cleared from the environment so a window the instance opens never carries
  it; "" when no agent launched it), and `project` {name, path, unsaved}, what the window
  title shows. The folder is 0700, the files 0600, written under a temporary name and renamed. Never a
  credential; the id is an identity, not a secret. The project is refreshed after every tool call and once
  a second (`OrcaMCPInstanceRegistryApp.cpp`, no upstream hook); the file is rewritten whenever it does
  not hold the current project yet, so a write that failed (Windows refuses the rename while the bridge
  reads the file) is tried again. The file goes when the app starts quitting (`OrcaMCPServer::shut_down`),
  and is never written again; the identity stays, since the app answers calls until it is gone: one
  stamped for it gets -32002, not -32004, and GET `/mcp` still names it. Publishing removes entries whose
  process is gone or whose pid now runs another program (`instance_process_runs`), and any other entry
  claiming its port; a reader trusts an entry only when its port answers GET `/mcp` with its id. GET
  `/mcp` and `get_server_info`'s `server.instance` carry the same identity, and GET never waits for the
  main thread.
- **One instance per call.** The bridge names the instance it chose on every tools/call, in
  `params._meta["orcamcp/instance"]` ("legacy" for an OrcaMCP older than 2.5.0.6, which ignores it), and
  the app refuses a call naming another with JSON-RPC **-32004** (`WrongInstance`) before anything else,
  the quitting and starting-up answers included. A call without it (an older bridge, curl) runs.
- **The bridge** (`scripts/orcamcp-bridge.py`, "Instances"): it lists the entries that answer, plus
  whatever answers at `ORCAMCP_URL` without one (an older OrcaMCP, shown as `legacy`). With `ORCAMCP_PORT`
  set, a session uses the instance on that port and only that one: nothing there is "No OrcaMCP answers on
  port N", never another instance (a session pinned to a test build not up yet drove the user's app).
  Unset, it starts with the only one running; with several and none chosen, a tool call is refused with
  the list and `next_steps` to `select_instance` (the user's choice, 2026-09-28: first use does not simply
  take 13618, which was the user's own window on 09-27). Before each call it asks the chosen port's GET
  `/mcp` who answers: another instance id, or none (an OrcaMCP older than 2.5.0.6, which would ignore the
  stamp and run the call), means the chosen one is gone and the call is not sent. It never moves by
  itself, except to follow a restart: an instance of the same program on the same data folder that started
  after the bridge last heard from its own, with none of that program on that folder beside it
  (`alone_at_start`; `is_successor`), and only when exactly one qualifies; the call that finds it is not
  run, and says so. A second window opened meanwhile is never taken for a restart. A chosen instance that
  quit or crashed is reported, with the others running; none is taken in its place. `start_orca` launches
  only the installed app or `ORCAMCP_APP_PATH` (dev builds would run on the real data folder; the user,
  2026-09-28), always with `open -n` on macOS, and chooses the instance it launched: the new one carrying the
  token it put in the launch's environment (`ORCAMCP_LAUNCH_ID`, a UUID), whatever wrapper `ORCAMCP_APP_PATH`
  is (a script exec'ing `systemd-run --scope`, `nice`, the AppImage's `AppRun`: the instance names the binary it
  runs, never the wrapper, so matching the path adopted nothing, 2026-09-30); for an OrcaMCP older than
  2.5.0.8, which records no token, a new one running that program. Never another program's window, another
  session's launch or a window the user opened that came up meanwhile (an installed OrcaMCP older than 2.5.0.6,
  which cannot say what it runs, is taken when it newly answers on 13618). A launched process that ends with a
  failure before an instance answers (a missing locale) is reported at once with its status; one that ends
  with 0 is a wrapper that started the app in the background, and the wait goes on. An answer that is not a
  start says whether the process still runs (by pid: still loading, or a dialog waiting at startup) or exited,
  names the default data folder's log folder, and gives `list_instances` as the next step when it may still come
  up (`unanswered_launch`). Switching to an instance whose
  build lists other tools sends `notifications/tools/list_changed`; the same build keeps the list.
- **The data folder is shared, as upstream shares it**: two instances on one data folder each save
  `OrcaMCP.conf` (on idle, whenever it changed) and presets, and the last writer wins; there is one
  `last_backup_path`. Since upstream's `InstanceLock` (2026-10, #15861) no write is torn and no reader sees a
  half-written preset, but a whole save still replaces the other instance's. The registry writes nothing there. The second instance shows a notification naming
  the other, and `list_instances` marks them `shares_data_dir_with`.

### Upstream's own MCP server

Since 2026-12 (#17819, SoftFever's feature/mcp work) upstream ships an MCP server of its own, in `src/slic3r/GUI/Mcp`
(its tools in `Mcp/Tools`, the Design tab's among them; the operations they share with the GUI in
`src/slic3r/GUI/Operations`, `Ops::`; a client script in `tools/mcp/orca_mcp.py`). It is off by default and turned on in
Preferences. The two servers coexist (the user's choice, 2026-12-06, option B): OrcaMCP keeps 13618-13627 and its tools
unchanged, and upstream's default port moves to 13628 (`kDefaultPort` in `Mcp/McpOptions.hpp`, `DEFAULT_PORT` in
`tools/mcp/orca_mcp.py`), so turning it on never takes an OrcaMCP port (item CK). A client connects to either, not both
through one bridge: ours through `orcamcp-bridge.py` or `/mcp` on 13618-13627, upstream's on 13628 with its token.

---

## Code Style Standards

- **Single Responsibility:** Each method has one clear purpose
- **DRY:** Validation logic is centralized
- **Clean Code:** Methods are small, focused, and well-named
- **C++17 standard** with selective C++20 features
- **Naming:** PascalCase for classes, snake_case for functions/variables

---

## Known Limitations

1. **Export paths**: `export_gcode`, `export_3mf`, `export_stl` and `save_project` never open a file dialog (a modal would hang the MCP call); without a path they return an error / `cancelled`
2. **Slicing progress**: `get_slicing_status`'s per-plate `percent` and `stage` stand still while another job (an arrange, an orient) runs: the GUI drops progress updates then (`Plater::priv::on_slicing_update`)
3. **Threading**: Long operations may cause HTTP timeouts (120s default)
4. **Quitting**: a tool call waiting for the GUI when the app quits gets -32002 and was not run; one
   blocked on the network gets its tool error ("Request cancelled", "Printer discovery was
   cancelled") within about a second. `quit_app` itself is served after the call ahead of it on the
   one HTTP thread, e.g. a `discover_printers` runs out its timeout first. The same for a `bake_texture_displacement` or
   `prepare_texture_mesh` running: a `quit_app` sent behind it waits until the bake stops at its own wait cap, while a
   quit from the app's window stops it at once (the bake asks the quit's cancel check from inside every stage). A Bambu cloud sign-in
   callback in flight is not cancellable (the network plugin's own calls); if it still runs 5 s into
   the quit, the process ends there, without its teardown (the config is saved first). A quit,
   `new_project` or `load_project` during a slice first waits for the slice to cancel (upstream's
   `BackgroundSlicingProcess::stop`): usually well under a second, but organic tree supports check
   for a cancel only between phases, and on the -O0 dev build one wait took 47 s
5. **Local only**: the MCP server listens on 127.0.0.1; it cannot be reached from another machine
6. **Mesh repair time**: `repair_mesh` applies nothing when its repair takes longer than the call may
   wait (a little under the bridge's `ORCAMCP_TIMEOUT`); a larger mesh needs a larger timeout, or
   `volume_id` one volume at a time. CGAL is header-only, so the -O0 dev build runs it unoptimised
7. **Several instances**: at most ten run with MCP (ports 13618-13627); an eleventh runs without it, and
   its cloud sign-in cannot receive its callback. Instances on one data folder overwrite each other's
   settings and presets as they save them (upstream behaviour; the second instance warns). An OrcaMCP
   2.5.0.5 or older started after a newer one still binds `*:13618` beside it: this machine's connections
   reach the newer one, and the older one cannot be listed. Upgrade it

---

## Windows Compatibility

### Path Handling

The bridge script automatically normalizes file paths on Windows. Both forward slashes and backslashes work:

```python
# Both of these work on Windows:
load_model(file_path="C:/Models/benchy.stl")
load_model(file_path="C:\\Models\\benchy.stl")
```

Path normalization is applied to: `file_path`, `output_path`, `path` parameters.

### Executable Location

On Windows, OrcaMCP installs to:
- `C:\Program Files\OrcaMCP\orca-mcp.exe`

The installer lets the user choose another folder, and records the one chosen as the default value of
`Software\OrcaMCP\OrcaMCP` (CPack's NSIS template: HKLM, in the 32-bit view, for all users; HKCU for one
user). The bridge's `start_orca` launches `orca-mcp.exe` in each folder recorded there, then the first of
these that exists (and only these: never a build in a source folder, which would run on the real data
folder; until 2026-11-18 it looked in these only, and an install anywhere else was never found):
- `%ProgramFiles%\OrcaMCP\orca-mcp.exe`
- `%ProgramFiles(x86)%\OrcaMCP\orca-mcp.exe`
- `%LOCALAPPDATA%\Programs\OrcaMCP\orca-mcp.exe`

On macOS `/Applications/OrcaMCP.app` or `~/Applications/OrcaMCP.app`; on Linux `orca-mcp` in `/usr/bin`,
`/usr/local/bin`, `~/.local/bin` or `/opt/OrcaMCP/bin` (until 2.5.0.8 the bridge looked for `orcamcp`, and so found
no install). `ORCAMCP_APP_PATH` overrides all of them: set it to launch a test
build, and give that build its own data folder.

---

## Dialog Suppression for Automation

MCP operations automatically suppress GUI dialogs that would block automation. Instead of showing modal dialogs, messages are captured and returned in the response.

### How It Works

When `load_model`, `load_project`, or `new_project` is called:
1. Dialog suppression is enabled
2. The operation is performed
3. Any dialogs that would have appeared are captured
4. Suppression is disabled
5. Messages are returned in `info_messages` array

### Response Format

```json
{
  "status": "success",
  "file": "C:\\Models\\old_project.3mf",
  "info_messages": [
    "Load 3MF: The 3MF file was generated by an old OrcaSlicer version, loading geometry data only."
  ],
  "active_warnings": {"count": 0, "warnings": []}
}
```

### Auto-Handled Dialogs

Every captured prompt that offered a choice (Yes, No or Cancel buttons) ends with the answer it was
given: `"<prompt> (auto-answered <answer>)"`. OK-only notices are captured as they are.

| Dialog Type | Default Action |
|-------------|----------------|
| Info dialogs (OK only) | Auto-OK, message captured |
| Yes/No dialogs (`MsgDialog`) | Auto-YES, `(auto-answered Yes)` |
| Warning dialogs | Auto-OK, message captured |
| 3MF version warnings | Auto-OK, message captured |
| Object too large/small | Auto-YES (scale to fit). `load_model`'s `loaded_objects` shows the resulting scale |
| "Several objects at multiple heights: load as a single object with multiple parts?" (`Plater.cpp`, `MCP_PROMPT_MULTIPART`) | Answered by `load_model`'s `multipart`: `merge` (default) = Yes, `separate` = No. The message names the other value: `(auto-answered Yes; pass multipart: "separate" to keep them as separate objects)` |
| "Project has unsaved changes, save before continuing?" (Yes/No/Cancel, `Plater::close_with_confirm`) | Auto-NO: continue without saving (discard), `(auto-answered No: continued without saving)`. Answering Yes would open a modal file dialog and hang the MCP call. |
| `UnsavedChangesDialog` (modified presets on new/load project, preset switch) | Discard the preset changes; the message names up to eight changed keys, `(auto-answered Discard: the changes were lost)` |
| `ProjectDropDialog` (project load behaviour) | Never shown under MCP, whatever `project_load_behaviour` says and whether the scene is empty: `load_model` always imports a 3MF as geometry only (no presets applied, no scene reset, no rename; decided by `OrcaMCP::choose_3mf_load`). `load_project` opens a 3MF as a project. |
| Native file dialogs (`wxFileDialog` via `Plater::priv::get_export_file`) | Never opened: answered with the call's file path when it set one (`export_stl`), else `auto-answered Cancel`. `save_project` without a name returns an error asking for `output_path`; `export_gcode` / `export_3mf` / `export_stl` without `output_path` return an error asking for a path. |
| Native file and folder dialogs that read the call's path (`mcp_answer_path_dialog`, `GUI.cpp`): the model chooser of `GUI_App::import_model` (the object list's Load… of a part or modifier), "Save Sliced file as" (`Plater::export_gcode_3mf`), `export_stl`'s "Choose a directory", Reload from disk's "Please select a file" for a source that moved (answered once), Replace 3D file's "Select a new file", Replace all with 3D files' "Select folder to replace from" | Never opened. The tool sets the path on its guard (`answer_file` / `answer_files` / `answer_folder`) and the dialog gets it: `"<dialog title> (auto-answered <path>)"`. With no answer set it is cancelled (`auto-answered Cancel`). `add_volume`'s `file_path` answers the model chooser, `export_gcode`'s `.gcode.3mf` `output_path` the sliced file's, `export_stl`'s `output_path` its file or folder, `reload_from_disk`'s `file_path` the locate dialog (a different file name is then Reload from disk's "Do you want to replace it?", answered Yes), `replace_volume_with_file`'s `file_path` / `folder` the replace's |
| Archive contents picker (`FileArchiveDialog`, loading a .zip) | Not opened; the ZIP is not imported (`auto-answered Cancel`), and `load_model` returns an error |
| `StepMeshDialog` (STEP/STP import tessellation) | Not opened; imported with the configured linear/angle deflection, which the message states. The same for a part or modifier loaded from a STEP file (`add_volume`, `ObjectList::load_modifier`) |
| Geometry import options (`ImportDialog`: AMF, CAD 3MF; STEP's options sit in its mesh dialog) and "Unsupported characters in names" (`GeometryImportDialog.cpp`) | Not opened: the options the user saved answer them, as for a silent load (`mcp_answer_geometry_import_options`, item CF), and `info_messages` names them: `"AMF geometry import options (auto-answered the saved options: keep original names yes, ...)"` |
| `PrimitiveSizeDialog` (adding a cube, cylinder, ... as a part or modifier) | Never opened: `add_volume` adds the primitive at its built-in default size (`load_generic_subobject`'s `interactive: false`) |
| "Plugin Not Identified" (OK/Cancel, `confirm_save_with_unresolved_plugins`, before a project or preset save) | Auto-OK ("Save anyway"): the save goes on without the unresolved plugin references, and the warning is in `info_messages` |
| A plugin's permission request (`PermissionDialog`, `PluginAuditManager.cpp`) | **Denied**, never auto-Yes: a security prompt is the user's (item CE). `info_messages` names the request and the Plugins dialog's Permissions tab, where the user grants it |
| "Object with floating parts was detected: Disable Auto-Drop to preserve Z positioning?" (`Plater::priv::split_object`, `MCP_PROMPT_SPLIT_FLOATING`) | Answered by `split_object`'s `keep_height`: true (default) = Yes, the pieces keep their height; false = No, they drop onto the bed. The message names the other value |
| The object list's "Add Modifier" tip (`TipsDialog`, after a primitive is added) | Answered Cancel by the `DPIDialog` fallback below; `add_volume` leaves it out of `info_messages`, since it only tells a user to switch the sidebar |
| "Spiral mode only works when ... Change these settings automatically?" (`ConfigManipulation::show_spiral_mode_settings_dialog`, a plate's Enable in `PartPlate::set_spiral_vase_mode`) | Opened only by `set_plate_settings`' `spiral_vase: "on"`, which is that Yes: auto-answered Yes (`MsgDialog`), and every object on the plate gets the vase settings (`vase_settings_applied`). Its No cancels the vase, so no argument asks for it. The OK-only form, for an object moved onto a vase plate, is captured as a notice |
| "The target mixed filament uses this physical filament as a component. ... Continue?" (native `wxMessageBox` in `Sidebar::change_filament`, a slot's Merge with; `MCP_PROMPT_MERGE_INTO_MIX`) | Never opened: answered at its call site, Cancel unless the tool chose OK -- `delete_filament_slot`'s `allow_breaking_mix: true`, which refuses the merge before the app without it (probe AP) |
| "Set number of instances" (`wxGetNumberFromUser`, native, in `Plater::set_number_of_copies`), the plate settings dialog (`PlateSettingsDialog`) and the plate name editor (`PlateNameEditDialog`) | Never opened: `set_instance_count` and `set_plate_settings` take their values and run what their OK runs |
| `TextureImportDialog` (textured or vertex-coloured OBJ, GLB, GLTF, FBX) | Not opened; imported as plain geometry, colours not mapped (`auto-answered Skip`) |
| "Connected printer is X. Sync the printer information and switch the preset?" (`TipsDialog`, project load with a mismatched Bambu printer connected) | Auto-NO: the printer preset is not switched |
| Any other `DPIDialog` modal (the fallback in `DPIAware::ShowModal`, `GUI_Utils.hpp`) | Not opened: answers Cancel, `"<dialog title> was suppressed (auto-answered Cancel)"`. The rows above answer their dialogs first, so this only catches a modal nobody handled |
| Error dialogs from `GUI::show_error` (`ErrorDialog`, "OrcaMCP error": a load that fails -- an STL the reader cannot parse, G-code that will not process, an invalid 3MF configuration -- or "Another export job is running.") | Never opened. `show_error` defers its dialog with `CallAfter`, so it used to open after the tool call had returned and suppression was over: a modal nobody answers. Under suppression on the GUI thread the text is captured as an error (`add_mcp_suppressed_error`): `export_gcode` fails with it (`message` and `error_messages`); `load_model`, `load_project` and `new_project` fail with it only when they changed nothing, and otherwise succeed and list it in `error_messages` (`OrcaMCP::load_answer`: a load that added objects must not read as failed, or an agent loads it again); every other tool lists it in `info_messages`. The invalid-G-code `MessageDialog` of a G-code load is tagged `set_mcp_error()` and counts the same way |
| Startup "Previously unsaved items have been detected. Restore them?" prompt (`EVT_RESTORE_PROJECT`, after a crash) | **Not suppressed**: no MCP call is in flight at startup, so it waits for the user, and every tool call runs underneath it (`get_scene_info`'s `open_dialogs` and an `OpenDialog` active warning show it). `restore_unsaved_items` gives it its Yes or No (`RestorePromptOpen`'s `answer`, the dialog's `EndModal`): the handler loads or deletes the backup under a suppression guard once the call's work has returned, and the call waits for it on the HTTP thread (`take_agent_restore`). `quit_app` closes it unanswered (as No) and the backup is kept, so the next launch asks again; `quit_app` with `discard_changes: false` refuses and names it. While it waits, `new_project` and `load_project` are refused: they would point `last_backup_path` at the new project's backup, and the one it offers would never be offered again |
| Send-to-printer (`send_to_printer`) | **Bambu:** the `SelectMachineDialog` is scheduled with `CallAfter` and the tool returns `dialog_opened`; the user drives it. **Print hosts (Flashforge, Moonraker, OctoPrint, …):** by default (`direct: true`) there is **no dialog** — the tool uploads the sliced plate and, because `start_print` also defaults to true, **starts the print**. It returns `queued`. Pass `start_print: false` to upload only, or `direct: false` to open the print-host dialog instead. Never call it to "look at the dialog": on 2026-09-18 that started a 7 h print. |

### Implementation

Dialog suppression is implemented in:
- `GUI.hpp/cpp`: `set_mcp_dialog_suppression()`, `is_mcp_dialog_suppression_enabled()`,
  `add_mcp_suppressed_answer()` (the `(auto-answered …)` format every site uses), the per-prompt
  answers (`set_mcp_prompt_answer()`, `mcp_answer_for()`), and the per-call file and folder answers
  (`set_mcp_path_answer()`, `mcp_answer_path_dialog()`)
- Native file and folder dialogs: the call site asks `mcp_answer_path_dialog(title, McpPathDialog::file`
  or `folder, paths)` first; when it returns true (suppression is on) it uses `paths` -- the path the
  tool set with `McpDialogSuppressionGuard::answer_file()`, `answer_files()` or `answer_folder()`, or
  none, which is Cancel -- and never opens its dialog. The answers last until the outermost guard ends.
  A file answer never answers a folder dialog, nor the reverse. Wired at `GUI_App::import_model`,
  `Plater::export_gcode_3mf`, `Plater::export_stl`'s folder dialog, `Plater::priv::get_export_file`,
  `reload_from_disk`'s locate dialog (which takes the answer once), `replace_with_stl` and
  `replace_all_with_stl`; a new native dialog on an MCP path needs only its call site
- `MsgDialog.cpp`: `ShowModal()` override checks suppression flag; a dialog tagged with
  `set_mcp_prompt_key()` takes the answer the tool set with `McpDialogSuppressionGuard::answer_prompt()`,
  and records that it was asked (`record_mcp_prompt_asked`; the tool reads `prompt_asked(key)`, never the
  prompt's text, which is translated); one tagged `set_mcp_error()` is recorded as an error
- `GUI.cpp`: `show_error()` captures its text under suppression instead of deferring the dialog
  (`mcp_captures_error()`); the guard reads the errors apart (`errors()`, `notices()`, `fail_on_errors()`)
- `UnsavedChangesDialog.cpp`: `ShowModal()` discards preset changes under suppression
- `Plater.cpp`: `close_with_confirm()`, `determine_load_type()`, `priv::get_export_file()`, `preview_zip_archive()`, `mcp_skip_step_mesh_dialog()`, `priv::run_textured_mesh_import_dialog()` and the sync-printer `TipsDialog` in `priv::load_files()` check the flag before opening a modal
- `OrcaMCPServer.cpp` / `OrcaMCPPrinterTools.cpp`: endpoints scope suppression with the RAII
  `McpDialogSuppressionGuard` (`OrcaMCPCommon.hpp`), which is nest-safe and restores the previous
  state even if the handler throws. Never call `set_mcp_dialog_suppression()` directly.

A modal opened inside `run_on_main_thread` blocks the GUI thread forever and the MCP call never
returns. `DPIDialog` subclasses that no handler answers fall back to Cancel in `DPIAware::ShowModal`
(`mcp_skip_unhandled_modal()`, `GUI.cpp`); give a dialog its own handler when Cancel is the wrong
answer or the agent needs more than the title. Dialogs that derive from `wxDialog` directly (21 classes,
e.g. `FilamentMapDialog`) and native ones (`wxFileDialog`/`wxDirDialog`/`wxMessageBox`) bypass both
`MsgDialog::ShowModal` and the fallback, so each must check `is_mcp_dialog_suppression_enabled()` at
its call site.

### Naming the Project ("export_3mf is this API's Save")

`export_3mf`, `save_project` and `load_project` all name the project (`Plater::set_project_filename`), because a
nameless project cannot be saved from MCP at all (naming it needs a file dialog). Naming it is not
cosmetic: it retitles the window, adds the path to Recent Projects, and makes both `save_project`
and a Cmd-S in the GUI overwrite that file. `export_3mf` and `save_project` save through the GUI's own Save
steps (`Plater::save_project_as`, probe BK): the name only once the file is written, then the project marked
saved.

So the API's verbs map to the GUI's like this:

| MCP tool | GUI equivalent |
|----------|----------------|
| `export_3mf` with `output_path` | Save As (writes the file **and** names the project) |
| `save_project` with no `output_path` | Save (in place; error if the project has no name yet) |
| `save_project` with `output_path` | Save As |
| `load_project` | Open (the project takes the opened file's name) |
| `load_model` of a model file (a 3MF included) | Import (never names the project) |
| `load_model` of a `.gcode` or `.gcode.3mf`, onto an empty scene | Open as a G-code preview (the project takes the file's name); refused onto a scene with objects |

Each of those responses carries `"project_renamed_to": <path>` and an `info_messages` line whenever
the call changed the project's name, so an agent never has to guess which file a later
`save_project` will overwrite. Until 2026-09-26 a `load_model` of a 3MF onto an empty scene opened
it as a project and renamed it silently, and a later `save_project {}` overwrote the user's file.

### Endpoints with Dialog Suppression

| Category | Endpoints |
|----------|-----------|
| File Operations | `load_model`, `load_project`, `new_project`, `save_project`, `export_gcode`, `export_3mf` |
| Preset Management | `select_preset`, `apply_config`, `clone_preset`, `save_preset`, `delete_preset`, `reset_preset` |
| Presets not installed | `install_presets` (its reload of every preset can raise an error dialog; the wizard's own windows are never opened) |
| Filament slots | `add_filament_slot`, `delete_filament_slot` (the app's slot delete can ask about a merge into a mix, and re-select the Filament settings, which asks about unsaved changes -- refused before that) |
| Parts and mesh edits | `split_object`, `add_primitive_object`, `add_volume`, `set_volume_type`, `assemble_objects`, `merge_parts`, `invalidate_cut_info`, `delete_object`, `repair_mesh`, `reload_from_disk`, `replace_volume_with_file` (the object list's actions they run can prompt: a floating piece, a cut piece's delete, a file to load, a file that moved, a file of several parts) |
| Texture displacement | `set_texture_displacement` (reads an image file; a bad file is silent in the wx log), `set_texture_unwrap`, `bake_texture_displacement`, `prepare_texture_mesh`, and `paint_object` / `clear_object_paint` with `mode: texture` (they close an open texture or paint panel first, which can take its own undo step; no dialog is ever shown by the bake or prepare apply steps) |
| Slicing & Printing | `slice_all`, `get_slicing_status`, `get_print_estimate`, `export_gcode`, `send_to_printer` (the first four, and `get_scene_info` for the current plate's `print_order`, apply a settings change the slicer has not taken in yet, and that update can raise an error dialog: `OrcaMCP::apply_pending_update` takes the caller's open guard) |

Error messages that would have been shown in dialogs are captured and returned in the response as `error_messages` (for failures) or `info_messages` (for non-critical information). A tool that assembles `info_messages` itself from `messages()` lists the errors there too; `report()` and `notices()` keep them apart.

---

## Active Warnings

Most tool responses include an `active_warnings` section that exposes OrcaSlicer's notification system. This helps AI agents detect and respond to issues like G-code conflicts, missing supports, or slicing errors.

```json
{
  "status": "success",
  "active_warnings": {
    "count": 1,
    "warnings": [
      {
        "level": "serious_warning",
        "message": "Conflicts of G-code paths have been found...",
        "type": "GcodeOverlap"
      }
    ]
  }
}
```

**Warning levels:** `warning`, `serious_warning`, `error`

While the app shows a dialog that waits for the user (the startup restore prompt, one the user
opened, a system file chooser or alert), every response's `active_warnings` also carries a `warning`
of type `OpenDialog` naming it (`open_dialog_warning`, `OrcaMCPQuit.cpp`); `get_scene_info` lists the
titles in `open_dialogs`. A `quit_app` that could not close a dialog within 10 s leaves an `error` of
type `QuitFailed` there until the next `quit_app`: the app is still running, its changes kept. A Slice
All run that stopped early because another job (an arrange, an orient) was running leaves a `warning` of
type `SliceAllEndedEarly` naming the plate, until the next slice, plate-list change or project. While the
selected printer is the app's built-in default (no printer installed, as on a new data folder, where an agent's
launch shows no setup wizard), a `serious_warning` of type `NoPrinter` comes first in every response's list,
saying how to install and select one (`no_printer_message`, `OrcaMCPSliceProgress.hpp`). A
slice the plate list's safety net cancelled (see probe P) is told once, as a `warning` of type
`SliceCancelled` naming the path that freed its plate.

The object list's mesh warning icon (open edges, or repairs a 3MF recorded) is scene state that stays
until the mesh is repaired (`repair_mesh`; recorded repairs on a closed mesh stay even then), so it is
**not** in every tool's `active_warnings`: a permanent entry there would keep `count` above 0 on every
call, `get_slicing_status`'s polls included. It is reported where objects
are: each object entry's `mesh_warning` / `mesh_warning_reason` (`get_scene_info`, `load_model`'s
`loaded_objects`), and `get_mesh_health`. Only `get_scene_info` (every flagged object) and `load_model`
(the flagged objects it added) also add a `warning` of type `MeshErrors`, with `object_id`,
`object_name` and a `message` that gives the list's reason and what an agent can do -- `repair_mesh
{object_id: N}` for open edges, and that slicing closes each layer's outline across gaps of up to 2 mm
-- in place of the GUI tooltip's "Click the icon to repair model object", which `get_mesh_health`'s
`tooltip` leaves out too (`mesh_error_warnings`, `mesh_warning_tooltip`, `OrcaMCPMeshHealth.cpp`). Never a GUI button: no tool text, next step or instruction sends the agent,
or through it the user, to a button (a security prompt is the only exception); what a user can do, an
agent must be able to do. "MCP cannot repair a mesh: the GUI's repair is not exposed" was read as "no
repair exists", and an agent told a user repair works only on Windows; the object list's Repair
(`ObjectList::fix_through_cgal`, CGAL) runs on every platform.

**Endpoints with active_warnings:** `get_scene_info`, `slice_all`, `get_slicing_status`, `get_print_estimate`, `load_model`, `arrange_objects`, `auto_orient`, all transform tools, `repair_mesh`, `bake_texture_displacement`, `prepare_texture_mesh`, `add_primitive_object`, `order_objects`, `set_plate_settings`, `undo`, `redo`

The `count` field is always present (even when 0) to help confirm issues have been resolved.

---

## Environment Variables (Bridge Script)

| Variable | Default | Description |
|----------|---------|-------------|
| `ORCAMCP_HOST` | `127.0.0.1` | Where the bridge looks for an instance before it has chosen one. The app listens on 127.0.0.1 only, so this is `127.0.0.1` or `localhost`; another machine cannot reach it. A chosen instance is always addressed at 127.0.0.1 |
| `ORCAMCP_PORT` | (unset: `13618`) | Set: the session uses the instance on this port and only that one, even with several running; with nothing there a call answers "No OrcaMCP answers on port N" and no other instance is used. Unset: the only running instance is used, and an OrcaMCP older than 2.5.0.6 is looked for on 13618. `select_instance` changes it either way |
| `ORCAMCP_INSTANCES_DIR` | `~/.orcamcp/instances` | Read by the app and the bridge: where each instance publishes its entry. For tests |
| `ORCAMCP_TIMEOUT` | `120` | Request timeout in seconds. It also bounds how long a tool waits for its arrange or orient: the bridge sends `wait_for_slice`'s cap with every tool call, as `params._meta["orcamcp/wait_cap_s"]` (see "Waiting for a UI job") |
| `ORCAMCP_DEBUG` | (unset) | Enable debug logging to stderr |
| `ORCAMCP_SKIP_CLOUD_LOGIN` | (set by `start_orca`) | App-side: marks an agent launch (`GUI::is_agent_launch()`), so startup waits on nothing a person must answer. It skips the Orca cloud silent sign-in, which reads the keychain synchronously on the GUI thread (on macOS a permission prompt per freshly built binary), and the recent-project thumbnails, which open every recent 3MF on the GUI thread (for projects in `~/Documents`, a macOS privacy prompt per fresh binary). Home then shows the projects listed before the launch without thumbnails; projects saved or opened during the session get theirs. Either prompt, unanswered, blocks the app before the MCP server starts. Nor does it show a startup dialog (`GUI::agent_launch_leaves_out`, which logs each it leaves out): the Linux build's "use system SSL certificate ... Do you want to continue?" (taken as its Yes), the network plugin download dialog (both before the MCP server starts), the setup wizard (`install_presets` installs printers), the startup check for a newer OrcaMCP, the notice that profile syncing moved to Orca Cloud, and the missing-locale error, after which the app closes as before. Set it yourself when launching the app for an agent. |
| `ORCAMCP_LAUNCH_ID` | (set by `start_orca`) | App-side: the token the instance records as `launch_id` in its registry entry, by which `start_orca` knows the instance it launched through any wrapper. Read once, then cleared from the app's environment |
| `SSL_CERT_FILE` | (set by `start_orca` on Linux when unset) | The system's CA bundle, the first of the Linux build's own list (`CA_BUNDLES`, `Http.cpp`) that exists: an OrcaMCP older than 2.5.0.8 asks about it before its MCP server starts, even on an agent's launch. One already set is kept |

---

## Upstream Compatibility Notes

This fork includes a fix for loading 3MF files from other slicers. The fix is in `src/libslic3r/PrintConfig.cpp` in `extend_extruder_variant()` - adds null checks for config options that may not exist in older 3MF files.

---

## Syncing with Upstream OrcaSlicer

This fork tracks `SoftFever/OrcaSlicer` as `upstream`. To incorporate upstream updates:

### Branch Strategy

```
upstream/main (OrcaSlicer)
      │
      ▼
    main  ──────► keeps in sync with OrcaSlicer
      │
      ▼
    mcp   ──────► MCP work + upstream updates (default branch)
```

### Sync Commands

```bash
# 1. Fetch latest from upstream
git fetch upstream

# 2. Update local main branch
git checkout main
git merge upstream/main

# 3. Merge upstream changes into mcp branch
git checkout mcp
git merge main
# (resolve any conflicts if needed)

# 4. Push updated branches
git push origin main
git push origin mcp
```

Before that push, bump the external regression suite's pin (`test_repo_sha` in `.github/workflows/build_orca.yml`) to
the `OrcaSlicer/orca-test-repo` revision upstream's green Build all of the merged commit used (upstream clones its
HEAD: the newest commit older than that run's "Run external slicer regression tests" step). The old pin expects the
old behaviour and fails the Linux job on code that now matches upstream (2026-10-23: three cases).

### Every sync: review the change list for MCP tools to add, update or remove

Full agentic parity means every new GUI capability upstream ships is an MCP gap until a tool covers it. At every
sync, after the merge and the probes, review the upstream commits since the last merged one (`git log --no-merges
<last-merged>..upstream/main`) with three agents in parallel, each read-only and each given this project's tool table:

1. **GUI** (`src/slic3r/GUI`, excluding the Design tab, plus `src/slic3r/plugin` and `resources/web`): new user-facing
   capabilities (gizmos, menu actions, plate options, export formats, dialogs) with their entry points; upstream
   changes to functions, dialogs or behaviour our tools call or mirror (grep `src/slic3r/GUI/OrcaMCP` for each symbol
   touched); deleted features a tool relies on; new modal dialogs an MCP call or an agent launch could meet.
2. **libslic3r** (excluding CAD): new, renamed and removed config keys (diff `PrintConfig.{cpp,hpp}` and `Preset.cpp`),
   new paint types, extrusion roles and model features, and whether the generic tools (`apply_config`,
   `set_object_config`, `paint_object`) already cover them or a schema, enum or feature table must change; slicing
   changes that alter what our tools report (estimates, layer counts, the G-code check, the prime tower).
3. **Printers, network and CI** (`src/slic3r/Utils`, printer agents, `HttpServer`, `.github/workflows`, `deps`): new
   print hosts and printer controls, interface changes our printer agents must follow, collisions with carried
   fixes, and what a merge must preserve in the workflows.

Each reports new capabilities (with a suggested tool or argument and a size), changes that break or alter existing
tools, and removals. Then report to the user, before writing any tool:

- **Each major new feature first, in its own short paragraph:** what a user can now do, what the MCP work is, its
  effort, and a recommendation (do it, later, or skip). Never bury one as a line in a list: in 2026-10 texture
  displacement, the sync's largest feature, was listed three times among a dozen items and the user missed it.
- **Then the smaller gaps,** one plain sentence each on what it is.
- **Effort estimates on request:** hours of agent work, tests, docs and a live check included, CI not.

The 2026-10-22 sync's review, done this way, is the model: `docs/superpowers/plans/2026-10-23-batch1-fixall-drop-exclusion.md`
came out of it.

### One-Liner for Quick Sync

```bash
git fetch upstream && git checkout main && git merge upstream/main && git checkout mcp && git merge main && git push origin main mcp
```

### Carried upstream fixes — re-check at every major upstream release

Decided 2026-09-18: this fork does **not** send its fixes upstream (judged not worth the effort).
We carry them, and drop each one the moment upstream fixes it, so the conflict set shrinks anyway.
At every major upstream release, as part of the sync, run these probes against `upstream/main`.
A non-zero / "yes" means upstream still has the bug: keep our patch. A zero / "no" means upstream
fixed it: take upstream's version in the merge and re-verify ours is gone. Add a probe whenever a
new fork-only fix lands in an upstream file.

```bash
U(){ git show "upstream/main:$1"; }
echo "B ~GLCanvas3D calls reset_volumes (f599bda795):                  $(U src/slic3r/GUI/GLCanvas3D.cpp | awk '/^GLCanvas3D::~GLCanvas3D/{f=1} f&&/reset_volumes/{print "yes"; exit} f&&/^}/{print "no"; exit}')"
echo "F error panel: Wrap( without Layout() (f5ff97bfa1):             $(U src/slic3r/GUI/SelectMachine.cpp | grep -c 'Wrap(') Wrap / $(U src/slic3r/GUI/SelectMachine.cpp | grep -A3 'Wrap(' | grep -c 'Layout()') Layout"
echo "G dead [this] capture CameraPopup (merge 476df4364e):            $(U src/slic3r/GUI/CameraPopup.cpp | grep -c 'Bind(wxEVT_TOGGLEBUTTON, \[this\](wxCommandEvent &e)')"
echo "H dead [this] capture StatusPanel (merge 476df4364e):            $(U src/slic3r/GUI/StatusPanel.cpp | grep -c 'm_bmToggleBtn_timelapse->Bind(wxEVT_TOGGLEBUTTON, \[this\]')"
echo "I extruder-count mismatch in the Send dialog (reported upstream): $(gh issue view 15758 -R OrcaSlicer/OrcaSlicer --json state -q .state 2>/dev/null || echo unknown)"
echo "J startup reads recent-project thumbnails on the GUI thread (rel2506/02): $(U src/slic3r/GUI/MainFrame.cpp | awk '/FileHistory::LoadThumbnails\(\)$/{f=1} f&&/parallel_for/{print "yes"; exit} f&&/^}/{print "no"; exit}')"
echo "K Flashforge host ip:port keeps its port in the URL (rel2506/04):   $(U src/slic3r/Utils/Flashforge.cpp | grep -c 'const auto slash_pos = host.find')"
echo "L Flashforge local API: no retry, failure log or next step (rel2506/04; 0 = bug): $(U src/slic3r/Utils/Flashforge.cpp | grep -c 'run_with_retry')"
echo "M HttpServer::stop cuts a reply still being written (rel2506/04b): $(U src/slic3r/GUI/HttpServer.cpp | awk '/^void HttpServer::stop/{f=1} f&&/stop_all\(\)/{print "yes"; exit} f&&/^}/{print "no"; exit}')"
echo "N HttpServer listens on every interface (rel2506/04b):             $(U src/slic3r/GUI/HttpServer.hpp | grep -c 'acceptor(io_service, {boost::asio::ip::tcp::v4()')"
echo "R HttpServer serves a request without reading its Origin (rel2506/04b): $( { U src/slic3r/GUI/HttpServer.hpp; U src/slic3r/GUI/HttpServer.cpp; } | grep -qi '"origin"' && echo no || echo yes)"
echo "P a Print the slice uses is freed unchecked / init() reuses print indices / a completion credits the current plate as posted (upstream issue #15990; rel2506/04c): $(U src/slic3r/GUI/PartPlate.cpp | awk '/^int PartPlateList::destroy_print\(int/{f=1} f&&/before_free|stop/{print "no"; exit} f&&/delete it->second/{print "yes"; exit}') / $(U src/slic3r/GUI/PartPlate.cpp | awk '/^void PartPlateList::init\(\)/{f=1} f&&/m_print_index = 0;/{print "yes"; exit} f&&/^}/{print "no"; exit}') / $(U src/slic3r/GUI/Plater.cpp | grep -c 'get_current_plate()->update_slice_result_valid_state(slice_valid)')"
echo "Q restore prompt closed by a quit deletes the backup (rel2506/04c):  $(U src/slic3r/GUI/Plater.cpp | awk '/EVT_RESTORE_PROJECT, \[this/{f=1} f&&/closing_dialogs_to_quit|wxID_ABORT/{print "no"; exit} f&&/remove_all\(last\)/{print "yes"; exit}')"
echo "S the logout handler ends dialogs with wxID_ABORT (rel2506/04c):    $(U src/slic3r/GUI/GUI_App.cpp | grep -c 'EndModal(wxID_ABORT)')"
echo "V the object list's mesh-error text lives inside ObjectList / its first icon reads mesh().stats() / ObjectList::get_repaired_errors_count exists (rel2506/05): $(U src/slic3r/GUI/GUI_ObjectList.cpp | awk '/^MeshErrorsInfo ObjectList::get_mesh_errors_info\(const int obj_idx/{f=1} f&&/_L_PLURAL/{print "yes"; exit} f&&/^}/{print "no"; exit}') / $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -c 'get_warning_icon_name(model_object->mesh().stats())') / $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -c '^int ObjectList::get_repaired_errors_count')"
echo "X upstream's slic3rutils tests get no Windows-first force-include (rel2506/ci-fixes; 0 = bug): $(U tests/slic3rutils/CMakeLists.txt | grep -c 'win_platform.hpp')"
echo "Y the processor reads print_z only from Bambu's Z tag / the G-code check and / the filament grouping take an unset extruder height for 0 mm / the height message indexes a 2-name list / the G-code check takes a printable_height of 0 for 0 mm / the Type 1 tower takes an unset extruder height for 0 mm (rel2506/07b): $(U src/libslic3r/GCode/GCodeProcessor.cpp | grep -c 'if (boost::starts_with(comment, " Z_HEIGHT:")) {') / $(U src/libslic3r/GCode/GCodeProcessor.cpp | grep -c '(extruder_id < printable_heights.size()) && (iter->second.max_print_z > printable_heights\[extruder_id\])') / $(U src/libslic3r/PrintObject.cpp | awk '/double printable_height = printable_height_per_extruder\[extruder_id\];/{getline; print ($0 ~ /for \(/ ? "yes" : "no"); exit}') / $(U src/slic3r/GUI/GLCanvas3D.cpp | grep -c 'std::string extruder_name = extruder_name_list\[extruder_id-1\]') / $(U src/libslic3r/GCode/GCodeProcessor.cpp | grep 'max_print_z > plate_printable_height' | grep -vc 'is_height_limit') / $(U src/libslic3r/GCode/WipeTower.cpp | grep -c 'layer_id && layer_z > m_printable_height\[extruder_id\]')"
echo "Z reslice refuses on a validation failure a settings fix removed until the 0.5 s timer runs / show_error defers its dialog (rel2506/06b): $(U src/slic3r/GUI/Plater.cpp | grep -c 'process_completed_with_error, return directly') / $(U src/slic3r/GUI/GUI.cpp | awk '/^void show_error\(wxWindow\* parent, const wxString/{f=1} f&&/CallAfter/{print "yes"; exit} f&&/^}/{print "no"; exit}')"
echo "AA upstream's slicer reads a layer range's layer_height unchecked, and a file can carry a range without one (rel2506/06b): $(U src/libslic3r/Slicing.cpp | grep -c 'it_range->second.option("layer_height")->getFloat()')"
echo "AB Print::apply copies a new object name without invalidating the G-code (rel2506/06b): $(U src/libslic3r/PrintApply.cpp | awk '/model_object.name       = model_object_new.name;/{print (prev ~ /invalidate_step\(psGCodeExport\)/ ? "no" : "yes"); exit} {prev=$0}')"
echo "AC MCP's layer ranges and the object list's "Add height range" share their defaults through layer_range_defaults (upstream fixed the crash in db75a6dc37; a move: 0 = expected, keep ours): $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -c 'layer_range_defaults')"
echo "AE cancel_all leaves a job whose process has returned to finalize as not cancelled (0 = bug) / a late finalize runs in ~priv with Plater::p null (rel2506/07e): $(U src/slic3r/GUI/Jobs/BoostThreadWorker.hpp | grep -c 'cancel_all_count') / $(U src/slic3r/GUI/Plater.cpp | grep -c '^Plater::~Plater() = default;')"
echo "AF a cancelled or failed arrange keeps prepare_all's plates locked, its running flag and its notification (rel2506/07e): $(U src/slic3r/GUI/Jobs/ArrangeJob.cpp | awk '/^void ArrangeJob::finalize/{f=1} f&&/lock\(false\)|end_arrange_run/{print "no"; exit} f&&/if \(canceled \|\| eptr\)/{print "yes"; exit}')"
echo "AG an object added to the list puts every instance on its plate as new, so each copy re-applies a vase plate's object settings (upstream fixed the copies on no plate in 70b361c6e7; 1 = expected, keep ours, which places later copies only): $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -c 'list.notify_instance_update(obj_idx, i, true)')"
echo "AH the first slice waits for every TBB worker at once to name them (upstream issue #15988; rel2506/07g): $(U src/libslic3r/Thread.cpp | awk '/^void name_tbb_thread_pool_threads_set_locale/{f=1} f&&/cv\.wait\(/{print "yes"; exit} f&&/^}/{print "no"; exit}')"
echo "AI the Repair's worker changes the live object off the main thread / its snapshot is taken before its dialog / a cancel keeps the parts already repaired (1 = upstream's, d64e10f4dd; ours applies nothing) / ModelVolume has a hull setter (0 = no, keep ours) (rel2506/08b, ported to upstream's repair_mesh 2026-10-22, to Ops::fix_objects 2026-12-06): $(U src/slic3r/Utils/FixModelByCgal.cpp | awk '/std::thread\(/{f=1} f&&/->repair\(|->split\(|delete_volume|set_mesh\(/{print "yes"; d=1; exit} END{if(!d) print "no"}') / $(U src/slic3r/GUI/Operations/ObjectOps.cpp | awk '/^Outcome<FixedModels> fix_objects\(/{f=1} f&&/TakeSnapshot/{print "yes"; d=1; exit} f&&/repair_models\(/{print "no"; d=1; exit} END{if(!d) print "unknown"}') / $(U src/slic3r/GUI/Operations/ObjectOps.cpp | grep -c 'parts repaired before it keep their new mesh') / $(U src/libslic3r/Model.hpp | grep -c 'set_convex_hull')"
echo "AJ upstream's acceptor takes asio's SO_REUSEADDR on Windows, which lets a second process bind a port the first listens on (rel2506/09; 0 = bug): $( { U src/slic3r/GUI/HttpServer.hpp; U src/slic3r/GUI/HttpServer.cpp; } | grep -c 'EXCLUSIVEADDRUSE')"
echo "AK the primitive part's instance bake is inline in apply_object_instance_transfrom_to_all_volumes, which ours moves into bake_instance_transform_into_volumes (upstream fixed the copies that moved in 074be951e5; a move: 1 / 0 = expected, keep ours; 0 for the first = upstream changed that code): $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -c 'Skip instances without an assembly pose') / $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -c 'bake_instance_transform_into_volumes')"
echo "AL the object list's re-listing clears a copy of an object's row map / the maps stay under an object's index when it is deleted or moved (rel2506/11; 0 = bug for the second): $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -c 'for (auto item : ui_and_3d_volume_map)') / $(U src/slic3r/GUI/ObjectDataViewModel.cpp | grep -c 'ui_and_3d_volume_map')"
echo "AM the object list's instance delete / its delete of every instance but the first tell the plates nothing (rel2506/12; 0 = bug for the first): $(U src/slic3r/GUI/GUI_ObjectList.cpp | grep -A10 'else if (type == itInstance) {' | grep -c 'partplate_list') / $(U src/slic3r/GUI/GUI_ObjectList.cpp | awk '/^void ObjectList::del_instances_from_object/{f=1} f&&/partplate_list/{print "no"; exit} f&&/^}/{print "yes"; exit}')"
echo "AN a plate's spiral vase settings are worked out inside set_vase_mode_related_object_config, which MCP's set_plate_settings needs to report (upstream fixed the bug, issue #15995; a move: 0 = keep ours): $(U src/slic3r/GUI/PartPlate.cpp | grep -c 'vase_mode_object_config')"
echo "AO deleting a filament renumbers the model's and the print preset's feature filaments in a second pass after the object list's, which ours folds into one (upstream fixed the volume's support filament in 16cc702d8d; 1 = expected, keep ours without that call): $(U src/slic3r/GUI/Plater.cpp | grep -c 'remap_model_filament_configs(model, slots, true)')"
echo "AP the Merge with's mix warning is a native box no MCP call can answer (upstream resolves -2 itself since d64e10f4dd, merge_removes_component; a hook: 0 = expected, keep ours): $(U src/slic3r/GUI/Plater.cpp | grep -c 'MCP_PROMPT_MERGE_INTO_MIX')"
echo "AQ deleting a filament renumbers the support filaments in the plater's copy of the config only, not in the print preset the slicer reads (rel2506/13): $(U src/slic3r/GUI/Plater.cpp | awk '/^void Plater::on_filaments_delete/{f=1} f&&/prints\.get_edited_preset\(\)/{print "no"; d=1; exit} f&&/^}/{print "yes"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AR a mixed filament slot cannot be deleted while one physical slot is left (rel2506/13): $(U src/slic3r/GUI/Plater.cpp | awk '/^void Sidebar::delete_filament\(/{f=1} f&&/if \(p->combos_filament.size\(\) <= 1\) return;/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AS a merge install switches filament slot 1 to the first filament it adds (rel2506/13): $(U src/libslic3r/PresetBundle.cpp | awk '/Ensure active filament compatibility/{f=1} f&&/if \(overwrite/{print "no"; d=1; exit} f&&/if \(!supplemented_filaments.empty\(\)\)/{print "yes"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AT adding a filament slot before mixed ones leaves the layer list's tool changes on their old numbers (upstream shifts ranges and feature filaments itself since 821b602c4d, and refreshes range rows; 1 = bug still there): $(U src/slic3r/GUI/Plater.cpp | awk '/^void Sidebar::add_custom_filament/{f=1} f&&/plates_custom_gcodes|custom_gcode/{print "no"; d=1; exit} f&&/^}/{print "yes"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AU merging a filament slot drops the support filaments that named it instead of moving them to the target (rel2506/13): $(U src/slic3r/GUI/GUI_ObjectList.cpp | awk '/^void ObjectList::update_filament_values_for_items_when_delete_filament/{f=1} f&&/config.opt_int\(key\) == filament_id \+ 1/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AV deleting or merging a filament slot renumbers tool changes only, moves only the first to a merge's target and numbers it twice (rel2506/13): $(U src/slic3r/GUI/Plater.cpp | awk '/^void Plater::on_filaments_delete/{f=1} f&&/renumber_custom_gcodes/{print "no"; d=1; exit} f&&/iter->extruder = replace_filament_id \+ 1/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AW a plate's own filament maps append a new slot, after the mixed ones the project's maps put it before (rel2506/13): $(U src/slic3r/GUI/PartPlate.cpp | awk '/^void PartPlate::on_filament_added/{f=1} f&&/insert_filament_into_plate_maps/{print "no"; d=1; exit} f&&/push_back/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AX a new project after one with its own presets puts a slot on the first visible filament, which the printer may not list (rel2506/13): $(U src/libslic3r/PresetBundle.cpp | awk '/^void PresetBundle::reset_project_embedded_presets/{f=1} f&&/first_visible\(\)\.name/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AY the slicing notification's Cancel only stops a running process, so between two Slice All plates it does nothing and the run goes on, and nothing records the cancel (rel2506/14): $(U src/slic3r/GUI/Plater.cpp | awk '/auto cancel_callback = \[this\]\(\) \{/{f=1} f&&/cancel_slicing/{print "no"; d=1; exit} f&&/background_process.idle\(\)/{print "yes"; d=1; exit} END{if(!d) print "unknown"}')"
echo "AZ Export plate sliced file says nothing of a failed write / clears the export status only on a failure, so the next slice reports the old export again / adds .3mf to a name ending in .3MF (rel2506/14): $(U src/slic3r/GUI/Plater.cpp | awk '/^(void|bool) Plater::export_gcode_3mf\(/{f=1} f&&/Export failed/{print "no"; d=1; exit} f&&/push_exporting_finished_notification/{print "yes"; d=1; exit} END{if(!d) print "unknown"}') / $(U src/slic3r/GUI/Plater.cpp | awk '/^(void|bool) Plater::export_gcode_3mf\(/{f=1} f&&/NOT_EXPORTING/{getline; print ($0 ~ /^[ \t]*return/ ? "yes" : "no"); d=1; exit} f&&/^}/{print "yes"; d=1; exit} END{if(!d) print "unknown"}') / $(U src/slic3r/GUI/Plater.cpp | awk '/^(void|bool) Plater::export_gcode_3mf\(/{f=1} f&&/if \(ext != ".3mf"\)/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "BA storing an STL returns true whatever the write did (0 = fixed) / the STL export and / the toolpath export take a cancelled file dialog's \"<cancel>\" for the file to write (rel2506/14): $(U src/libslic3r/Format/STL.cpp | grep -c 'FIXME returning false even if write failed') / $(U src/slic3r/GUI/Plater.cpp | awk '/^std::vector<std::string> Plater::export_stl\(/{f=1} f&&/path.empty\(\)/{print ($0 ~ /<cancel>/ ? "no" : "yes"); d=1; exit} END{if(!d) print "unknown"}') / $(U src/slic3r/GUI/Plater.cpp | awk '/^void Plater::export_toolpaths_to_obj/{f=1} f&&/path.empty\(\)/{print ($0 ~ /<cancel>/ ? "no" : "yes"); d=1; exit} END{if(!d) print "unknown"}')"
echo "BB the layer slider's change handler holds what follows a change inline, which MCP's layer G-code tools need to run too (rel2506/14; a move): $(U src/slic3r/GUI/Plater.cpp | awk '/EVT_CUSTOMEVT_TICKSCHANGED, \[this\]/{f=1} f&&/on_layer_gcodes_changed/{print "no"; d=1; exit} f&&/set_plater_dirty\(true\)/{print "yes"; d=1; exit} END{if(!d) print "unknown"}')"
echo "BC Reload from disk returns on a file that fails to load, the scene not updated / takes its undo step before loading (0 = bug) / says nothing of a replacement file that fails to load / Reload All takes one up front / where it finds files is inline (0 = move not upstream) / no native file or folder dialog on an MCP path takes the call's path (0 = keep ours) (rel2506/14): $(U src/slic3r/GUI/Plater.cpp | awk '/^Plater::ReloadResult Plater::priv::reload_from_disk\(/{f=1} f&&/result.unreadable = path;/{getline; getline; print ($0 ~ /return result;/ ? "yes" : "no"); d=1; exit} END{if(!d) print "unknown"}') / $(U src/slic3r/GUI/Plater.cpp | grep -c 'struct ReloadUndoStep') / $(U src/slic3r/GUI/Plater.cpp | grep -c 'if (replace_volume_with_stl(obj_idx, vol_idx, dest, "") != ReplaceResult::Replaced) break;') / $(U src/slic3r/GUI/Plater.cpp | awk '/^void Plater::priv::reload_all_from_disk/{f=1} f&&/TakeSnapshot/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}') / $(U src/slic3r/GUI/Plater.cpp | grep -c 'ReloadSources reload_sources') / $(U src/slic3r/GUI/Plater.cpp | grep -c 'mcp_answer_path_dialog')"
echo "BE the object menu's Export as STLs of one object writes to the folder's own path / Export as one STL or as STLs of whole instances returns after the file dialog, writing nothing (rel2506/14): $(U src/slic3r/GUI/Plater.cpp | awk '/^std::vector<std::string> Plater::export_stl\(/{f=1} f&&/if \(selection.is_single_full_object\(\)\) \{/{print "yes"; d=1; exit} END{if(!d) print "no"}') / $(U src/slic3r/GUI/Selection.cpp | awk '/get_selected_object_instances\(\)$/{f=1} f&&/if \(!is_multiple_full_object\(\)\)/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "BF Reload from disk and Reload All run under an open toolbar tool, whose painting then lands on the new meshes (rel2506/14): $(U src/slic3r/GUI/Plater.cpp | awk '/^Plater::ReloadResult Plater::priv::reload_from_disk\(/{f=1} f&&/check_gizmos_closed_except/{print "no"; d=1; exit} f&&/^}/{print "yes"; d=1; exit} END{if(!d) print "unknown"}')"
echo "BG the Preview's layer slider erases every filament change of the plate it shows once that plate prints with several filaments, and writes that to the project (upstream issue #15992; rel2506/14): $(U src/slic3r/GUI/IMSlider.cpp | grep -c 'm_ticks.erase_all_ticks_with_code(ToolChange);')"
echo "BH upstream's static last vase mode and vase greying are gone (0 and no expected, its #17054) / the by-object clear still goes through the slider's deferred change event, which a second slider update loses (rel2506/14; yes means ours is still needed): $(U src/slic3r/GUI/IMSlider.cpp | grep -c 'static bool last_spiral_vase_status') / $(U src/slic3r/GUI/IMSlider.cpp | awk '/^void IMSlider::SetModeAndOnlyExtruder/{f=1} f&&/spiral_mode/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}') / $(U src/slic3r/GUI/IMSlider.cpp | awk '/^void IMSlider::SetTicksValues/{f=1} f&&/dmSequentialFffPrint/{print "yes"; d=1; exit} f&&/^}/{print "no"; d=1; exit} END{if(!d) print "unknown"}')"
echo "BI a plate's filament changes count as filaments it uses (Print::extruders, PartPlate::get_extruders) though the slicer applies none on a plate printing with several filaments or by object / a vase plate's filament changes print as filament switches the slider hides / the plate counts the filaments of objects the slicer does not print (rel2506/14; 0 = bug): $(U src/libslic3r/CustomGCode.hpp | grep -c 'tool_changes_apply') / $(U src/libslic3r/CustomGCode.hpp | grep -c 'spiral_vase') / $(U src/slic3r/GUI/PartPlate.hpp | grep -c 'slicer_prints_object')"
echo "BJ the Preview's slider shows or hides a plate's filament changes by its parts' filaments, not by the slicer's rule: a mixed slot's plate hid a change it prints (rel2506/14): $(U src/slic3r/GUI/GUI_Preview.cpp | awk '/^void Preview::update_layers_slider_mode/{f=1} f&&/tool_changes_off/{print "no"; d=1; exit} f&&/extruder != plate_extruders\[0\]/{print "yes"; d=1; exit} END{if(!d) print "unknown"}')"
echo "BK Save's steps after its file dialog are inline in save_project, which MCP's save_project and export_3mf need to run too (rel2506/14; a move): $(U src/slic3r/GUI/Plater.cpp | grep -c '^int Plater::save_project_as')"
echo "BM on_process_completed tells no one how an export ended, and opens its error dialog, which MCP's export_gcode needs to answer and capture (rel2506/15; a hook: 0 = keep ours): $(U src/slic3r/GUI/Plater.cpp | grep -c 'mcp_gcode_export')"
echo "BN upstream's Flashforge upload reads flow calibration, leveling and time-lapse from extended_info keys each sender spells for itself, with no record of a start (rel2506/10; a feature: upstream's own flow calibration since 5c671c7995, 1 / 1 = expected, keep ours): $(U src/slic3r/Utils/Flashforge.cpp | grep -c 'extended_info\["flowCalibration"\]') / $(U src/slic3r/Utils/Flashforge.cpp | grep -c 'extended_info\["levelingBeforePrint"\]')"
echo "BO the Flashforge send dialog saves its boxes through AppConfig's bool overload, so every config holds \"true\" and the next dialog reads them off / it starts with leveling on and offers no flow calibration (rel2506/10): $(U src/slic3r/GUI/PrintHostDialogs.cpp | grep -c 'CONFIG_KEY_LEVELING, m_leveling_before_print ? "1" : "0"') / $(U src/slic3r/GUI/PrintHostDialogs.hpp | grep -c 'm_leveling_before_print {true}')"
echo "BP upstream's send dialog is not told which Flashforge it sends to, so it cannot offer only what that machine's start screen offers (rel2506/10; a feature: 0 = keep ours): $(U src/slic3r/Utils/Flashforge.cpp | grep -c 'int\* product_id') / $(U src/slic3r/GUI/PrintHostDialogs.hpp | grep -c 'product_id')"
echo "BS an agent's launch gets startup dialogs: the Linux SSL prompt and the plugin download before the MCP server, the setup wizard, the update check, the legacy filament preset migration offer, the profile-sync notice, the locale error (rel2508; a feature: 0 = keep ours): $(U src/slic3r/GUI/GUI_App.cpp | grep -c 'agent_launch_leaves_out')"
echo "BT replies end their head lines with a bare LF / a request line is read up to its CR, so an LF that arrives later begins the next line (2026-10-02, Streamable HTTP): $(U src/slic3r/GUI/HttpServer.cpp | grep -c 'ssOut << std::endl') / $(U src/slic3r/GUI/HttpServer.cpp | grep -c "async_read_until(socket, buff, '\\\\r'")"
echo "BU Windows CI's compiler cache keeps objects built with the old version after a bump (depend mode cannot see the precompiled header; 0 = bug): $(U .github/workflows/build_orca.yml | grep -c 'CCACHE_EXTRAFILES')"
echo "BW the texture bake and prepare jobs still run their work inline, which ours moved into plan_/apply_ functions MCP also calls (a move: 1 = keep ours; 0 = upstream changed that code): $(U src/slic3r/GUI/Jobs/TextureDisplacementBakeJob.cpp | grep -c 'const auto moved = \[this\](size_t i)') / $(U src/slic3r/GUI/Jobs/TextureDisplacementPrepareJob.cpp | grep -c 'm_results\[i\] = GLGizmoTextureDisplacement::prepare_mesh')"
echo "BX the texture panel still holds the seam-path search and the palette's mix pick inline, which ours moved into TextureDisplacementObject and compose_palette (a move: 1 = keep ours; 0 = upstream changed that code): $(U src/slic3r/GUI/Gizmos/GLGizmoTextureDisplacement.cpp | grep -c 'std::priority_queue<QN') / $(U src/slic3r/GUI/Gizmos/GLGizmoTextureDisplacement.cpp | grep -c 'mixes = pick_mixes(\*m_mix_ranking')"
echo "BY the texture panel's Unjoin renames no group: unjoining the lowest chart of a group leaves the others in the group it was named for (a move to unjoin_island fixes it; 1 = bug still there): $(U src/slic3r/GUI/Gizmos/GLGizmoTextureDisplacement.cpp | grep -c 'layer->island_groups\[size_t(chart)\] = chart;')"
echo "BZ upstream's 3MF drops a part's UV channel (ModelVolume::texture_uv) on save (rel2506/16; a feature: non-zero = upstream has its own, compare): $(U src/libslic3r/Format/bbs_3mf.cpp | grep -c 'texture_uv')"
echo "CA the texture bake's stages never ask the cancel hook from inside (align edges, displace, the decimation's setup, regularize, relocate, repair, the colour pass), nor do the isotropic remesh or the uniform subdivision, so a cancel waits out the stage (rel2506/17; 1 = upstream still lacks the checks: keep ours; 0 = upstream added its own): $(U src/libslic3r/TextureBake/TextureBakeFlip.hpp | grep -c 'const StopFn &stop' | sed 's/^[1-9].*/0/;s/^0$/1/') / $(U src/libslic3r/TextureBake/TextureBakeDisplace.cpp | awk '/^TriSoup apply_displacement/{f=1} f&&/on_progress\(/{print 0; d=1; exit} f&&/^}/{print 1; d=1; exit} END{if(!d) print "unknown"}') / $(U src/libslic3r/MeshBoolean.hpp | grep -A4 'remesh_isotropic' | grep -c 'std::function<bool()>' | sed 's/^[1-9].*/0/;s/^0$/1/') / $(U src/libslic3r/TextureDisplacement.hpp | grep -A1 '^indexed_triangle_set subdivide_mesh_uniform' | grep -c 'progress' | sed 's/^[1-9].*/0/;s/^0$/1/')"
echo "CB OrcaMCP's renders use a shader of their own, mcp_render, registered in GLShadersManager (a feature: 0 = expected, keep ours; non-zero = upstream has one): $(U src/slic3r/GUI/GLShadersManager.cpp | grep -c 'mcp_render')"
echo "CC the section view's plane arithmetic is inside _get_section_view_plane, which MCP's renders need too (a move: 0 = expected, keep ours; non-zero = upstream has one): $(U src/slic3r/GUI/GLCanvas3D.hpp | grep -c 'section_view_plane(const BoundingBoxf3')"
echo "CD the texture panel's true preview is the bake without simplification, which MCP's texture_preview copies (1 = unchanged; 0 = re-read queue_preview_job and match it) / Plater::priv::reset and delete_all_objects_from_model drop MCP's cached previews (a hook: 0 = expected, keep ours): $(U src/slic3r/GUI/Gizmos/GLGizmoTextureDisplacement.cpp | grep -c 'entry.options.v2_max_triangles_k = 0') / $(U src/slic3r/GUI/Plater.cpp | grep -c 'drop_texture_previews')"
echo "CE a plugin's permission prompt is a MsgDialog with Yes, which MCP's suppression answers Yes inside a tool call, granting access no one chose (a security hook: 1 = expected, keep ours -- the denial sits at the top of show_permission_dialog, which every prompt reaches, upstream's queued ones included; 0 = upstream builds the prompt elsewhere, put the check back in front of it): $(U src/slic3r/plugin/PluginAuditManager.cpp | grep -c 'PermissionDialog dialog(')"
echo "CF a geometry import's options and name clean-up dialogs (AMF, CAD 3MF, STEP) are skipped only for a silent load, so under MCP they are answered Cancel and the load fails (a hook: 0 = expected, keep ours): $(U src/slic3r/GUI/Plater.cpp | grep -c 'mcp_answer_geometry_import_options')"
echo "CH Plater::rename_plate's refresh after the name is inline, which MCP's set_plate_settings needs too (a move: 0 = expected, keep ours; non-zero = upstream has one): $(U src/slic3r/GUI/Plater.cpp | grep -c 'refresh_after_plate_rename')"
echo "CI upstream's bundled Python finder is file-private, which ours declares in BundledPython.hpp for MCP's Connect (a move: 0 = expected, keep ours) / upstream still ships the runtime (non-zero = expected; 0 = Connect has no Python to name): $(U src/slic3r/plugin/PythonInterpreter.cpp | grep -c 'BundledPython.hpp') / $(U src/CMakeLists.txt | grep -c 'Copying Python runtime into the build tree')"
echo "CK upstream's MCP server defaults to a port in OrcaMCP's 13618-13627 (a change: 13628 expected in ours; upstream's value): $(U src/slic3r/GUI/Mcp/McpOptions.hpp | grep -o 'kDefaultPort = [0-9]*')"
echo "CL upstream's Flashforge models carry generated model ids, which Flashforge firmware refuses in a sliced file (E0169, upstream issue #18200; 0 = bug: keep ours): $(U "resources/profiles/Flashforge/machine/Flashforge Creator 5 Pro.json" | grep -c '"model_id": "Flashforge-Creator-5-Pro"')"
echo "CN the Mesh Boolean gizmo still captures, computes and applies inline, which ours moved into MeshBooleanOps for MCP's mesh_boolean (a move: 1 = keep ours; 0 = upstream changed that code): $(U src/slic3r/GUI/Gizmos/GLGizmoMeshBoolean.cpp | grep -c 'MeshBoolean::ops::subtract_union(a, b, cancel, op_progress)')"
echo "CO the Moonraker print host drops the upload name's folder, so a name with one lands in the storage's root (0 = bug: keep ours): $(U src/slic3r/Utils/Moonraker.cpp | awk '/^bool Moonraker::upload/{f=1} f&&/form_add\("path"/{print 1; d=1; exit} END{if(!d) print 0}')"
echo "CM the second bridge layer clips each island above a bridge with every bridge and top surface of the layer, quadratic in the islands (1 = bug: keep ours): $(U src/libslic3r/PrintObject.cpp | grep -c 'intersection_ex(p_up, polygons_bridge')"
```

Items M and N: upstream's `HttpServer::stop` closes every connection at once, so a reply still being
written is cut (ours drains it, `IOServer::begin_stop`), and upstream binds all interfaces (we bind
127.0.0.1). Our other `HttpServer` changes are features, not fixes: the second listener for the
cloud login (`listen_also`), the loopback endpoint helper, and `try_start()`, a `start()` that returns
why it could not bind instead of throwing (the MCP server then tries the next port; see "Several
instances at once"). On "no" / 0, take upstream's code and re-check that a reply in flight still reaches
its client and the bind is still loopback.

Item AJ: asio's endpoint constructor sets `SO_REUSEADDR`, which on Windows lets a second process bind a
port another listens on, so two instances shared 13618 and either could answer a call. Ours opens every
listener through `HttpServer::listen_on_loopback`, with `SO_EXCLUSIVEADDRUSE` on Windows (`SO_REUSEADDR`
elsewhere, where it only covers a restart's closed connections). On a non-zero, take upstream's and
re-run `slic3rutils_tests "[HttpServer]"` on Windows: a second server on a held port must not start, and a
stopped server's port must bind again at once.

Item R: upstream's `HttpServer` never reads a request's `Origin` header, so it serves whatever page
reaches it. Ours passes every request's `Origin`, `Host` and arrival port to a guard before the handler
(`set_request_guard`, called from `session::process_request`; `http_headers::value`), and
`OrcaMCP::app_request_guard` refuses web pages. On "no", upstream reads `Origin` somewhere: see whether
its check can replace our hook.

Item O was upstream's `Plater::priv::reset` freeing every plate's `Print` before it stopped the slice (a quit, New
Project or Open during a slice crashed). Upstream fixed it (5b39df5723, our issue #15989): it stops the slice before
`reinit()`. Ours adds, right after that stop, the reset of the Slice All run state MCP reports (`m_slice_all_ended_early`,
`m_slice_cancelled`): a fork feature, not a fix.

Item P: the same wherever the plate list changes under a slice. Deleting the plate being sliced
deleted its `Print` under the slicing thread (SIGSEGV, 2026-09-26); undo and redo delete every
`PartPlate` and read them back (`rebuild_plates_after_deserialize`), leaving the process pointing at a
freed plate; a move or an arrange that recycles empty plates reorders the plates Slice All walks by
index. Ours stops the slice, and cancels a Slice All run, once the change is sure to happen
(`PartPlateList::before_plate_list_change` in `delete_plate` after its checks, `move_plate_to_index`,
`load_from_3mf_structure`, and `Plater::priv::undo_redo_to` before the jump, whose topmost snapshot
reads the plates' filament maps the slicing thread writes), all through
`Plater::priv::stop_slice_for_plate_list_change`, which reports a cancel only for a slice still in
progress (`BackgroundSlicingProcess::stop`'s `cancelled_a_slice`), then repoints the process at the
current plate. MCP's `delete_plate`, `undo` and `redo` report what it did (`slice_cancelled`). A jump
whose snapshot load throws is not mended (`recover_from_failed_jump`): the process is pointed at the
Plater's own empty Print and no plate, and MCP refuses every tool but saving a copy and quitting until
a restart (`OrcaMCP::refusal_after_failed_jump`). Under those stops is a safety net:
`PartPlateList::clear`, `destroy_print` and `delete_plate` tell a hook the Plater installs
(`set_before_free`) what they are about to free, and a slice running on it is stopped there with a
warning naming the path, whatever the caller (MCP tells it once: `SliceCancelled`). A completion is
credited by the print index it carries (`SlicingProcessCompletedEvent::print_index`) to the plate that
still holds it, and decided when it is handled, not when it was posted
(`OrcaMCP::credit_completion`): marked sliced only if that plate's current Print is finished and it
passed validation (`is_apply_result_invalid`, and not a start refused for a failed one). Upstream
marks whichever plate the process points at by then, with whatever the event said. Upstream's Slice
All also posts a "finished" for a plate it could not start (`restart_background_process` returns
false when the UI worker is busy, as well as when the Print is already finished) and so marks a
never-sliced plate sliced; ours ends the run on a busy worker (`Plater::priv::post_plate_not_started`,
`OrcaMCP::plate_not_started`; `get_slicing_status` says `slice_run.ended_early`). And
`PartPlateList::init()` no longer restarts print indices at 0, so a new project's plate never takes an
old one's. For each "no" (or 0), take upstream's and re-check that part: `delete_plate` and undo "add
plate" during a slice, a completion queued across `new_project`, Slice All after re-selecting the
same preset, Slice All while an arrange runs.

Item Q: upstream's restore prompt treats every answer but Yes as No and deletes the crashed session's
backup, including a prompt the app itself closed to quit (its system-logout handler, and our
`quit_app`). Ours returns when `OrcaMCP::closing_dialogs_to_quit()` and keeps the backup, so the next
launch asks again, and marks the prompt open (`RestorePromptOpen`) so MCP's `new_project` /
`load_project` refuse while it is open. On "no", take upstream's handler and re-check both.

Item S: upstream's `wxEVT_QUERY_END_SESSION` handler (the Dock's Quit, a quit Apple Event, a logout)
closes the main frame while a dialog's modal loop is on the stack -- the teardown-under-a-dialog abort
-- and then ends every dialog in `dialogStack` with `EndModal(wxID_ABORT)`, which callers that test
only for No or Cancel take for yes ("Sync printer information?" syncs). Ours never closes the frame
while a dialog is open (`OrcaMCP::session_end_closes_frame`): it saves the config and refuses the
request, as wx's own macOS handler does. On 0, take upstream's and re-check a Dock Quit with the
restore prompt open.

Item J: upstream opens every recent 3MF synchronously while building the main window, before
post_init starts the MCP server. Our patch skips it for an agent launch (`GUI::is_agent_launch()`,
`MainFrame.cpp`). "no" means upstream moved the load off the GUI thread: re-check whether our skip
is still needed.

Item X: on Windows every libslic3r_gui source starts with `<Windows.h>`, from its precompiled header or
`/FIslic3r/win_platform.hpp` with the PCH off; upstream's slic3rutils test target takes the PCH since 2026-11
but nothing with it off (Windows clang builds without it), and guards a few tests with a hand-written Windows
prologue (`test_dev_mapping.cpp`). A test that reaches
wx after libslic3r headers -- `PartPlate.hpp` does -- fails in `wx/msw/private.h` and asio. Ours
force-includes `slic3r/win_platform.hpp` for the test target when the PCH is off, as `src/slic3r/CMakeLists.txt`
does for the library (`tests/slic3rutils/CMakeLists.txt`). On a non-zero, take upstream's line and drop ours. With `<Windows.h>` in every test, an upstream test that names a
variable after one of its macros (`small`, `near`, `far`, `interface`) fails on Windows only: ours renames it
(`test_mcp_cad.cpp`'s `small` on 2026-12-06; upstream renamed it `small_radius` itself, 2026-12-18). After every merge, grep upstream's new tests for those names.

Item V is a move, not a fix: upstream builds the object list's warning-icon tooltip inside
`ObjectList::get_mesh_errors_info`, which needs the list. Ours moves the body into the free function
`mesh_errors_info(const TriangleMeshStats&, ...)` in the same file (so `localization/i18n/list.txt`
still reaches its strings), taking the stats the member used to look up, and counting the repairs
with `repaired_errors_count`, the sum `ObjectList::get_repaired_errors_count` returned. That member
had no other caller, so ours removes it (the third count), and `get_warning_icon_name` is no longer
`static`. The member calls the free function; MCP's `get_mesh_health` and `get_scene_info` call it too.
On "no", upstream changed that function: redo the move on its version and re-run `[MeshHealth]`. If
upstream gains a caller of `get_repaired_errors_count`, restore the member. The second half is a fix: upstream's `add_object_to_list` sets an object's first
icon from `mesh().stats()`, which merges the model parts only and keeps only the last part's
repairs, while every later icon update and the tooltip read `get_object_stl_stats()`; a modifier's hole
or an earlier part's repairs left the icon off under a tooltip listing them. Ours reads
`get_object_stl_stats()` there too. On 0, take upstream's line.

Item Y: `GCode::process_layer` writes a layer's height as `; Z_HEIGHT:` for Bambu printers and `;Z:`
for every other, but upstream's processor reads only the first, so on every non-Bambu printer each
move's `print_z` stayed 0 and the check after a slice (`check_multi_extruder_gcode_valid`) never found
a toolpath above the printable height. It could be there: until 2026-10 the pre-slice height check
measured the object without its raft (upstream's f32591ed64 counts it now). Upstream also skips both checks
on a belt printer (`!m_belt_printer`), whose Z is not comparable; ours keeps that. Ours reads both tags (`is_layer_z_tag`). That alone would have failed every
slice on the 155 non-Bambu multi-extruder profiles: none sets `extruder_printable_height`, whose 0
default the per-extruder check took for a 0 mm limit. So an unset height limits nothing
(`is_height_limit`, `PrintableHeightLimit.hpp`), there, in the bed check -- a `printable_height` of 0,
which the build volume takes for no height limit, would otherwise have failed every extrusion (the
pre-slice check still refuses an object on it, as upstream does) -- and in
`PrintObject::detect_extruder_geometric_unprintables`, where the same 0 marked every filament with a
per-feature assignment unprintable on that extruder and cancelled another extruder's real limit in the
filament grouping, and in `WipeTower::is_valid_last_layer`, where on a non-Bambu printer with the Type 1
tower (Bambu profiles set `[]`, which it skips) the same 0 dropped a block, its nozzle-change depth
and its ramming on each extruder's last tool-change layer. And the per-extruder height message names
a third or fourth tool "Tool N" instead of reading past the two Bambu nozzle names
(`extruder_display_name` in `_set_warning_notification`).
`print_z` has no other reader: the viewer, libvgcode, `custom_gcode_per_print_z` and MCP's layer plan
use move positions. For each 0 or "no", take upstream's code and re-run `fff_print_tests
"[GCodeHeightCheck],[PrintableHeight],[WipeTower]"`.

Item Z: a settings change reaches the slicer only when `background_process_timer` fires, 0.5 s later
(`Plater::priv::schedule_background_process`); until then upstream's `reslice()` returns early on the
last validation failure (`process_completed_with_error`), so a `slice_all` right after an agent fixed a
bad setting reported the old failure. Ours adds `Plater::apply_pending_background_update()`, which runs
what the timer's handler runs, only when it would run it; MCP calls it before slicing, reporting or
exporting, and only while the pipeline is idle (`OrcaMCP::should_apply_pending_update`). On 0, upstream
dropped the early return: re-check that a fixed setting then slices at once, and remove the hook if so.
The second check: upstream's `GUI::show_error` defers its `ErrorDialog` with `CallAfter`, so under MCP
it opened after the tool call had returned and suppression was over. Ours captures the text under
suppression on the GUI thread (`mcp_captures_error`). On "no", upstream shows it synchronously:
`MsgDialog::ShowModal` then catches it, and the capture can go -- keep the error channel
(`add_mcp_suppressed_error`) by tagging `ErrorDialog` instead.

Item AA: upstream's slicer (`layer_height_profile_from_ranges`, `layer_height_profile_adaptive`),
`Print::apply`'s range comparison and the object list all read a layer range's `layer_height`
without checking it is there. The object list always gives a range one, but a file can carry a
range without it (the importers copy whatever options it lists), the CLI's assemble list builds
ranges from whatever `range_params` it is given, and MCP's `set_object_layer_range` wrote such
ranges until rel2506/06b; the next slice dereferenced null and crashed the app (and the CLI). Ours
completes every range where it enters a scene -- `Plater::priv::load_model_objects` (every GUI and
MCP load), the CLI before slicing, `set_object_layer_range` -- with `complete_layer_ranges` (Model.cpp):
the object's effective layer height from the settings the caller slices with, within its nozzle's
limits, and extruder 0. The slicer keeps a backstop: a range that still arrives without one prints
at the object's layer height. On 0, upstream checks the option itself: drop the backstop, keep the
completion (the object list and `Print::apply` need it), and re-run `libslic3r_tests "[LayerRanges]"`
and `fff_print_tests "[LayerRanges]"`.

Item AC is a move: upstream's `ObjectList::get_default_layer_config` (the defaults "Add height range" gives a
new range) crashed on an object without an extruder of its own; upstream fixed it (db75a6dc37: layer height from the
object or the process, extruder 0). Ours returns `layer_range_defaults` (Model.cpp), the same defaults a loaded file's
ranges are completed with (item AA) and MCP's `set_object_layer_range` completes through, by the extruder that prints the
range and within the nozzle's layer height limits. On a non-zero, upstream has the function itself: take it and re-run
`libslic3r_tests "[LayerRanges]"`.

Item AB: an object's name is in its G-code (the `; printing object` labels, `EXCLUDE_OBJECT` names,
`{first_object_name}`), but upstream's `Print::apply` copies a new name over without invalidating
anything, so a finished plate kept its G-code and the next slice took it back with the old name in
it. Ours invalidates `psGCodeExport` when the name changed. On "no", take upstream's and re-run
`fff_print_tests "Renaming an object after a slice*"`.

Item AE: upstream's `BoostThreadWorker` records whether a job was cancelled when its `process()`
returns, and delivers the finalize with that verdict later, on the main thread's next idle. A
`cancel_all` in between -- which `Plater::priv::remove`, `delete_object_from_model`, `reset` (a new or
loaded project) and `remove_selected` call just before freeing the model's objects -- was lost, and
the arrange's or orient's finalize then wrote to instances that had just been freed. Ours counts
`cancel_all` calls: a job pushed before one is finalized as cancelled, whenever it came
(`cancel_all_count`). So in that window the GUI now drops the result of an arrange or an orient
where upstream applied it: a delete, a new project, or a reslice's `stop_queue` (cancel_all, then
wait) that lands after the job computed its result and before it was applied cancels it, and the
objects stay where they were. That is what `cancel_all` means -- "delete the queued jobs and cancel
the current one" -- and every finalize already handles `canceled` by applying nothing. On a
non-zero, take upstream's and re-run `slic3rutils_tests "[McpUiJob]"`. The second count: the worker is
a member of `Plater::priv`, and upstream's `~Plater() = default` left a job's last messages -- its
finalize, a main-thread call its process waits on (an arrange's or orient's `prepare`), a status --
to the worker's own destructor, which delivers them inside `~priv`, where `Plater::p` is already null
(libc++; a priv half destroyed elsewhere): a quit while an arrange's process ran crashed there. Ours
drains the worker in `~Plater`'s body, while the plater is whole (`drain_worker`,
`Jobs/WorkerDrain.cpp`): it cancels every job and delivers what they send until the worker is idle,
for at most 10 s however often they send. Every finalize is then delivered as cancelled; every job's
finalize (arrange, orient, fill bed, rotation optimize, SLA import, print, send, bind, emboss) returns
on `canceled` before it touches the scene, and the arrange's cleanup (Item AF) runs on a whole
plater. A delivery that throws -- a finalize that left its error set (`PlaterJob` clears only a
`std::exception`), a main-thread call's own -- is logged and the drain goes on: a destructor must not
throw. Then `stop_delivering`: what a job that ignored the cancel for those 10 s sends later, which
the worker's destructor would deliver inside `~priv` (its status reached the canvas through `p`), is
dropped: no status, no main-thread call (the job waiting on one is let go), no finalize, so no
cleanup of a plater that is going. Not covered: a job still running once the worker's destructor has
given up too (upstream's: its wait ends 10 s after the last message, then a 10 s join); a dropped
`wxEndBusyCursor` from such a job leaves the busy cursor on after a GUI rebuild; and a job whose
process threw a `std::exception` during the drain still has its error shown through `show_error`,
which defers an `ErrorDialog` parented to the plater (upstream's path, unchanged). The cost: a job
that ignores its cancel holds a quit, or a GUI rebuild, up to 10 s longer than upstream -- the
drain's 10 s come before the worker destructor's own waits. On 0, upstream drains it itself: take
upstream's and drop ours.

Item AF: upstream's `ArrangeJob::finalize` returns early for a cancelled or failed arrange, before
it undoes what the run set up: the plates `prepare_all` locked because their print sequence differs
from the global one stayed locked (a lock icon the user never set; every later arrange, orient and
`flatten_object` took them for locked), `Plater::m_arrange_running` stayed set (the plate toolbar's
arrange button, `last_arrange_job_is_finished`, did nothing again until an arrange was applied), and
"Arranging..." stayed up until it timed out. Item AE makes a cancel in the post-process window a
cancelled finalize too. Ours undoes all three however the finalize returns (`end_arrange_run`, from a
`ScopeGuard` at its top). The job takes the plate list, the notification manager and the flag when
it is made, not through `Plater::p`, but closing the notification asks the plater for its canvas
(`PopNotification::close`), so the cleanup is safe only on a whole plater. Item AE sees to that at
teardown: `~Plater`'s drain delivers it while the plater is whole, and after the drain the worker
delivers nothing, so a late one never runs. It unlocks the plates it locked by identity
(`ObjectID`), never by index: an arrange a new or opened project cancelled meets a new plate list,
where the same index is another plate, maybe one the user saved locked. On "no", take upstream's and
re-run `slic3rutils_tests "[McpUiJob]"`.

Item AG: upstream's `ObjectList::add_object_to_list` told the plate list about an object's first instance only, so a
project saved with an object on two plates opened with the second plate empty. Upstream fixed it (70b361c6e7): every
instance is told as new (`notify_instance_update(obj_idx, i, true)`), which applies a spiral-vase plate's object settings
again for each copy. Ours tells the first as new and every other one placed only (`PartPlateList::notify_object_added`,
`notify_instance_update`'s `place_only`), since those settings are object-wide and a copy's user may have declined them.
On a 0, upstream changed that line: compare, and re-run `slic3rutils_tests "[PlateInstances]"`.

Item AH: upstream's `name_tbb_thread_pool_threads_set_locale` (`Thread.cpp`), run by the first slice
of a session, names the TBB workers `slic3r_tbb_<n>` and sets their "C" locale (G-code and config
numbers are printed on them, and the GUI's locale can print "0,2") with a barrier: a `parallel_for`
over `max_concurrency()` one-element ranges whose tasks each wait until all of them run at once. TBB
never promises that many threads at once. On 2026-09-28 one worker stayed asleep, every other one and
the slicing thread waited for it, and so did the GUI thread in `BackgroundSlicingProcess::start`: the
app hung for good. Ours has no barrier: the call installs a `tbb::task_scheduler_observer` on the
calling thread's arena (oneTBB gives every thread an arena of its own), once per thread, which prepares
each worker as it enters, before it runs a task there, and waits for nothing. The observers are never
deleted: TBB still writes to one when it frees its arena. `CLI::run` (`OrcaSlicer.cpp`) also calls it
right after naming the main thread, so the main thread's arena is covered from startup, as the barrier
covered every worker once it had run; keep that fork-only call through a merge. Workers now name
themselves concurrently, so the Windows naming API is looked up once in a function-local static
(`WindowsGetSetThreadNameAPIInitialize`), not behind a plain flag a worker could see set before the
pointers. macOS reads a thread's name back like the other posix systems (`get_current_thread_name`).
On "no", upstream dropped the barrier: compare its replacement with ours, keep whichever prepares a
worker that joins later, and re-run `libslic3r_tests "[Thread]"` (on the barrier, the busy-pool test
fails at its 30 s deadline).

Item AI: upstream's Repair (`fix_model_with_cgal_gui`, `FixModelByCgal.cpp`; since 2026-10, #16366, each volume
repaired in place by `ModelVolume::repair` over `Slic3r::repair_mesh`, CGAL 6.2: no split, no delete) still runs on a
worker thread against the live `ModelObject` while the progress dialog pumps events: it replaces meshes and gives
volumes new ids there, which only the main thread may do (`ObjectID.hpp`), while the dialog's `YieldFor` runs other
main-thread work, an MCP call's among it (`CallAfter` events are of the UI category), on the same object. Its worker is a
`std::thread` (512 KB of stack on macOS), where the app's other CGAL work uses `create_thread`'s 16 MB.
The Repair's undo snapshot is taken before the dialog (since 2026-12, d64e10f4dd, in `Ops::fix_objects`,
`Operations/ObjectOps.cpp`), so what the dialog lets through lands in the repair's undo step. A cancel keeps the parts
already repaired; upstream refreshes them since d64e10f4dd, where ours applies nothing (the third count, 1 expected;
`repair_models`' comment and `test_operations.cpp` say so in ours). Ours repairs in three
steps (`capture_cgal_repair`; `plan_cgal_repair`: `repair_mesh` on copies on any thread, with each changed mesh's convex
hull and kept painting remapped; `apply_cgal_repair`: the end of `ModelVolume::repair` on the main thread, taking the
plan's mesh, hull and painting), which the object list's Repair and Fix All, the cut gizmo and MCP's `repair_mesh` all
run. The list captures every object or volume before its first dialog, plans each under it, then, the dialog no longer
updated, takes one snapshot and applies them, finding objects and volumes by pointer and id; a canceled repair changes
nothing. Painting written between capture and apply is remapped in place instead, from each volume's facet timestamps
(the paint tools refuse while the Repair dialog runs). The hull is set through `ModelVolume::set_convex_hull`, which ours
adds to `Model.hpp` (additive: the fourth count is upstream's own, 0 while it has none; on a non-zero, take upstream's
and drop ours). On a "no" or 0, upstream fixed that part: take its version, keep the plan/apply split around it, and
re-run `slic3rutils_tests "[MeshRepair]"`, whose "planned repair builds the same object as the repair done in place" test
holds the plan to `ModelVolume::repair`. Until 2026-10-22 ours predicted upstream's old split (`ModelVolume::split`, flat
parts dropped), which upstream's rewrite removed. Since 2026-12 upstream also has its own repair operation (`Ops::repair`,
`Operations/ObjectOps.cpp`, d64e10f4dd), for its MCP server and plugins, not the object list: it takes its snapshot
first and calls `fix_model_with_cgal`, which ours runs as capture, plan and apply (a cancel applies nothing, so
`repair_models` lists no object changed; `[Operations]` holds that). We leave its snapshot where upstream has it.

Item AK is a move: adding a primitive part or modifier ends with `apply_object_instance_transfrom_to_all_volumes`, which
moved every copy of a multi-instance object by instance 0's offset and applied its rotation and scale twice. Upstream
fixed it (074be951e5). Ours keeps the model change in the free function `bake_instance_transform_into_volumes`
(`GUI_ObjectList.cpp`), upstream's body unchanged, so `slic3rutils_tests "[PartEdits]"` ("keeps every copy of the object
where it was") tests it without the app. On a 0 for the first count, upstream changed that code: redo the move on its
version and re-run that test.

Item AL: the object list keeps, per object index, which volume each of an object's rows stands for (a
cut object's connectors have no row), and its Change Type maps a row to a volume through it
(`ObjectList::set_volume_type`). `add_volumes_to_object_in_list` cleared a copy of the object's map, so
rows it no longer had kept their old volumes, and nothing moved the maps when an object was deleted or
moved: the next object took over the deleted one's map, and after deleting a cut object with connectors
the list's Change Type on the object behind it retyped another of its volumes, or none. Ours erases the
object's map before re-listing it, drops and shifts the maps when the list deletes or moves an object
(`erase_object_from_volume_maps`, `move_object_in_volume_maps`, free functions in
`ObjectDataViewModel.cpp` tested without the app) and clears them with the list. On "no" / a non-zero
second count, take upstream's and re-run `slic3rutils_tests "[PartEdits]"`.

Item AM: the plate list files every instance under its (object, instance) index. Upstream's
`PartPlateList::notify_instance_removed(object, -1)`, which every object delete calls after
`Model::delete_object`, removed only the object's first instance and then moved every entry from that
object on down by one object: a second instance stayed filed under the object before it -- under
object -1 for object 0, which `PartPlate::get_objects_on_this_plate` indexes unchecked (MCP's
`get_scene_info` calls it for every plate) -- and the plate it stood on kept its slice. And the object
list's delete of one instance (`ObjectList::del_subobject_from_object`, the Delete key on an instance)
told the plates nothing, so every later instance stayed filed under its old index; nor did its Delete
on an object's "Instances" row (`ObjectList::del_instances_from_object`, which keeps only the first).
Upstream fixed the first (aa069d90fb: `notify_instance_removed` removes the object's other instances first),
so ours is upstream's there. The instance delete calls `PartPlateList::notify_instance_deleted`,
which removes the instance and files each later one under its new index
(`PartPlate::renumber_instances_after`), and the Instances-row delete calls
`notify_instances_deleted_from`. A plate whose instances changed loses its slice
(`instances_changed_on`) and takes its slicing state anew (`update_states`, as `remove_instance` does: an
instance partly outside it no longer keeps it from slicing). On a non-zero first count / "no" for the
second, take upstream's and re-run `slic3rutils_tests "[PlateInstances]"`, which calls them as the app
does.

Item AN is a move since upstream fixed the bug (#16091, closing our issue #15995, 2026-10-08): turning a plate's spiral
vase on gives every object on it the object settings the vase needs (`PartPlate::set_vase_mode_related_object_config`:
one wall, no top shell, no infill, no support). Ours keeps upstream's loop in `PartPlate::apply_vase_mode_object_config`,
with the settings in `PartPlate::vase_mode_object_config`, which MCP's `set_plate_settings` reports from. On a non-zero,
upstream has its own: use it and re-run `slic3rutils_tests "[PlateInstances]"`.

Item AO: deleting a filament slot renumbers every filament an object and its volumes name. Upstream fixed the volume's
support filament written into the object's config (16cc702d8d) and renumbers the per-feature filaments of the model and
the print preset in a second pass (`remap_model_filament_configs`, `remap_feature_filaments`, 821b602c4d). Ours
renumbers every filament number setting of each config once, through `renumber_filament_settings` over
`FilamentRenumbering` (`GUI_ObjectList.cpp`, tested without the app; items AQ, AU), and takes upstream's second pass out
of `Plater::on_filaments_delete` and `Sidebar::add_custom_filament`, which would move a number twice. Upstream's pass
also renumbers `model.materials`, which ours does too (`renumber_model_materials`). On a 0, upstream dropped that call: compare, and re-run
`slic3rutils_tests "[FilamentSlots]"`.

Item AP is a hook: a physical slot's "Merge with" warns when the target is a mixed filament that lists the slot as a
component. Upstream resolves the menu's -2 itself since d64e10f4dd (`Sidebar::merge_removes_component`), which ours
takes. Its `wxMessageBox` is native, so under MCP suppression ours answers it at its call site
(`MCP_PROMPT_MERGE_INTO_MIX`): Cancel unless `delete_filament_slot` chose OK. MCP's own refusal asks upstream's
`merge_removes_component` too. On a non-zero, upstream answers the box itself: compare.

Item AQ: a filament slot's number is also what the print preset's support, support interface, wipe
tower and per-feature filaments (`outer_wall_filament_id` and the rest) hold. Deleting a slot,
`Plater::on_filaments_delete` renumbers the support two and the brim filament in the plater's own copy of
the config (`p->config`) only, while the slicer reads the print preset (`PresetBundle::full_config`): a setting
that named the deleted slot went on naming the next filament, a later one the one after it, and one
that now fell on a mixed slot was reset to the default (`ConfigManipulation`'s check). Ours renumbers
every filament number setting there and in the print preset (`Plater::renumber_filament_settings`, 0 for
the deleted one, the target for a merge (item AU), which leaves the preset unsaved), and in each object,
volume and layer range (item AO). On
"no", take upstream's and re-run `slic3rutils_tests "[FilamentSlots]"`, then delete a slot the print
preset's support filament names.

Item AR: `Sidebar::delete_filament` returned at once while one physical slot was left, before it knew
which slot it was deleting: a mixed slot could not be deleted then, not from the mixed slot's Delete nor
through MCP. A mix whose other component was deleted is broken (the app will not slice a plate using it)
and was left stuck in the project. Ours keeps the last physical slot and lets a mixed one go. MCP's
`delete_mixed_filament` also checks that the slot went (the sidebar says nothing when it deletes nothing),
as `delete_filament_slot` does. On "no", take upstream's and delete a mix with one physical slot left.

Item AS: `PresetBundle::apply_vendor_config` ends by switching filament slot 1 to the first of the
filaments it was given when slot 1's is not among them -- for the Setup Wizard, whose list is the user's
whole choice (`overwrite`). Its merge mode, which adds to what is enabled (the cloud sync's
`load_pending_vendors`, MCP's `install_presets`), passes only the filaments it adds, so slot 1 was
switched to the first of those: installing one filament replaced the project's first filament. Ours
switches only on an overwrite. On "no", take upstream's and re-run `slic3rutils_tests "[PresetInstall]"`.

Item AT: a physical slot added while the project has mixed slots goes in before them, and every number that named a
mixed slot moves up one. Upstream shifts objects', volumes', layer ranges' and feature filaments and refreshes the range
rows since 821b602c4d, but a tool change in the layer list still names the old number, now another filament. Ours
shifts them all once (`renumber_filaments_after_insert`, `Plater::renumber_filament_settings`, over `FilamentRenumbering`,
tested without the app; upstream's own pass taken out, item AO; the model's materials too,
`renumber_model_materials`). The range rows are upstream's refresh. On "no", take upstream's and re-run
`slic3rutils_tests "[FilamentSlots]"`.

Item AU: a slot's Merge with moves what used the slot to the target: upstream moves objects', volumes' and
layer ranges' filaments there, but dropped a support, support interface, wipe tower or feature filament that
named the merged slot to the default. Ours moves those to the target too (`FilamentRenumbering::deletion`
with the target), except support and the wipe tower onto a mixed target, which print from a physical
filament only (`ConfigManipulation`'s physical-only keys) and take the default. On "no", take upstream's and
re-run `slic3rutils_tests "[FilamentSlots]"`.

Item AV: a slot's Delete or Merge with renumbers the layer list's custom G-code (`Plater::on_filaments_delete`).
Upstream's loop took the merge's target, already numbered as after the delete, and moved it down one more (a
tool change to slot 2 merged into 3 landed on slot 1), `remove_if` gave the target to the first of the moved
tool changes only and dropped the rest, and colour changes and every other item kept their old numbers,
while an add renumbers them all (item AT). Ours renumbers every item through `FilamentRenumbering`, as the add
does (`renumber_custom_gcodes`, `GUI_ObjectList.cpp`, tested without the app): a tool or colour change to the
deleted slot moves to the target, or without one is dropped (upstream drops such a tool change too); a pause
or custom G-code stays, on the target or slot 1. On "no", take upstream's and re-run
`slic3rutils_tests "[FilamentSlots]"`.

Item AW: a physical slot added while the project has mixed slots goes in before them, in the project's
filament maps too (`Sidebar::add_custom_filament` rotates it into place), but upstream's
`PartPlate::on_filament_added` appended it to each plate's own `filament_map`, `filament_nozzle_map` and
`filament_volume_map`: on a plate with its own (manual) mapping the new physical slot took the first mixed
slot's extruder, and every mixed slot the one before it. Ours inserts it at the same position
(`insert_filament_into_plate_maps`, `PartPlate.cpp`, tested without the app; `PartPlateList::on_filament_added`
takes the slot, the last one for a new mixed slot). On "no", take upstream's and re-run
`slic3rutils_tests "[FilamentSlots]"`.

Item AX: a new project after one that carried presets of its own (a 3MF's) drops them
(`PresetBundle::reset_project_embedded_presets`). Upstream gives a slot left on one the printer's preferred
filament when it is visible, else the first visible filament (`first_visible_idx`): the filament library's
first PLA, "Generic PLA @System", whatever the printer. A printer with its own Generic PLA shadows
the library's (it does not list it), so the slot sat on a filament the printer does not show, and a
multi-tool printer copied it to every slot (`set_num_filaments`); the Filament settings then showed another.
Seen on the Creator 5 Pro: [1 "Generic PLA @FF C5P", 2-4 "Generic PLA @System"]. Ours takes the preferred
filament only when the printer lists it, else the first compatible one by the match `update_compatible`
gives the Filament settings (PLA first), which ours moves from inside `update_compatible` to file scope
(`PreferedFilamentsProfileMatch`, unchanged). On "no", take upstream's, keep the class where upstream has it,
and re-run `libslic3r_tests "A slot left on a project's own filament*"`.

Item AY: the Cancel on the slicing notification (`Plater::priv::init_notification_manager`'s callback) stopped
the background process only when it was not idle. Between two plates of a Slice All run the next plate's start
can be queued with the process idle (a plate already sliced, or one Slice All skips), and the Cancel did
nothing there: the run went on. And nothing recorded a cancel, so MCP read the run as incomplete, "failed, was
cancelled, or an edit invalidated it". Ours calls `Plater::priv::cancel_slicing`, which MCP's `cancel_slice`
calls too: it stops a running process, ends a Slice All run (`m_slice_all = false`, so the completion still to
come, queued or not, is its last) and records the cancel (`OrcaMCP::SliceCancelled`, cleared by the next slice,
plate-list change or project; `get_slicing_status`'s `slice_run.outcome` `cancelled`). A slice that had already
finished is not cancelled: its completion credits it. On "no", take upstream's callback and keep the function
for `cancel_slice`; re-run `slic3rutils_tests "[SliceProgress]"`.

Item AZ: `Plater::export_gcode_3mf` (Export plate sliced file, Export all plate sliced file) wrote the file
with `export_3mf` and then pushed "Exported successfully" whatever it returned. Since 2026-10 (#16464) upstream returns
on a failed write, but silently, and it still leaves `exporting_status` set after a write that worked, which only the
background process's completion clears, so the next slice's completion pushes "Exported successfully" for the old file
again. Ours returns whether it wrote the file (MCP's `export_gcode` reads it), shows the app's "Export failed" error when
it did not, and clears the status after the (synchronous) export either way; its file dialog takes MCP's path
(`mcp_answer_path_dialog`). And it added ".3mf" to a chosen name unless it ended in exactly ".3mf": X.GCODE.3MF
was written as X.GCODE.3MF.3mf. Ours adds it unless the name ends in .3mf in any case
(`OrcaMCP::sliced_file_path`, which MCP's `export_gcode` answer reads too, so it names the file written). On
"no" for the first two, take upstream's and keep the dialog's MCP branch; export a sliced file to a folder that does not
exist, then slice: an error, then no "Exported successfully". On "no" for the third, upstream compares without case: take
its line and keep `sliced_file_path` for the answer.

Item BA: `store_stl` (`Format/STL.cpp`) returned true whatever `write_binary` / `write_ascii` did (its own
FIXME), and `Plater::export_stl` ignored what `store_stl` and `store_drc` returned: an STL or DRC export to a
folder that is not there, or over a file in use, wrote nothing and said nothing. Ours returns the write's
result, and `export_stl` stores every file through one helper that collects what was written (MCP's
`export_stl` reports it, through the new `written` parameter) and shows the app's "Export failed" error for
a file it could not write. And `Plater::priv::get_export_file` answers a cancelled dialog with "<cancel>",
which `export_stl` and `export_toolpaths_to_obj` took for the file to write (the project save checks it);
ours returns there, as for no path. On 0 / "no", take upstream's and re-run `libslic3r_tests "[stl]"`.

Item BB is a move: the Preview's layer slider posts `EVT_CUSTOMEVT_TICKSCHANGED`, whose handler writes the
slider's ticks into `Model::plates_custom_gcodes` and then invalidates the plate, marks the project dirty,
reloads the preview and refreshes the slice buttons. Ours moves that follow-up into
`Plater::on_layer_gcodes_changed(plate_index, type)`, which the handler calls with the current plate and
MCP's `add_layer_gcode` / `delete_layer_gcode` with theirs (the slider posts its change only when the
preview canvas draws, and only for the plate it shows, so the tools edit the same data by its rules,
`OrcaMCPLayerGcode.cpp`). On "no", take upstream's handler and move its new body the same way.

Item BC: `Plater::priv::reload_from_disk` (the object list's Reload from disk, the plate menu's Reload All)
took its undo step before loading any file, and a file that failed to load made it `return` at once: the
volumes already reloaded from earlier files stayed in the model while the 3D scene (`update()`) was never
refreshed, the rest were not tried, and a reload whose files all failed left an undo step for nothing
(Reload All took its own up front, the same). Ours names the failed file among the others the reload
reports ("Unable to reload"), goes on with the rest, and takes the undo step right before the first volume
changes, named by the caller (`reload_from_disk(snapshot_name)`; Reload All passes "Reload all" and no longer
takes one of its own). A part given another file (the locate dialog's other file, "Do you want to replace
it?") is changed by `replace_volume_with_stl`, which loads the file first: ours hands it the step while none
is taken, so it takes it only once the file loaded (`ReloadUndoStep`), and a replacement that fails is named
among the failed files, where upstream's loop broke off silently. Which volumes it reloads
(`is_reloadable_volume`) and where it finds their files (`reload_sources`) move out of it, unchanged, so MCP's
`reload_from_disk` decides as it does before asking; its locate dialog, Replace 3D file's and Replace all with
3D files' dialogs, and the export dialogs of items
AZ and BA take the tool call's path under MCP (`mcp_answer_path_dialog`: six sites; the locate dialog clears
the answer once read, so a second missing file cancels the reload before anything changed). On "no" or a
non-zero, take upstream's and keep the MCP branches; re-run `slic3rutils_tests "[McpSourceFiles]"`, then
reload two objects, one from a file made unreadable: the other reloads, the scene shows it, one undo step. Since 2026-12 (d64e10f4dd) upstream's `reload_from_disk` returns a
`ReloadResult` and `export_stl` the files it wrote (items BA, BE, BF follow those signatures); the bugs stand.

Item BE: `Plater::export_stl` with a selection (the object menu's Export as one STL / as STLs, and DRC) handled
a single whole object in one branch that ignored `multi_stls`: Export as STLs of one object -- which MCP's
`export_stl` with `one_file_per_object` asks for -- wrote the mesh to the folder's own path, which is no file.
And it returned, after its file dialog, for anything but whole objects, though the menu offers both items for
whole instances (one copy of an object with several, or some of its copies): nothing was written and nothing
said. `Selection::get_selected_object_instances`, which only `export_stl` calls, listed instances for several
whole objects only. Ours takes a single object's Export as STLs through the per-instance branch, into the
folder, and whole instances through the branches that read `get_selected_object_instances`, which now lists
them. (The cube.stl.stl file names upstream fixed itself, 7349ea795b.) On "no", take upstream's and
export one object with `one_file_per_object`: its file is in the folder, as cube.stl.

Item BF: Replace 3D file refuses while a toolbar tool (gizmo) is open ("Please close all toolbar menus first",
`check_gizmos_closed_except`), but Reload from disk and the plate menu's Reload All did not. A painting tool
(supports, seam, color, fuzzy skin) rebuilds its triangles only when the object or its volume count changes
(`GLGizmoPainterBase::data_changed`); a reload replaces each volume with a new one, same object, same count,
so the tool went on showing and painting the old meshes and wrote that painting into the new ones when it
closed. Ours refuses there as Replace does (`Plater::priv::reload_from_disk`, and `reload_all_from_disk` before
its `select_all`); MCP's `reload_from_disk` closes the tool first (`closed_toolbar_tool`). On "no", take
upstream's and re-check a reload with the color painting tool open.

Item BG: the Preview's layer slider takes the plate's layer G-code when it shows the plate
(`IMSlider::SetTicksValues`) and writes back what it holds on any tick change (`GetTicksValues`, the
`EVT_CUSTOMEVT_TICKSCHANGED` handler). Once the plate it showed printed with several filaments, it erased
every filament change from its ticks and posted the change: showing the Preview wrote the user's filament
changes out of the project (an object moved to another filament, a painting), and the edit that made the plate
print with one filament again found them gone. The slicer takes filament changes only on a plate printed with
one filament (ToolOrdering), so they print nothing there and needed no erase. Ours keeps what the slider does
not show -- a filament change then, and a second item on a layer that holds one -- and writes it back with the
ticks (`m_hidden_gcodes`). The clear upstream means (STUDIO-2621, "invalid and doesn't work": a plate printed by
object) stays, narrowed and made at once by the Preview (item BH; its vase half went away with upstream #17054);
the Preview's `check_layers_slider_values` still leaves out of what the slider gets an item above the last layer, as
PrusaSlicer means it to. `SetTicksValues` and `SetModeAndOnlyExtruder` no longer read the app (the Preview passes
whether it shows a G-code file, `SetGcodeOnly`), so `slic3rutils_tests "[LayerGcode]"`
drives the slider without it. On 0, take upstream's and re-run it.

Item BH: STUDIO-2621's clear was made in `SetTicksValues`, which emptied the slider's ticks and flagged a
change event that the next render posts, whose handler writes the slider's ticks into the plate. The Preview
updates the slider twice for one showing (seen live), and the second update read the plate's items back before the
event came: the clear was lost. Upstream also cleared after a vase toggle, comparing the vase mode with a
function-static "last" one shared by every plate and starting at off: the next plate shown after a vase toggle had
its ticks cleared, whatever its own mode, and so had a plate first shown in vase mode (a project opened with one
lost its pauses on its first Preview); and the slider greyed out Change Filament by the print preset's vase mode,
not the plate's own. Upstream #17054 (2026-12) ended the vase half of all this: a vase plate's filament changes
print (since #8404 a change's layer prints flat and the spiral resumes on the next), so the static vase clear, the
vase-mode greying and the `is_spiral_vase` parameter are gone from upstream and from ours (2026-12-06, with the
`spiral_vase` case of `CustomGCode::tool_changes_off`). What is left is the by-object clear: upstream still makes it
in `SetTicksValues`, by the same deferred change event a second slider update loses. Ours makes it in
`Preview::update_layers_slider` on the plate's layer G-code before the slider reads it, deciding by
`clears_plate_layer_gcode` (`TickCode.cpp`, by object). What follows a tick edit -- the plate's slice
invalidated, Print and Export off, the project changed (`Plater::on_layer_gcodes_changed`) -- still runs deferred, as
the change event did: a slice made before the Preview cleared the items has them in its G-code.
The first two counts are 0 and "no" now, upstream's own fix; on "yes" for the third, upstream still clears by
object through the deferred event: re-run `slic3rutils_tests "[LayerGcode]"`, then show a by-object plate's
Preview: its items go, once.

Item BI: `Print::extruders(true)` and `PartPlate::get_extruders(true)` count the plate's filament changes among
the filaments it uses, all of them, though the slicer takes them only on a by-layer plate whose objects print
with one filament, in MultiAsSingle mode (`ToolOrdering`): a change on a plate printing with several filaments
-- which item BG keeps -- or by object made a filament the plate never prints used (the prime tower's
filaments and size estimate, the filament grouping, the plate's filament maps). Vase mode was once the same kind of
disagreement -- the slicer took a vase plate's changes while the slider hid and cleared them -- and upstream #17054
(2026-12) settled it by accepting them everywhere (a change's layer prints flat, #8404); ours followed the same day:
vase mode is not a reason anywhere. Ours has one rule, `CustomGCode::tool_changes_off` (by layer, several filaments
on the printer, one printed by the objects, MultiAsSingle), which `ToolOrdering`,
`Print::extruders`, `PartPlate::get_extruders`, the Preview's slider (item BJ) and MCP's `layer_gcodes` ask. No filament change ever
becomes a color change: `ToolOrdering::assign_custom_gcodes` skips every one (its `tool_changes_as_color_changes` is
never read for them), so one on a project of one filament, like one to the filament already printing there, writes
nothing (`CustomGCode::tool_change_effects`, which MCP reports by). The plate cannot tell which feature filaments print
(walls, infill, top and bottom surfaces: only the slicer's regions know), so it counts its objects' filaments from
their parts and layer ranges (`ModelVolume::get_extruders`, as `Print::object_extruders` reads them), and only of
the objects the slicer prints: an instance here that is printable -- the object's flag, the instance's, inside the
plate's build volume by the same test, against the volume the plater gives the slicer (`PartPlate::slicer_prints_instance`,
`slicing_build_volume`, `ModelInstance::calc_print_volume_state`; on a round bed an object in a corner of the plate's
square is on the plate, not inside the volume); instances on other plates are outside it. The volume is built once
per call, and only when the plate's own reasons (by object, one filament, another mode) leave the objects
to decide. That is the fewest filaments the slicer counts, so the plate lists a
change the slicer may take and never misses one it takes; where a feature's filament keeps the slicer from taking it,
the plate lists a filament that does not print, as upstream lists every change. On 0, take upstream's and re-run
`fff_print_tests "[MultiFilament]"` and `slic3rutils_tests "[LayerGcode]"`.

Item BJ: the Preview's slider hides a plate's filament changes when its parts print with more than one filament
(`update_layers_slider_mode` compared `get_extruders_without_support`, which expands a mixed slot into its
components), while the slicer takes them when its objects print with one (`Print::object_extruders`, a mixed slot
counted once, a feature's filament counted where the feature prints): a plate printing with a mixed slot printed a
filament change the slider hid, and one whose walls or infill print with another filament showed a change that
printed nothing. Ours shows them by the slicer's rule (`CustomGCode::tool_changes_hidden`), with the shown plate's
Print's own count. On "no", take upstream's and re-check a mixed slot's plate with a filament change: shown in the
Preview and in its G-code.

Item BK is a move: `Plater::save_project` chooses the file (its dialog, or the project's name) and then writes it,
names the project, removes its backup and marks it saved. Ours moves the second half, unchanged, into
`Plater::save_project_as(filename)`, which `save_project` calls and MCP's `save_project` and `export_3mf` save
through (`save_project_to`, `OrcaMCPServer.cpp`): `export_3mf` wrote the file and named the project only, so the
project stayed marked unsaved, and `save_project` named it before saving, so a failed save renamed it. On a
non-zero count, upstream has its own; on changes to `save_project`, move them the same way.

Item BM is a hook, not a fix: MCP's `export_gcode` waits for the plain `.gcode` it asked the app to write in the
background, so `Plater::priv::on_process_completed` tells the call's `OrcaMCP::GcodeExportOutcome`
(`mcp_gcode_export`, set by `export_gcode_to_file` when the export is scheduled) whether the export was written,
failed with which words, or was cancelled, and, while the call still waits for it (`hand_to_waiting_call`, which the
call's `stop_waiting` closes), captures its error dialog under a `McpDialogSuppressionGuard`: the call answers the
error, and the dialog would wait for nobody. That error goes to the capture even while a GUI popup menu is open,
where upstream queues it for the menu to show once it closes (`completion_error_route`, in upstream's
`m_tracking_popup_menu` test): queued, it opened its dialog after the call had answered it. Once the call has stopped
waiting (answered `export_started`), the dialog shows as for the GUI's own exports, the popup menu's queue included,
and `get_slicing_status`'s `last_export` records the end. The end is recorded right after the error is routed, before
the scene update, so the call's wait after a hand-off never includes it. The pointer is
let go where the process reset takes the export off without a completion (`priv::reset`,
`delete_all_objects_from_model`: `drop_mcp_gcode_export`), so a later GUI export is never taken for it. The GUI's own
exports are unchanged. On upstream changes to `on_process_completed` or those resets, keep the hooks; re-check
export_gcode to a folder that does not exist: an error answer, no dialog.

Item BN is a feature, not a fix: a Flashforge print can ask for the three switches its own start screen offers --
flow calibration, leveling, time-lapse. Upstream's `Flashforge::upload_local_api` reads all three from `extended_info` keys its
send dialog spells by hand (flow calibration since 5c671c7995, offered by printer model). Ours carries them in one type, `FlashforgeApi::PrintOptions`, which every sender (the send dialog,
`send_to_printer`, `print_printer_file`, the printer agent) builds through `make_upload_extended_info` and the upload
and `printGcode` read back (`read_upload_print_options`, `make_print_gcode_payload`); once the printer accepts a
start, the upload (with `printNow`) and `print_gcode_file` record it for `get_printer_status`
(`FlashforgeLocalApi::print_start_log`). Ours drops upstream's dialog checkbox block for its own (item BP). On a change, keep one spelling of the keys, take upstream's where they agree, and re-run
`slic3rutils_tests "[flashforge]"`.

Item BO: `FlashforgePrintHostSendDialog::EndModal` saved its boxes with `app_config->set("recent", key, on ? "1" :
"0")`. A string literal converts to `bool` (a standard conversion) before `std::string` (a user-defined one), so
that call takes `AppConfig::set`'s bool overload and stores "true" whatever was ticked; `init` then read the box as
on only for "1", so every dialog after the first Send started with leveling and time-lapse off. Ours saves and
reads the print options through `remember_flashforge_print_options` / `remembered_flashforge_print_options`
(`PrintHostDialogs.cpp`), which write "1" or "0" as strings and take an older build's "true" for no choice, and
the dialog starts with all three off and offers flow calibration first, as the printer's start screen does
(item BN). Each box, the material station's too, is saved the moment it is toggled, not in `EndModal` on Send (the
user's decision, 2026-09-29: Cancel and the close box keep the latest state too), and the station box is read back
(`remembered_flashforge_material_station`), where upstream always started it from "has a station". The overload
that made every such literal "true" is fixed at its root, upstream since 2026-10 (#16092, closing our issue #15994). On a 0 for the first count, take upstream's
save and re-run `slic3rutils_tests "[FlashforgeSendOptions]"`; on a 0 for the second, compare its defaults with the
user's decision (all off, each box as last left in the dialog).

Item BP is a feature: the Print button's Flashforge path (`Plater::priv` before `FlashforgePrintHostSendDialog`) reads
the printer's `detail` for its material slots (`Flashforge::fetch_material_slots`); ours also returns the `pid` from that
answer (`product_id`, a defaulted argument) and hands it to the dialog, which offers flow calibration only where
`FlashforgeApi::start_screen_offers_calibration` knows the start screen does (the Creator 5 and 5 Pro) and sends a
remembered tick nowhere else (`sent_flashforge_print_options`). On a non-zero, upstream tells the dialog the machine
itself: use its value in the same predicate and re-run `slic3rutils_tests "[FlashforgeSendOptions],[flashforge]"`.

Item BS is a feature, not a fix: an agent's launch (`ORCAMCP_SKIP_CLOUD_LOGIN`) has nobody at the screen, and on
2026-09-30 an agent's Linux launch waited for good on the SSL prompt `GUI_App::on_init_inner` shows before the MCP
server starts: the Linux build's OpenSSL looks for its CA bundle in the build machine's folders, so every fresh
profile gets it. Ours leaves out each startup dialog on such a launch through `GUI::agent_launch_leaves_out`, which
logs what it left out: that prompt (as its Yes), the network plugin download in `post_init`, the setup wizard
(`config_wizard_startup`), the startup `check_new_version_sf`, the offer to migrate legacy filament presets
(`check_legacy_user_filament_presets`, also asked after the cloud presets are pulled; Help > Migrate Filament Presets
still offers it), the pre-2.4.0 profile-sync notice, and `load_language`'s missing-locale box (the app still exits). A
launch by a person is unchanged. On a non-zero count upstream has an agent-launch path of its own: compare. When
upstream adds a startup dialog, give it the same guard.

Item BT: upstream's `HttpServer` ends the status line and every header of a reply with a bare LF
(`std::endl`), where HTTP/1.1 requires CRLF. Browsers take it (the login callbacks), strict clients do not:
Node's parser refused every reply ("Missing expected CR after response line"), so the MCP TypeScript SDK and
Claude Code's `type: "http"` could not connect to `/mcp`; only the Python bridge, which is lenient, could. And
it reads each request line up to its CR, dropping the LF only when that came in the same read: an LF that
arrived later began the next line, which then named no header (a request split between the two lost its
`Host`, and the request guard refused it). Ours writes every reply through `HttpServer::Response::write_message`
(CRLF, `Content-Length`, and `Connection: close`, since the server closes every connection after its reply)
and reads lines up to CRLF. Our other `/mcp` transport changes are features: the handler gets the request's
headers (`RequestHandlerFn`'s `http_headers`), a notification is answered 202 with no body
(`ResponseAccepted`), and a GET for an event stream 405 (`OrcaMCPTransport.hpp`). For each 0, take upstream's
and re-run `slic3rutils_tests "[HttpServer],[McpTransport]"`, then connect with the MCP TypeScript SDK
(`StreamableHTTPClientTransport`: connect, listTools, callTool, close).

Item BU: upstream's CI compiles through ccache in depend mode (`CCACHE_DEPEND=1`) with the precompiled header
allowed (`pch_defines` sloppiness). On Windows depend mode hashes the headers MSVC reports, and MSVC reports none the
precompiled header supplied, `libslic3r_version.h` among them: after a version bump every source that did not change
came back from the cache compiled with the old version (v2.5.0.11-dev's first Windows build answered
`get_server_info` with 2.5.0.10-dev, and its installer's update check would have read the same). Ours hashes
`version.inc` into every Windows compile (`CCACHE_EXTRAFILES`), so a bump rebuilds everything once. A change to any
other header inside the Windows precompiled header (`src/libslic3r/pchheader.hpp`, `src/slic3r/pchheader.hpp`) is
missed the same way; it does not change the version, so this does not cover it. On a non-zero, upstream hashes something
itself: check that it covers the version, and re-check that a bump's Windows build reports the new version.

Item BW is a move: upstream's texture displacement jobs (`TextureDisplacementBakeJob`, `TextureDisplacementPrepareJob`) do
their work inline -- `process()` runs the displacement or the prepare loop against the job's own copies, and `finalize()`
commits it to the live model, shows the "produced no displacement" error and the budget notification. MCP's bake needs the
same three steps apart, as `repair_mesh` has them (`FixModelByCgal.hpp`). Ours moves each body, unchanged, into free
functions the job and MCP both call: `capture_texture_bake` / `plan_texture_bake` / `texture_bake_applies_to` /
`texture_bake_moved` / `apply_texture_bake` and `capture_texture_prepare` / `plan_texture_prepare` /
`apply_texture_prepare`, with `queue_texture_displacement_bake` taking the captured input. The apply steps show no dialog and
push no notification (`finalize()` still does both, from the outcome); a prepare applied with an empty `snapshot_name` takes no
undo step, so a bake can share the step of the prepare before it; `TexturePrepareScope` moves out of the gizmo into the prepare
job's header. Three small additions stand beside the move: `same_texture_layers` (the bake's layer comparison, which `texture_bake_applies_to` kept local, exported so `texture_prepare_applies_to` -- the prepare's "input still describes the model" check, which the panel never needed -- compares layers the same way) and the static `GLGizmoTextureDisplacement::standard_prepare_params(budget_k)` (the Standard bake's remesh and subdivision recipe from the `STD_*` constants, called by the panel's Bake and its stage debug and by MCP's classic bake, so the recipe has one copy). On a 1, upstream still has the inline code and ours stands; on a 0, upstream changed that code: redo the move on its version and re-run `slic3rutils_tests "[TextureObject],[TextureDisplacement]"`.

Item BX is a move: the texture panel's bake inputs and layer logic were members of the gizmo over its selection
(`texture_volume()`, `texture_parts()`, `painted_parts()`, `layers_for_part()`, `texture_anchor()`, `resting_drops()`,
`prepare_texture_frame()`, `remove_texture_layer()`, `swap_layer_slots()`, `move_texture_layer()`, `mark_seam_path()`,
`cut_island()`, Join, `smooth_model()`), and the palette composition lived in `cached_palette()` and `color_settings_for()`.
Ours moves the model half of each into `GUI/TextureDisplacementObject.{hpp,cpp}` (no wx, no app: `texture_stack_owner`,
`texture_parts`, `painted_texture_parts`, `layers_for_part`, `texture_anchor`, `resting_drops`, `prepare_texture_frame`,
`remove_texture_layer`, `swap_texture_layer_slots`, `texture_layer_move_swaps` / `move_texture_layer`, `seam_path_edges`,
`cut_island_seams`, `join_target`, `island_group_of`, `join_island_groups`, `smoothed_baked_mesh`), keeping the gizmo's members as one-line callers over
`m_c->selection_info()->model_object()` plus the panel's own caches (thumbnails, expanded flags, active and picker slots), and
adds the public statics `palette_inputs` / `compose_palette` / `color_settings` beside `make_palette` (the panel's two-level
cache stays: `cached_palette()` calls `compose_palette`, `color_settings_for()` keeps its cache). `filament_palette()` gained
an overload taking the extruder colours and the bundle, so a caller reads the app on the main thread itself. On a 1, upstream still has the inline code and ours stands; on a 0, upstream changed
that code: redo the move on its version and re-run `slic3rutils_tests "[TextureObject],[TextureColorPalette]"`.

Item BY: a join group's id is its lowest member's chart number (`join_island_groups` relabels to the lower of the two). The
panel's Unjoin set only the chart's own entry to its number, so unjoining the group's lowest chart left the others in the
group named after it, still "joined" to a chart that had left. Ours calls `unjoin_island` (`TextureDisplacementObject.cpp`,
which MCP's `set_texture_unwrap` calls too): when the chart is its group's name, the others take the next-lowest member's
number. On a 0, upstream fixed the line: take its version and re-run `slic3rutils_tests "[McpTexture]"`.

Item BZ is a feature, not a fix: `ModelVolume::texture_uv`, a part's own UV channel (three corners per triangle, loaded
from an OBJ with its material library), is what a `model_uv` texture layer maps through, and upstream's 3MF writer never
saved it: after a save and reopen the layer fell back to triplanar. Ours writes one `texture_uv="u1 v1 u2 v2 u3 v3"`
attribute per triangle of a part that has a channel (`%.9g`, like the vertices), beside `paint_color` and the texture
masks, and reads it back in both of `bbs_3mf.cpp`'s importers (a channel is taken only when every triangle of the part
carried a valid one; the reader's flip of an inside-out mesh swaps the channel's corners with the mesh's; the exporter
shares one mesh between volumes only while their channels are equal). The 3MF Materials extension's
`m:texture2dgroup` was not used: it needs a texture resource a part with only UVs does not have, and the importer
ignores `pid`/`p1`/`p2`/`p3` by design. An older build ignores the attribute, as it does the texture paint ones. Offered
upstream as a pull request (code in `bbs_3mf.cpp` and `tests/libslic3r/test_3mf.cpp` only). On a non-zero count,
upstream has its own: take it and re-run `libslic3r_tests "[3mf]"`.

Item CA: the texture bake runs on a thread of its own (the panel's job, MCP's HTTP thread) and is stopped through a
progress hook it asks, from that thread only (a TBB worker would read another thread's cancel check). Upstream's pipeline
asked it between stages and, inside a stage, only in subdivision's passes and decimation's collapse loop: "align edges"
(`flip_edges_to_height`), "displace" (`apply_displacement`, whose progress argument nothing read), the decimation's
setup, regularize, relocate, `resolve_t_junctions` and the colour pass ran for seconds at a time unasked. A 0.12 mm bake
under MCP's 30 s wait cap ran 128 s before it answered, and with a 2.5 s cap 48 s; on the -O0 build a 0.2 mm bake of a
painted cube went 6.6 s in "align edges" and 2.9 s in "displace" with no ask. Ours puts `StopPoll` / `parallel_chunks`
(`TextureBake/TextureBakeCancel.hpp`) in every stage: a serial loop asks every 4096 iterations, a parallel one is handed to
TBB 16 k items at a time with the ask between chunks on the calling thread, and a stage that sees the stop returns at once
with output the pipeline throws away (`run_pipeline` asks again after each stage, sticky, and returns `canceled`; the v2
entry returns `{}` and the classic path's loops and the colour pass do the same). Results are unchanged when nothing
stops: checked by hash against the old code and held by the tests asking-vs-not-asking. The same for the preparing
functions: `MeshBoolean::cgal::remesh_isotropic` takes a `stop` and polls through its edge-constraint map, which every
CGAL stage (split, collapse, flip, relax, project) reads on the calling thread -- a throw leaves the private copy and the
input comes back, as on a failure -- and `subdivide_mesh_uniform` and the adaptive subdivision's scoring take the hook.
Measured on the -O0 build: the longest ask-free stretch of a 0.2 mm bake fell from 6.6 s to 0.4 s; a cancel at any time
in a 0.15 mm bake (about 40 s) takes 0.13-0.16 s; a remesh that runs 48 s stops in under a second. Still uncancelled:
single calls into libraries -- TriangleSelector's constructor, `deserialize` and `get_facets_strict` (about 2.7 s per
800 k triangles in the classic pipeline), `its_face_neighbors`, the unwrap, `cut_mesh_at_steps`, the PNG decode and the
CGAL conversions around the remesh -- which are linear and bounded by the shutdown rule in "Shutdown". On a 1 (upstream still lacks the checks)
keep ours; on a 0 for one, upstream added its own polls in that stage: take upstream's and re-run `libslic3r_tests "[cancel]"`.

Item CB is a feature, not a fix: MCP's `render_plate_view` draws with a shader of its own, `mcp_render`
(`resources/shaders/{110,140}/mcp_render.*`): the `thumbnail` shader plus a clipping plane (the section view, item CC),
a single raking light and a switch for the second light. Ours registers it in `GLShadersManager::init` right after
`thumbnail`, as an optional shader: one that does not build on a driver is logged and left out of the startup error
list, and the render falls back to `thumbnail` and says so (`shader_fallback`). The probe counts upstream's own `mcp_render`: 0 is the
expected answer. A non-zero means upstream has a shader of that name: compare it with ours and re-run `slic3rutils_tests "[RenderShaderFiles]"`.

Item CC is a move: `GLCanvas3D::_get_section_view_plane` swept the section view's plane along its normal across the
bounding sphere of the view's volumes (0 = the end the normal points to, 1 = the opposite end) inline. Ours moves that
arithmetic, unchanged, into the static `GLCanvas3D::section_view_plane(box, normal, ratio)`, which the member calls and
MCP's `render_plate_view` `section` (`"app"` and the ratio form, `OrcaMCPPlateUtils.cpp`) calls too, so the render cuts
where the window does. The probe counts upstream's own `section_view_plane(const BoundingBoxf3`: 0 is expected. A non-zero means upstream
has a function of that name; and when upstream changes `_get_section_view_plane`'s arithmetic, redo the move on its version. Re-run
`slic3rutils_tests "[RenderSection]"`, whose "section view's plane sweeps the bounding sphere" test holds it to numbers
written by hand. The cut faces themselves are ours (`OrcaMCPRenderSection.cpp`): upstream's `MeshClipper` caps each model
part on its own and subtracts no negative volume, ours unions the parts and subtracts them, as the slicer prints.

Item CD is a feature plus a hook: MCP's `render_plate_view` `texture_preview` draws a textured object as its bake would make it,
starting from the texture panel's own preview (`GLGizmoTextureDisplacement::queue_preview_job`, the v2 bake with no triangle
budget, `v2_max_triangles_k = 0`) but planned with the render's cap (1 M triangles) as the budget (`preview_input`), so a
preview over the cap is simplified to fit rather than thrown away and the budget's own decimation, bands included, shows as
in the bake; `texture_preview: {resolution_mm, budget_k}` previews a given bake exactly; for a classic part the standard
preparation first (`plan_texture_prepare` on a copy, as `bake_texture_displacement` does). On a 0 for the first count (1 expected), upstream changed what the panel previews: re-read
`queue_preview_job` and match `preview_input` (`OrcaMCPTexturePreview.cpp`), then re-run `slic3rutils_tests "[TexturePreview]"`.
The previews are kept between calls in `texture_preview_cache()` by a content key (never the captured meshes or images; 4 objects,
2 M triangles), so `Plater::priv::reset` and `delete_all_objects_from_model` call `OrcaMCP::drop_texture_previews()`; the second
count is upstream's own `drop_texture_previews`, 0 expected; when upstream moves or renames those resets, put the call back where a project is closed. The Job files' `same_bake_volume` /
`same_bake_options` (shared with `texture_bake_applies_to`) and the image-aside `same_texture_layers` are the fork's own.

Item CE: upstream's plugin permission prompt (`PluginAuditManager.cpp`, `show_permission_dialog`) is a `MsgDialog` with
Yes and No, and MCP's suppression answers such a prompt Yes: a plugin asking for network or file access inside a tool
call would have been granted it. A security prompt is the user's alone. Ours, under suppression, denies the request and
records it in the call's `info_messages` ("No: an agent cannot grant a plugin access ..."), naming where the user grants
it. On a 0, upstream changed how the prompt is shown: put the check back in front of it.

Item CF: upstream's geometry import (fa5f7e3db4, #17050) asks how to load an AMF or a CAD 3MF, how to tessellate and
name a STEP, and how to clean names with characters the app cannot use. It skips those dialogs for a silent load
(`LoadStrategy::Silence`) only; MCP's `load_model` loads under dialog suppression, which answered them Cancel, and nothing
loaded. Ours treats suppression as a silent load there: the options the user saved answer the dialogs
(`mcp_answer_geometry_import_options`, and the saved name rule), and the call's `info_messages` names them. `load_model`'s `import_options` answers them instead for one call
(`ScopedGeometryImportRequest`, `OrcaMCPGeometryImport.cpp`; the call's choices win, nothing is saved; a STEP's tessellation keeps
the saved values). On a non-zero
count, upstream has a function of that name: compare.

Item CH is a move: upstream's `Plater::rename_plate` (ab24043937) takes its snapshot, sets the plate's name and then, when the
rename invalidated a slice whose G-code uses `{plate_name}` and the plate is the current one, refreshes the slice buttons and
starts one re-export (or schedules the auto-reslice). Ours moves everything after `set_plate_name`, unchanged, into
`Plater::refresh_after_plate_rename(plate_index, slice_was_valid)`, which `rename_plate` calls and MCP's `set_plate_settings`
calls after its own `set_plate_name`, inside its one undo step, answering `slice_invalidated: true` when the plate's slice was valid
before the rename and is not after. The probe counts upstream's own `refresh_after_plate_rename`: 0 is expected. On a non-zero,
upstream has a function of that name; and when upstream changes `rename_plate`'s refresh, redo the move on its version. There is no
unit seam (it needs the Plater): check live by renaming a sliced plate whose filename format uses `{plate_name}`.

Item CI is a move, plus a dependency: Connect in Preferences writes AI apps' entries to run the bridge with the
Python the app ships for upstream's plugin system (`deps/python3`), found by upstream's `find_bundled_python_home` and
`find_python_executable` (`PythonInterpreter.cpp`), which upstream keeps in an anonymous namespace. Ours moves them,
bodies unchanged, into `Slic3r` and declares them in `plugin/BundledPython.hpp` (a header of its own, so
`MCPClientConfig` does not include Python's C headers). On a non-zero first count, upstream exports them itself: use its
declaration and drop ours. On a 0 second count, upstream no longer copies the runtime into the build: Connect would fall
back to the system's `python3` on every platform (the Linux AppImage's path, `choose_interpreter`), which most Windows
and macOS users lack -- re-check `MCPClientConfig::bridge_interpreter` before merging, and re-run
`slic3rutils_tests "[McpClientConfig]"`.

Item CK is a change: upstream's own MCP server (`src/slic3r/GUI/Mcp`, see "Upstream's own MCP server") defaults to a
port in OrcaMCP's 13618-13627 (13619 on 2026-12-06), so with both on, one took the other's port. Ours sets
`kDefaultPort` to 13628 in `McpOptions.hpp`, and `tools/mcp/orca_mcp.py` with it. On any upstream value other than 13628,
keep ours at 13628 and re-run `slic3rutils_tests "[Mcp]"` (`test_mcp_config.cpp`, "the endpoint's port is the option's,
then the setting's, then the default") and `automation_tests "[Mcp]"` (`test_mcp_setup.cpp`).

Item CL: upstream's #18146 (3143363b63, 2026-12-04) gave every printer model outside Bambu Lab a generated
`model_id`, `slug(vendor)-slug(name)`, and made the profile check require it. A sliced 3MF carries the id as
`printer_model_id` in `Metadata/slice_info.config` (`Preset::get_printer_type`), and Flashforge's firmware
(2.0.0, Creator 5 Pro) refuses a file whose id it does not know: "Printer model mismatch, please re-slice"
(E0169). v2.6.0.4-dev shipped the generated ids and every print sent to a Creator 5 Pro was refused
(2026-12-07). Ours puts back the 13 Flashforge ids from before it (`Flashforge-Creator-5-Pro` and the
rest; bundle 02.04.00.16) and exempts Flashforge from the generated-id rule as Bambu Lab is
(`DEVICE_MODEL_ID_VENDORS`, `scripts/orca_profile_tool.py`; `scripts/tests/test_model_id.py`). On a
non-zero, upstream restored the ids: take its files and its exemption, drop ours, and re-run
`python3 -m unittest discover -s scripts/tests -t scripts -p 'test_model_id.py'`. While it is 0, every
upstream bump of `Flashforge.json` conflicts with ours: keep the higher version, and keep the ids.

Item CM: with `enable_extra_bridge_layer` on, `PrintObject::detect_surfaces_type` builds the second bridge layer by
clipping every stInternal surface of the layer above a bridge with all the layer's bridges, and the result with all its
top surfaces (`intersection_ex(p_up, polygons_bridge)`, `diff_ex(overlap, same_layer_top_expanded)`): Clipper calls over the
whole layer, once per island. A flag base of 4,509 hexagons sat for 40-90 minutes at 25%, "Generating infill regions"
(2026-12-10). Ours moves the loop body, unchanged, into `split_second_bridge_layer` (`ExtraBridgeLayer.cpp`), which gives
each island only the bridges and top surfaces whose box overlaps its own, inflated past the safety offset: exact, since a
farther polygon cannot reach it and a hole's box lies inside its contour's. That plate now slices in 55 s. On a 0, upstream
changed that code: compare, and re-run `libslic3r_tests "[ExtraBridgeLayer]"` (same surfaces as the old body, and time in
proportion to the islands) and `fff_print_tests "[InternalBridge]"`.

Item CN is a move: upstream's Mesh Boolean gizmo (#17789) copies what it reads into its job, runs the boolean in the job's
`process()` and applies the result in `apply_part_result` / `apply_object_result`, all inside the gizmo. Ours moves the three
steps, bodies unchanged, into free functions in `GUI/MeshBooleanOps.{hpp,cpp}` -- `capture_mesh_boolean_parts` /
`capture_mesh_boolean_objects`, `plan_mesh_boolean`, `mesh_boolean_applies_to`, `apply_mesh_boolean` -- with the
operation and target enums; the gizmo keeps its lists, its selection checks and what it selects after, and calls them, as
MCP's `mesh_boolean` does (`OrcaMCPMeshBooleanTools.cpp`). On a 1, upstream still has the inline code and ours stands; on a 0,
upstream changed it: redo the move on its version and re-run `slic3rutils_tests "[McpMeshBoolean]"` and
`libslic3r_tests "[MeshBoolean]"`.

Item CO: the Print Host dialog's name field takes a folder, "Models/PETG/Cube", which each host's upload sends from
`upload_path.parent_path()` (OctoPrint's `path` field, and so on), and upstream's printer agents split it the same way since
f147b6f76e. Upstream's `Moonraker` print host worked it out and never sent it: the file landed in the storage's root. Ours sends it
as Moonraker's `path` field. MCP's `send_to_printer` reads its `file_name` by upstream's rule (`split_upload_path`) and refuses a
folder on a host that uploads by name only (`OrcaMCPUploadPath.cpp`). On a 1, upstream sends it itself: take its line and re-run
`slic3rutils_tests "[PrintHost],[McpUploadPath]"`.

Item I is not a fork patch -- we deliberately carry nothing for it (see
`docs/superpowers/plans/2026-09-17-next-release-plan.md`, Stage 3). It is here so the sync notices
when <https://github.com/OrcaSlicer/OrcaSlicer/issues/15758> closes.

### The Design (CAD) tab — check its state after every sync

Upstream's experimental Design tab (PR #15238, in since v2.5.0.7-dev, off unless Preferences' "CAD feature
(experimental)" is ticked) is **not ready**, and the user decided on 2026-09-30 not to invest in it: no MCP tools
for it, no fixes to it, no work on its agent tools. Its socket (`src/slic3r/GUI/CAD/McpControl.cpp`) and
`tools/orca_cad_mcp_bridge.py` are gone since 2026-12: its tools are now part of upstream's own MCP server (the
`Design` tool group, `src/slic3r/GUI/Mcp/Tools/Design*.cpp`, see "Upstream's own MCP server"). We ship it as
upstream has it. After every upstream sync, report its state to the user in a few lines, so the decision can be
revisited when it matures:

```bash
PREV=<the upstream commit the last sync merged>   # e.g. 52f4c68c41 before v2.5.0.7-dev, 72cfe71b81 after it
git log --oneline $PREV..upstream/main -- src/libslic3r/CAD src/slic3r/GUI/CAD src/slic3r/GUI/Mcp/McpToolsDesign.hpp 'src/slic3r/GUI/Mcp/Tools/Design*' tools/mcp/cad_gui.py 'tools/mcp/test_cad_*'
gh issue list -R OrcaSlicer/OrcaSlicer --state all --search "Design tab OR CAD sketch" --limit 20
gh pr view 15238 -R OrcaSlicer/OrcaSlicer --comments | tail -40   # crash and breakage reports
git show upstream/main:src/slic3r/GUI/Operations/PreferenceOps.cpp | grep -c 'CAD feature (experimental)'   # still experimental? (1 = yes)
```

Say what changed (fixes, new verbs on its socket, crash reports still open, whether it is still experimental),
whether it now looks stable, and nothing more; the user decides. On 2026-09-29 it was crashy on macOS while
sketching, most of its tools untested by its author, and upstream's only changes since its merge were build fixes.

### Upstream pull requests we wait for — check at every sync

Upstream changes the user is waiting on. At every sync, check each and report its state to the user first in
the sync report, before the new features. When one has merged and the merge brought it in, say so, and say what
the user can stop doing.

```bash
gh pr view 17404 -R OrcaSlicer/OrcaSlicer --json state,mergedAt,mergeCommit -q '"#17404 \(.state) merged \(.mergedAt) \(.mergeCommit.oid)"'
```

- **#17404, gantry movement direction for print by object** (opened 2026-11-09 by noobydp). The Creator 5 Pro's
  gantry spans the bed front to back and moves left to right; Orca assumes the opposite, so its by-object arrange and
  collision check pass layouts the gantry hits. The PR adds a "Gantry movement direction" printer setting, X in the
  Creator 5 / 5 Pro profiles. On 2026-11-09 a by-object print on the user's Creator 5 Pro hit an earlier object and
  bent an extruder; until the fix is in a release, **the user does not print on the right side of the plate in
  by-object mode**. Neither it nor Flash Studio (1.7.16, same profile values and empty tool-change G-code) covers
  the firmware's own travel to a tool dock, which the slicer never sees. When it merges: after the sync, check that
  the Creator 5 Pro profiles select X, arrange two tall objects by object, and tell the user. Remove this entry
  once it has shipped in an OrcaMCP release.

### Alternative: Rebase (cleaner history)

```bash
git fetch upstream
git checkout mcp
git rebase upstream/main
git push origin mcp --force-with-lease
```

---

## Future Enhancements

Post-release features will be driven by user feedback. See GitHub Issues for current requests.
