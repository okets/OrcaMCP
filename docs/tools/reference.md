# OrcaMCP Tools Reference

Reference for the MCP tools available in OrcaMCP. The authoritative tool count and the
command that regenerates it live in `CLAUDE.md`, so it is not repeated here.

The table below is every tool, grouped by the category each one declares in the registry; the
same grouping is what `get_server_info` returns: the tool names by default, and a one-line summary
per tool with `section: tool_summaries`. Several tools
it lists -- `get_filaments`, `set_mixed_filament`, `get_flush_volumes` among them -- have no
dedicated section below yet.

**A call that changes nothing leaves the scene alone.** Setting what is already there -- the
filament an object already prints with, the printable state it already has, a move by zero, a
rotation of 0 degrees, a scale of 1, the prime tower's own position, the brim ears or paint a
volume already carries, a slot's own colour, flush volumes or mixed-filament recipe, the name it
already has -- takes no undo step (one would drop the redo stack) and marks no plate unsliced, so a
finished slice stays finished. The object and scene tools say which it was with `changed`
(`set_object_printable`, `set_object_filament`, `rename_object`, `set_brim_ears`, `move_object`,
`rotate_object`, `scale_object`, `mirror_object`, `transform_objects` per entry,
`set_prime_tower_position`, `set_mixed_filament`), the painting tools with `annotation_changed`, the
resets with their counts.

**A call is held to the tool's schema.** An argument a tool does not take, a required one left out,
or arguments that are not an object are refused before the tool runs, with JSON-RPC error -32602
naming the problem and what the tool takes -- never ignored, so a misspelled argument cannot turn
into a call that reports success and changes nothing. See [Error Handling](#error-handling).

## Quick Reference Table

| Category | Tools |
|----------|-------|
| **Scene** | `get_scene_info`, `new_project`, `load_project`, `restore_unsaved_items`, `save_project`, `export_3mf`, `export_stl` |
| **Models** | `load_model`, `auto_orient`, `arrange_objects`, `get_object_info`, `get_mesh_health`, `repair_mesh`, `get_object_components`, `rename_object`, `set_object_printable`, `split_object`, `add_primitive_object`, `add_volume`, `set_volume_type`, `assemble_objects`, `merge_parts`, `mesh_boolean`, `invalidate_cut_info`, `reload_from_disk`, `replace_volume_with_file` |
| **Transforms** | `move_object`, `drop_to_bed`, `rotate_object`, `scale_object`, `mirror_object`, `flatten_object`, `clone_object`, `set_instance_count`, `fill_bed_with_instances`, `cut_object`, `delete_object`, `transform_objects` |
| **Plates** | `add_plate`, `select_plate`, `delete_plate`, `order_objects`, `set_prime_tower_position`, `set_plate_settings` |
| **Config** | `get_presets`, `install_presets`, `get_edited_presets`, `get_config_values`, `select_preset`, `apply_config`, `clone_preset`, `save_preset`, `delete_preset`, `reset_preset`, `get_valid_config_keys`, `get_preferences`, `set_preferences` |
| **Per-Object** | `get_object_config`, `set_object_config`, `reset_object_config` |
| **Layer Ranges** | `get_object_layer_ranges`, `set_object_layer_range`, `delete_object_layer_range` |
| **Filaments & colour** | `get_filaments`, `add_filament_slot`, `delete_filament_slot`, `set_object_filament`, `set_mixed_filament`, `delete_mixed_filament`, `set_filament_color`, `get_flush_volumes`, `set_flush_volumes`, `auto_calc_flush_volumes`, `get_toolchanger_config`, `suggest_color_mix`, `get_color_palette` |
| **Painting** | `paint_object`, `remap_paint`, `get_object_paint`, `clear_object_paint`, `set_brim_ears`, `pick_facet` |
| **Texture displacement** | `get_texture_library`, `delete_user_texture`, `get_texture_displacement`, `set_texture_displacement`, `get_texture_unwrap`, `set_texture_unwrap`, `bake_texture_displacement`, `prepare_texture_mesh` |
| **Slicing** | `slice_all`, `cancel_slice`, `wait_for_slice` (bridge-only), `get_slicing_status`, `export_gcode`, `get_print_estimate`, `add_layer_gcode`, `delete_layer_gcode` |
| **Visualization** | `render_plate_view`, `get_preview_base64`, `set_gcode_view_type`, `show_view` |
| **Printers** | `get_printers`, `select_printer`, `add_physical_printer`, `discover_printers`, `send_to_printer`, `get_printer_status`, `printer_control`, `list_printer_files`, `print_printer_file`, `match_project_to_printer` |
| **Adaptive** | `apply_adaptive_layer_height`, `clear_adaptive_layer_height` |
| **History** | `undo`, `redo` |
| **Info** | `get_server_info`, `quit_app`, `start_orca` (bridge-only), `list_instances` (bridge-only), `select_instance` (bridge-only) |

---

## Information Tools

### get_server_info
The tool catalogue and the server's documentation. The catalogue is generated from the tool
registry on every call, so it names every tool the build has, bridge-only ones included. The
default response lists the names only, so it stays under its 6 KB cap however many tools there are;
each tool's one-line summary is the `tool_summaries` section.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `section` | string | No | `tool_summaries`, `concepts`, `suggested_flows`, `tool_examples`, `warnings_and_best_practices`, `settings`, or `all`. Omit for the default response. |

**Returns:** Without `section` (about 3 KB): `server` (name, version from `version.inc`,
`endpoint`, the address this instance answers at, and `instance`, which instance it is: the same
object as its registry entry and `GET /mcp`, see `list_instances`),
`quick_start`, `tools` (every tool's name, grouped by category: `{"Models": ["auto_orient", ...]}`),
`bridge_only` (tools the bridge answers itself), and `sections` (each section's name and size in
bytes). With a section name, just that section: `tool_summaries` is every tool's one-line summary,
grouped by category (`{"Models": {"auto_orient": "Orient the current plate's objects", ...}}`,
about 5 KB). With `all`, everything (about 28 KB).

**Examples:**
```json
{"name": "get_server_info", "arguments": {}}
{"name": "get_server_info", "arguments": {"section": "tool_summaries"}}
{"name": "get_server_info", "arguments": {"section": "suggested_flows"}}
```

---

### set_filament_color
Set the colour of a filament slot **as the sidebar's colour picker makes it** (upstream #17541) —
the sidebar swatch, the 3D view and the flush calculation all read the project's per-slot colour.
`apply_config` with `filament_colour` edits the filament *preset* instead, which is why "paint it
white" could not be completed before this tool existed. Send one flat colour (`color`), or a
multi-colour strand: `colors` holds two to seven colours, first to last along the strand, and
`kind` says how they print — `coextruded` (the default) puts them side by side like dual-colour
silk, `gradient` blends from one to the next. Exactly one of `color` / `colors`; `kind` only with
`colors`.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `slot` | integer | Yes | Filament slot, 1-based |
| `color` | string | One of the two | One flat colour: `#RRGGBB` or `#RRGGBBAA` |
| `colors` | array | One of the two | Two to seven `#RRGGBB` / `#RRGGBBAA`, as the picker's colour blocks |
| `kind` | string | No | `coextruded` (default) or `gradient`; only with `colors` |

**Example:** `{"name": "set_filament_color", "arguments": {"slot": 4, "colors": ["#FF0000", "#0000FF"], "kind": "gradient"}}`

**Returns:** `{"status": "success", "slot": 4, "color": "#FF0000", "colors": ["#FF0000", "#0000FF"], "kind": "gradient", "previous": {"color": "#BEBEBE", "colors": ["#BEBEBE"], "kind": "solid"}, "previous_color": "#BEBEBE"}` (`previous_color`: `previous.color`, kept),
plus `"flattened": true` when a single `color` replaced a co-extruded or gradient slot.
`get_filaments` reports each slot's `colors` and `color_kind` in the same words.
Pair it with `select_preset` (`type: filament`, `slot`) to put a material on the spool, then
`paint_object` or `set_object_filament` to use it.

The colour is saved for the selected printer, the way the sidebar's colour picker saves it. That
matters because a printer switch (with *Remember printer configuration* on, the default) replaces
every slot's colour with the ones last saved for the printer switched to; `select_preset
{type: printer}` reports which it applied. Switching away and back therefore brings back the colour
set here.

---

### quit_app
Quit OrcaMCP cleanly with no dialog. An agent has to be able to close the app; a signal skips the
shutdown path and AppleScript raises the "save changes?" prompt, which MCP dialog suppression does
not cover because the close did not come through MCP.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `discard_changes` | boolean | No | Default `true`: unsaved project changes are discarded, and a dialog the app is showing is closed unanswered. `false` refuses while the project is dirty (call `save_project` first) or a dialog is open, and names the dialog. |

A dialog the app is showing (the startup "restore unsaved items?" prompt after a crash, a dialog the
user opened) is closed first, innermost first, each with its own "no": its Cancel button, else its No
button, else what its close box does. Each one is named in `info_messages`. The restore prompt keeps
its backup, so the next launch asks again. A system file chooser or alert cannot be closed by the app:
`quit_app` then refuses until the user closes it.

If a dialog is still open 10 s later, the quit gives up: the app keeps running with its unsaved
changes, and every tool's `active_warnings` carries an `error` of type `QuitFailed` saying what is
open, until the next `quit_app`. An agent that got `"quitting"` and still finds the app answering
reads it there.

**Returns:** `{"status": "quitting"}`, with `info_messages` naming any dialog it closes; the app exits within a few seconds, also while other calls are
in flight (an agent's parallel calls, a poller). From the moment the app starts closing, every tool call
is answered with JSON-RPC error -32002, "OrcaMCP is quitting, so this call was not run", and its work
is not run; a call already running on the GUI thread is let finish, and one waiting on the network
(`discover_printers`, a printer request) gives up within about a second with its tool error ("Request
cancelled", "Printer discovery was cancelled"). `quit_app` is itself served after the call ahead of it:
calls are answered one at a time. A running slice is cancelled first: usually within a second, but
organic tree supports check for a cancel only between phases, so on the -O0 dev build the quit can
wait up to about a minute for one.

---

### get_scene_info
Get current project state including plates, objects, and positions.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `with_model_object_features` | boolean | No | Adds `features` to every object, `unplaced_objects`' too: the mesh-health numbers behind `mesh_warning` (facets, shells, open_edges, manifold, repaired, errors_repaired, repaired_errors, volume_mm3), as `get_mesh_health`'s `summary`. No overhang analysis: slice to see where support is needed. |
| `include_preview` | boolean | No | Include turntable preview path |

**Example:**
```json
{"name": "get_scene_info", "arguments": {"with_model_object_features": false}}
```

**Returns** (captured from a real response on 2026-09-28: one object, a column with an arm, a hole
and a stray shell; the object list's warning icon shows for it):

<!-- get_scene_info example: test_mcp_scene_description.cpp holds its keys to what the response writes -->
```json
{
  "hash_code": "03fcaebe3e7327f107f130f92019a838",
  "sequential_print_enabled": false,
  "bed": {"origin": "corner", "min_x": -0.0001, "min_y": -0.0001, "max_x": 256.0001, "max_y": 256.0001, "max_z": 256.0001},
  "plates": [{
    "name": "",
    "plate_index": 0,
    "index": 0,
    "is_current": true,
    "bounding_box": {"min": {"x": -0.0001, "y": -0.0001, "z": -0.0001}, "max": {"x": 256.0001, "y": 256.0001, "z": 256.0001}},
    "model_objects": [{
      "object_id": 0,
      "object_index": 0,
      "internal_id": "65",
      "name": "gallows.stl",
      "instance_count": 1,
      "instances_on_plate": [0],
      "volume_count": 1,
      "position": {"x": 128.0, "y": 128.0, "z": 12.5},
      "rotation_degrees": {"x": 0.0, "y": -0.0, "z": 0.0},
      "scale": {"x": 1.0, "y": 1.0, "z": 1.0},
      "bounding_box": {"min": {"x": 104.0, "y": 123.0, "z": 0.0}, "max": {"x": 152.0, "y": 133.0, "z": 25.0},
                       "size_x": 48.0, "size_y": 10.0, "size_z": 25.0},
      "brim": {"type": "no_brim", "extent_mm": 0.0, "extent_upper_bound_mm": 0.0, "extent_is_exact": true},
      "printed_footprint": {"min_x": 104.0, "min_y": 123.0, "max_x": 152.0, "max_y": 133.0, "size_x": 48.0, "size_y": 10.0},
      "printed_footprint_includes_brim": false,
      "vlh_enabled": false,
      "vlh_profile_points": 0,
      "extruder_id": 1,
      "filaments_used": [1],
      "filament_override_count": 0,
      "mesh_warning": true,
      "mesh_warning_reason": "Error: 3 non-manifold edges.",
      "texture_layers": 0,
      "needs_bake": false,
      "model_uv": false
    }],
    "prime_tower": {
      "printed": false,
      "reason": "single_filament_plate",
      "reason_detail": "This plate uses a single filament, so no tower is generated even though the project is multi-filament.",
      "frame": "plate_mm",
      "stored_position": {"x": 165.0, "y": 225.09014892578125, "frame": "plate_local_mm"}
    },
    "excluded_areas": [],
    "exclusion_regions": [],
    "occupancy_frame": "plate_mm",
    "occupancy": [
      {"kind": "object", "name": "gallows.stl", "object_index": 0, "instances_on_plate": [0],
       "footprint": {"min_x": 104.0, "min_y": 123.0, "max_x": 152.0, "max_y": 133.0, "size_x": 48.0, "size_y": 10.0},
       "includes_brim": false, "footprint_is_exact": true, "height_mm": 25.0}
    ],
    "settings": {"name": "", "locked": false, "bed_type": "global", "print_sequence": "global",
                 "first_layer_filament_order": "auto", "other_layers_filament_order": "auto", "spiral_vase": "global"},
    "effective": {"bed_type": "Textured PEI Plate", "print_sequence": "by layer", "spiral_vase": false},
    "layer_gcodes": [{"layer": 42, "z_mm": 8.4, "type": "pause"}],
    "print_order": null,
    "print_order_differs": null,
    "print_order_note": null,
    "print_order_unknown": "not by object"
  }],
  "unplaced_objects": [],
  "open_dialogs": [],
  "system_dialog_open": false,
  "untracked_modal_loop": false,
  "active_warnings": {"count": 1, "warnings": [{
    "level": "warning", "type": "MeshErrors", "object_id": 0, "object_name": "gallows.stl",
    "message": "Error: 3 non-manifold edges. repair_mesh repairs it with the app's own repair, on every platform: it fills the holes and welds the cracks of each volume in place; painting is cleared unless keep_painting keeps it. Slicing also closes each layer's outline across gaps of up to 2 mm, so a hole that small usually prints closed; a wider one can leave that outline out of a layer, so check the sliced preview there. Details: get_mesh_health {object_id: 0}; repair: repair_mesh {object_id: 0}."}]},
  "next_steps": [
    {"tool": "get_mesh_health", "arguments": {"object_id": 0},
     "why": "object 0 (\"gallows.stl\") shows the mesh warning icon: Error: 3 non-manifold edges."},
    {"tool": "get_object_components", "arguments": {"object_id": 0},
     "why": "part \"gallows.stl\" of object 0 (\"gallows.stl\") has 2 shells: a loose part or stray fragment may be one of them"}
  ]
}
```

Each plate's `print_order` is the order a by-object plate prints its instances in, `[{object_id, instance_id}]`,
as the slicer's clearance check works it out: an object may print later than its place in the object list, to
avoid a collision. `print_order_differs` says it is not the object list's order, and `print_order_note` carries
the app's words naming what moves, or, when the clearance check fails (objects too close), its error. Only the current plate has one (its Print takes the pending settings first);
any other plate, and a plate not printed by object, has `null` in all three and `print_order_unknown` saying why
(`"not by object"`, `"not the current plate"`, `"the pipeline is busy: ..."`,
`"the plate has nothing the slicer prints"`, `"the plate's settings are not applied to the slicer yet"`).

Each plate's `layer_gcodes` is its G-code at a layer, as the Preview's layer slider shows it: `layer`
(1-based, `null` while the plate's layers are not known -- never sliced, changed since, a settings change
not yet applied, or a plate other than the current one, whose layers may be an older slice's), `z_mm`,
`type` (`pause`, `filament_change` with its `filament`, `custom` with its `gcode`, `template`, or
`color_change` from an older project). `add_layer_gcode` and `delete_layer_gcode` change them.

A filament change also says whether the G-code has a switch for it, as the slicer takes them: `active`
true, or false with `inactive_reason`, or null while not known: on a plate other than the current one, whose
objects' filaments only its Print can count, and, before the plate is sliced, above where the slicer's layers
must reach: the top of its highest object as the slicer slices it (scaled by its Z shrinkage compensation, which
over 100 % slices it shorter) less half the largest layer an object there can print with (with a variable layer
height, the largest stored in its profile or its printer's nozzles allow, a `max_layer_height` of 0 being 3/4 of
the nozzle), since the slicer stops once the next layer's middle would pass the top (a raft may lift the last layer
past that). It is never true for a change the slicer does not reach. It has none on a plate printed by object,
on a plate whose objects print with several filaments
(a part, a painting, a mixed slot's components count once, a feature's filament such as its walls' counts where the
feature prints), on a project of one filament (the slicer turns no filament change into a color change), for
one recorded in another filament mode (an older project's), for one to the filament already printing there
(the objects' own below the first change, the previous change's above it; the reason names the filament the
slicer takes it for, and how the slot it names was mapped: a slot the project lacks is filament 1), and for
one above the plate's last layer. Spiral vase mode is not a reason: upstream (#17054) prints a vase plate's
filament changes, the change layer flat. The Preview's layer slider hides the first two and shows the rest, as
upstream does; they all stay in the project.

With a prime tower printed, `prime_tower` also carries `position` (the front-left corner of the tower
body), `position_is`, `size`, `brim_width_mm`, `body`, `footprint`, `footprint_includes_brim` and a
`note`, and `occupancy` a `prime_tower` entry. `with_model_object_features` adds `features` to every
object; `include_preview` adds `preview_path` and `preview_hint`.

#### Object and plate numbers

Every object description -- `model_objects`, `unplaced_objects`, and `load_model`'s `loaded_objects`
-- carries `object_id`, the 0-based index every tool's `object_id` parameter takes. `object_index` is
the same number, kept for older readers. `internal_id` is the app's own number for the object: stable
while the app runs, never saved in the project, and taken by no tool (it was called `id`, and an agent
reading `"id": "71"` beside `"object_index": 0` passed 71). An object's `object_id` shifts when an
object before it is deleted, and when an arrange re-sorts the objects (its answer gives
`previous_object_id`). An object with several instances on a plate is listed once there, with
`instances_on_plate`.

Every plate carries `plate_index` (what `select_plate`, `render_plate_view` and the other plate tools
take; `index`, the same number, is kept) and `is_current`: true for the plate per-plate tools act on
(`export_gcode`, `get_print_estimate` without `plate_index`, `send_to_printer`), whose printable area
`bed` gives. `settings` are the plate's own settings in `set_plate_settings`' argument shape, and
`effective` the bed type, print sequence and spiral vase that apply on it.

#### Which filament an object prints with

Each `model_objects` entry carries three filament fields. `extruder_id` is the object's own
setting. A volume's own slot beats it (`ModelVolume::extruder_id`), so `filaments_used` — every
slot the object's parts, modifiers, painted facets and layer ranges print with — is the field to
read, and `filament_override_count` says how many parts and modifiers carry their own slot. The two
agree only when that count is 0. `filaments_used` is the per-object half of the rule the plate
applies for `prime_tower`; an object whose modifiers are pinned to another slot keeps the plate
multi-filament however `extruder_id` reads.

#### Unplaced objects

`unplaced_objects` lists every object with an instance no plate holds: `object_id`, `object_index`, `internal_id`, `name`,
`instance_count`, `unplaced_instances` (the instances on no plate), `position` (their box's centre)
and `reason`. Deleting a plate leaves what stood on it there, and a move can carry an instance off
every plate. An object whose other instances are on plates is also listed under those plates, by the
instances there. Before v2.5.0.6 only an object whose instance 0 was on no plate was listed, so a copy
on no plate went unreported.

#### Mesh warnings

Every object, in `model_objects` and in `unplaced_objects`, carries `mesh_warning`: `true` when the
object list shows its warning icon, because its mesh has open edges or a 3MF recorded repairs to it.
Then `mesh_warning_reason` is the list's one-line reason (`"Error: 25 non-manifold edges."`), and
this response's `active_warnings` carries a `MeshErrors` entry for the object saying what an agent can
do about it. `get_mesh_health` has the numbers and each volume's share; `with_model_object_features`
adds the object's numbers here.

#### Texture displacement state

Every object also says where it stands with texture displacement, without building anything (cheap for
a scene of many objects): `texture_layers` (the layers of its stack, which lives on its first model
part), `needs_bake` (some layer is painted, readably, and not yet baked into the mesh: what
`bake_texture_displacement` would change) and `model_uv` (some model part carries a UV channel, which
only an OBJ with an MTL brings). `load_model`'s `loaded_objects` carry the same three.
`get_texture_displacement` has each layer.

#### Occupancy: everything standing on the plate

`model_objects` lists the models. It is **not** the list of what occupies the bed. `occupancy` is:
it carries one entry per occupant, in **plate millimetres** — the same frame `bounding_box` and
`get_object_info` use — with the same four numbers for each. Use it, not `model_objects`, to work
out where there is free space.

| `kind` | What it is |
|--------|------------|
| `object` | A model object, its footprint grown by the brim its settings will print |
| `prime_tower` | The prime tower, its footprint grown by `prime_tower_brim_width`. Present only when a tower is actually printed on that plate |
| `excluded_area` | Bed the printer will not print on (`bed_exclude_area` in the printer config — the filament-cutting corner on an X1, for instance). Empty on most printers |
| `exclusion_volume` | A toolhead collision volume (`bed_exclude_volumes`, or per extruder `extruder_bed_exclude_volumes`): its footprint's bounding rectangle, `z_min_mm`/`z_max_mm` (an object may pass under or over a height-limited one), `extruders` (0-based) it applies to |

Each plate's `exclusion_regions` lists every exclusion region as the 3D view draws it (upstream's
`get_bed_excluded_regions_by_extruder`, the plate's origin added): `kind` (`collision_volume`, or
`material_keepout` for the legacy `bed_exclude_area`), `legacy`, `source`, `outline` (the polygon,
counter-clockwise, `[x, y]` in plate mm), `footprint`, `z_min_mm`, `z_max_mm`, `height_limited` (the
volume has a Z range of its own; otherwise it spans the printable height), `extruders` (0-based, the
physical extruders it applies to) and `all_extruders`. A shared definition and the legacy area are listed
once; in toolhead-offset or per-extruder mode each extruder's own volumes are, and identical ones merge.
`excluded_areas` keeps the legacy area alone, as before. Collision volumes are also in `occupancy`.

<!-- exclusion region example: test_mcp_scene_description.cpp holds its keys to what the response writes -->
```json
{
  "exclusion_regions": [{
    "kind": "collision_volume", "legacy": false, "source": "bed_exclude_volumes",
    "outline": [[30.0, 30.0], [40.0, 30.0], [40.0, 40.0], [30.0, 40.0]],
    "footprint": {"min_x": 30.0, "min_y": 30.0, "max_x": 40.0, "max_y": 40.0, "size_x": 10.0, "size_y": 10.0},
    "z_min_mm": 5.0, "z_max_mm": 15.0, "height_limited": true, "extruders": [0, 1], "all_extruders": true
  }],
  "occupancy": [{
    "kind": "exclusion_volume", "name": "Collision volume",
    "footprint": {"min_x": 30.0, "min_y": 30.0, "max_x": 40.0, "max_y": 40.0, "size_x": 10.0, "size_y": 10.0},
    "includes_brim": false, "footprint_is_exact": true, "z_min_mm": 5.0, "z_max_mm": 15.0, "extruders": [0, 1]
  }]
}
```

Every `footprint` in `occupancy` **includes the brim**, because the brim is printed plastic and a
part placed flush against a bounding box collides with it. `includes_brim` says whether the entry
actually has one, and `footprint_is_exact` is `false` when the slicer decides the real brim width
itself at slice time.

**Brim, and why it is sometimes an estimate.** `brim_type` `auto_brim` (the default), `brim_ears`
and `painted` do not have a width until the object is sliced — `auto_brim` recomputes it per volume
group, capped at 18 mm. Each object therefore reports both `brim.extent_mm` (the best estimate
before slicing, from the configured `brim_width`) and `brim.extent_upper_bound_mm` (the worst case).
`printed_footprint` uses `extent_mm`; a caller that would rather over-reserve bed than collide can
expand by `extent_upper_bound_mm` itself. `outer_only` and `outer_and_inner` are exact;
`no_brim` and `inner_only` reach 0 mm past the object. Per-object overrides win over the print
preset's values.

**The prime tower.** `position` is the **front-left corner of the tower body** (not its centre —
model objects report their bounding-box centre, the tower reports a corner, because that is what
the `wipe_tower_x` / `wipe_tower_y` config keys are). `body` is the tower alone; `footprint` is
`body` plus the brim on all four sides, and is what a part must stay clear of. `stored_position` is
the same corner in plate-**local** millimetres, which is what those two config keys hold.

When no tower is printed, `printed` is `false` and no geometry is reported — only `reason`, one of:

| `reason` | Meaning |
|----------|---------|
| `printed` | There is a tower; the geometry is reported |
| `not_fff` | Not an FFF printer |
| `disabled` | `enable_prime_tower` is off in the print preset |
| `single_filament_project` | The project has one filament, so nothing needs priming |
| `gcode_only_mode` | A G-code-only project |
| `sequential_multi_object` | This plate prints by object and has more than one |
| `single_filament_plate` | This plate uses one filament, even though the project is multi-filament |
| `empty_plate` | Nothing on this plate |

A smooth timelapse or wrapping detection forces a tower even on a single-filament plate; the
reasons above account for that.

**Open dialogs.** `open_dialogs` lists the titles of the dialogs the app is showing, innermost first
(`[]` when none), `system_dialog_open` is `true` while a system file chooser or alert is open, and
`untracked_modal_loop` is `true` while a modal window no dialog accounts for runs (`quit_app` refuses
for both). A
tool opens one only where its entry says so (`send_to_printer`'s Bambu dialog, or `direct: false`),
but the user can open one, and after a crash the app starts with its "restore unsaved items?" prompt
(`"OrcaMCP - Restore"`), which `restore_unsaved_items` answers. Every modal dialog counts, the plain ones too (the flushing-volumes dialog,
the filament map). Such a dialog waits for the user; tool calls still run while it is open (but see
`new_project`), and every tool's `active_warnings` carries an `OpenDialog` warning naming it.
`quit_app` closes the app's own dialogs unanswered.

---

### get_slicing_status
Check slicing progress, for the selected plate and for every plate. To wait for a slice to finish,
call `wait_for_slice` rather than polling this.

**Parameters:** None

**Returns:**
```json
{
  "is_slicing": false,
  "state": "done",
  "status": "idle",
  "plate_index": 0,
  "slice_result_valid": true,
  "plates": [
    {"plate_index": 0, "index": 0, "slice_result_valid": true, "percent": 100, "gcode_check": {"ok": true}},
    {"plate_index": 1, "index": 1, "slice_result_valid": true, "percent": 100,
     "gcode_check": {"ok": false, "problems": ["above_printable_height"],
                     "message": "a toolpath is above the printer's printable height (the highest layer prints at 20.5 mm; the printable height is 20 mm)",
                     "highest_layer_z_mm": 20.5, "printable_height_mm": 20,
                     "hint": "The app's check before slicing measures each object without its raft, so a raft lifts an object that fits by the raft's thickness; fewer raft_layers, or a lower object, keeps its top layer within the printable height."}}
  ],
  "plates_sliced": 2,
  "plates_total": 2,
  "stage": null,
  "busy": false,
  "busy_reason": null,
  "ui_job": null,
  "slice_run": {"ended_early": false, "scope": "all_plates", "plates": [0, 1], "skipped": [], "outcome": "done"},
  "active_warnings": {"count": 0, "warnings": []}
}
```

| Field | Meaning |
|-------|---------|
| `state` | `slicing` (in progress); `done` when the last `slice_all` run is done (`slice_run.outcome`) and the selected plate is sliced or empty -- before any `slice_all`, or once none of its plates exists (a new project), when the selected plate is sliced; `idle` otherwise (never sliced, an edit invalidated a result, or the run is not done) |
| `is_slicing` | Background process running right now. During a `slice_all` run over every plate it stays true from the first plate to the last |
| `status` | Legacy field, `slicing` or `idle` only - use `state` |
| `slice_result_valid` | The current plate's own slice-result flag, the same one the GUI's Print/Export buttons use |
| `plates` | Every plate's slice-result flag and `percent`, so a multi-plate run can be followed plate by plate (and a plate that failed can be identified). `percent` is 0-100 while a plate slices and 100 once it has a result; `null` for a plate with no result that nothing is slicing. The GUI drops progress updates while another job (an arrange, an orient) runs, so a percent can stand still then. An MCP change to an object's settings, layer ranges, adaptive layers, name, filament or printable state, or to the project's colours, flush volumes, mixed filaments or a plate's prime tower, marks the plates it touches not sliced at once, the unselected ones too (the app alone would find out only when the plate is next selected). Slicing again takes back the result of a plate the change did not affect without slicing it |
| `last_export` | The plain G-code export `export_gcode` started last, `null` before any: `output_path` and `state` -- `writing`, `written`, `failed` (with `error`, the app's words), `cancelled` or `dropped` (taken off by a new project or a project opened). How an export it answered `export_started` for ended; `wait_for_slice`'s `slicing_status` carries it |
| `plates[].gcode_check` | The check the plate's slice ran on its own G-code, `null` without a slice result: `{"ok": true}`, or `ok: false` with `problems` and a `message` in words. The problems: `outside_bed` (a toolpath outside the bed's printable area), `above_printable_height` (above the printer's printable height: the highest layer an extrusion prints at is above it, and both are given in mm as `highest_layer_z_mm` / `printable_height_mm`, with a `hint`. The check before slicing already refuses an object whose own top layer is above the printable height, so what gets here is almost always lifted by a raft, which that check leaves out; a `printable_height` of 0 sets no limit), `above_extruder_height` (above the printable height of the extruder the filament is on), `outside_extruder_area` (outside the area that extruder can reach), `in_wrapping_area`, `over_printed_mass` (heavier than the printer's maximum printed mass), `toolpath_outside` (outside the printable volume), `filament_bed_conflict` (a filament the plate type has no first-layer bed temperature for), and `check_bit_<n>` for a check this list does not name yet. The GUI keeps a failed plate's Print, Send and Export buttons off, and `export_gcode` and `send_to_printer` refuse it. Until v2.5.0.6 the height checks never tripped on a non-Bambu printer |
| `busy` / `busy_reason` | Whether the slicing pipeline is busy, and with what: `slicing` (a slice or Slice All run), `exporting` (the background process writes G-code), `uploading` (it sends G-code to a printer) or `stopping` (the last slice finished or was cancelled, and its completion is not taken in yet). `slice_all` starts nothing while it is busy, and `wait_for_slice` waits until it is not. `is_slicing` is only the first of these |
| `ui_job` | A job holding the app apart from slicing: `arranging`, `orienting` or `filling_bed` (one a tool started, still running past its wait), `other` (one the GUI started, or the arrange a bed fill starts), or `null`. Kept out of `busy`: `slice_all` answers `busy_job` while one runs, and `wait_for_slice` does not wait for it |
| `stage` | While slicing: the app's progress text for the running slice ("Generating walls", "Generating support", ...), in the app's language. `null` when nothing is slicing |
| `plates_sliced` / `plates_total` | How many of the plates have a valid result |
| `restored_selected_plate` | Present only on the poll that ends a `slice_all` run over every plate: the plate that was selected when `slice_all` was called has been selected again |
| `slice_run` | How the last `slice_all` run stands. `scope` (`all_plates`, `current_plate`, or `null` before the first `slice_all`) and `plates`: the current indexes of the plates it asked for that still exist. `skipped`: those of them with no printable object, which have nothing to slice (Slice All skips them). `outcome`: `running`, `done` (every one of them with something on it has a result), `ended_early`, `cancelled` (someone cancelled it: `cancel_slice`, or the Cancel on the app's slicing notification; `cancelled_at_plate` and `cancelled_by` -- `cancel_slice` or `app` -- say where and who, and `message` names the plates left without a result, which `slice_all` slices), `incomplete` (the run is over and some of the plates still there have no result -- a plate-list change during the run cancels Slice All, and `message` then says so -- or none of its plates had anything to slice, `message` "nothing to slice ..."), or `null` with no run or once none of its plates is left (after `new_project` or `load_project`). A plate deleted after the run does not make it incomplete; `message` says which plates and why when it is `ended_early`, `cancelled` or `incomplete`. `ended_early: true`, with `stopped_at_plate` and `reason`, when the last Slice All run stopped before its last plate because another job (an arrange, an orient) was running; that plate and the ones after it are not sliced. `active_warnings` carries a `SliceAllEndedEarly` warning then too. Cleared when the next Slice All starts; call `slice_all` again. `wait_for_slice` ends its wait on this |

**Usage:** After `slice_all`, call `wait_for_slice` (it polls this for you), or poll every 2-3
seconds until `slice_run.outcome` is no longer `running`, then call `get_print_estimate`. `is_slicing: false` on its own does **not** mean the slice finished - it is
also false before slicing ever started. `state` follows the last run, so an empty plate selected at
the end of it reads `done`; `plates_sliced` / `plates` say which plates have a result.

---

## Project Tools

### new_project
Create a new empty project. Unsaved project changes are discarded without asking. A running slice is cancelled first (see `quit_app` for how long that can
take). Refused while the startup "restore unsaved items?" prompt waits (`get_scene_info`'s
`open_dialogs`): the new project would take over the app's record of the backup that prompt offers,
and a later launch would not offer it again. Answer the prompt with `restore_unsaved_items`, or `quit_app`, which keeps the backup for the next launch. An
error dialog the app raised on the way is listed in `error_messages`; the call is `success` whenever
the new project was started.

After a project that carried presets of its own (a 3MF's), those presets go, and a slot left on one takes
the filament the printer prefers, else the one the Filament settings would pick for it, always one the
printer lists (probe AX: upstream fell back on the library's Generic PLA, which a printer with its own
Generic PLA does not list, and a multi-tool printer copied it to every slot).

**Parameters:** None

**Example:**
```json
{"name": "new_project", "arguments": {}}
```

---

### restore_unsaved_items
Answer the startup prompt "Previously unsaved items have been detected. Do you want to restore them?"
(`get_scene_info`'s `open_dialogs` shows it as `"OrcaMCP - Restore"`; the app asks after a session ended
unexpectedly), as a click does, with dialogs suppressed. The call waits for the answer to be carried out,
within the same cap as the UI-job tools.

`restore: true` is the prompt's Yes: the backup loads as the project. `restore: false` is its No: the backup
is deleted for good, as the app's No deletes it. The items are the user's work: decide from what the user
asked, and when you cannot tell, ask them before answering. `quit_app` leaves the prompt unanswered and
keeps the backup, so the next launch asks again.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `restore` | boolean | Yes | `true`: restore the unsaved items (Yes). `false`: delete their backup (No) |

**Returns:** `restored`. After a Yes, `objects` and `plates` (the scene after the restore) and `project_file`
(the file the restored project is named after, or `null`: `save_project` with no path would overwrite that
file); errors the load raised are in `error_messages`, and a restore that brought back no objects is an error
with their words. After a No, `backup_deleted` (`false` when the app kept it, as for a backup another instance
holds). Past the wait: `status: "restore_started"`, `finished: false`, and a `get_scene_info` next step.
Refused when no restore prompt is open, and while the answer this tool gave is still being carried out.

**Example:**
```json
{"name": "restore_unsaved_items", "arguments": {"restore": true}}
```

---

### load_project
Open a project file (.3mf) as the project: its objects, plates **and presets** replace the scene and
the current settings, and unsaved project changes are discarded without asking. To add a model's
geometry without changing any setting, use `load_model`. A running slice is cancelled first.
Refused while the startup "restore unsaved items?" prompt waits, as `new_project` is.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `file_path` | string | Yes | Path to .3mf file |
| `include_preview` | boolean | No | Return a turntable preview path |

**Example:**
```json
{"name": "load_project", "arguments": {"file_path": "/path/to/project.3mf"}}
```

A project that fails to load (no objects) is `status: "error"`, with the app's error dialogs' words
as `message` and `error_messages` (captured; no dialog is left open). A project that opened is
`success`, with `project_renamed_to`, and any error dialog it raised on the way in `error_messages`.

Every instance of every object is on the plate it stands on once the project has opened. Before
v2.5.0.6 only each object's first instance was: an object with copies on two plates opened with the
second plate empty, in the GUI too, so that plate sliced nothing.

**Returns:**
```json
{"status": "success",
 "file": "/path/to/project.3mf",
 "project_renamed_to": "/path/to/project.3mf",
 "info_messages": ["The project is now named /path/to/project.3mf: save_project and the GUI's Save both write there from now on."],
 "active_warnings": {"count": 0, "warnings": []}}
```

The project takes the loaded file's name, so `save_project` with no `output_path` writes back to
it - `project_renamed_to` says which file that is.

---

### save_project
Save the current project. Without `output_path` it **overwrites the file the project is named after**
(the last `load_project`, `export_3mf` or `save_project` path); with it, it saves there and names the
project after it, as `export_3mf` does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `output_path` | string | No | Path of the `.3mf` to save to. **Required while the project has no file name.** Also acts as Save As. |

The old `save_as` flag is gone: it was ignored, so `save_as: true` without `output_path` saved in
place over the current file. It is now refused like any argument the tool does not take (see
[Error Handling](#error-handling)); pass `output_path` to save under a new name.

A project that already has a file name (it was loaded with `load_project`, or named by a previous
`export_3mf` / `save_project`) is saved in place when `output_path` is omitted. A project with no
name cannot be saved without one: naming it would need a file dialog, and MCP never opens modal
dialogs, so the call returns

```json
{"status": "error",
 "message": "This project has no file name yet, and MCP cannot open the file dialog that would ask for one. Call save_project again with output_path set to the .3mf path to save to."}
```

**Returns:**
```json
{"status": "success", "filename": "/Users/me/prints/bracket.3mf",
 "project_renamed_to": "/Users/me/prints/bracket.3mf",
 "info_messages": ["The project is now named /Users/me/prints/bracket.3mf: save_project and the GUI's Save both write there from now on."]}
```

`project_renamed_to` appears only when this call changed the project's name.

---

### export_3mf
Write the project to a `.3mf` file. **This is this API's Save**: it also names the project, exactly
as the GUI's Save As does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `output_path` | string | Yes | Path of the `.3mf` to write. No dialog is ever opened, so it cannot be omitted. |

**Returns:**
```json
{"status": "success",
 "output_path": "/Users/me/prints/bracket.3mf",
 "project_renamed_to": "/Users/me/prints/bracket.3mf",
 "info_messages": ["The project is now named /Users/me/prints/bracket.3mf: export_3mf is this API's Save, so save_project and the GUI's Save both write there from now on."]}
```

`project_renamed_to` is present whenever the call changed the project's name. The rename is not
cosmetic: it retitles the window, adds the file to Recent Projects, and makes both `save_project`
and a Cmd-S in the GUI overwrite that file.

`export_3mf` and `save_project` save through the same steps as the GUI's Save (`Plater::save_project_as`,
what follows its file dialog, probe BK): the file written, the project named after it, its crash backup
removed and the project marked saved, so the window title loses its `*`, `list_instances` reports it saved
and `quit_app` with `discard_changes: false` finds nothing to lose. Until v2.5.0.6 `export_3mf` wrote the
file and named the project only, leaving it marked unsaved. A save that fails leaves the project's name as
it was (`save_project` used to rename it first).

---

### export_stl
Export objects' meshes as STL, or Draco (DRC), as the app's File > Export > Export all objects as one
STL / as STLs and the object menu's Export as one STL / as STLs write them. The scene does not change:
no undo step, and the user's selection is put back.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `output_path` | string | Yes | The file, ending in `.stl` or `.drc` (its extension decides the format); with `one_file_per_object`, the existing folder the files go in |
| `format` | string | No | `stl` (default) or `drc`. For one file it must agree with the extension |
| `object_ids` | integer[] | No | The objects to export, by `object_id`. Default: every object |
| `one_file_per_object` | boolean | No | One file per object, named after it, in the folder `output_path` (default false: one file) |

**Returns:**
```json
{"status": "success", "format": "stl", "one_file_per_object": true, "object_ids": "all",
 "files": [{"path": "/tmp/out/cube.stl", "bytes": 684}, {"path": "/tmp/out/cube(1).stl", "bytes": 684}],
 "active_warnings": {"count": 0, "warnings": []}}
```

What goes in is the app's: each object's parts with its negative parts cut away (when that boolean
fails, the parts alone, and `active_warnings` carries the app's notice), no modifiers or support
volumes. Without `object_ids`, every object with all its instances, in plate coordinates. With
`object_ids`, those objects, as the object menu exports a selection: one object with one instance is
written at its own origin. With `one_file_per_object`, one file per object (per instance with
`object_ids`) in the folder, a single object's too, each moved back to the object's own origin, named
after the object (one named `cube.stl` writes `cube.stl`, not `cube.stl.stl`) and never overwriting: a name already taken gets `(1)`, `(2)`, ... (until v2.5.0.6 the
app wrote one selected object's file to the folder's own path, so it failed: probe BE). One file at
`output_path` is overwritten. `files` lists what was written.

Refused before anything is written: no objects; an `object_id` out of range or listed twice; an
empty `object_ids` (leave it out for every object); a format that is not `stl` or `drc`, or disagrees
with the file's extension; `one_file_per_object` with a folder that is not there; while an arrange,
orient or bed fill runs. A file the app could not write is an error with its words ("Export failed
..."); until v2.5.0.6 the app said nothing then (probe BA).

---

## Model Tools

### load_model
Import a 3D model file, adding its objects to the scene and **keeping the current presets**: this is
how to re-import a model without losing settings. To open a 3MF as the project, with its presets, use
`load_project`. `next_steps` names `get_mesh_health` for a loaded object with the mesh warning icon and
`get_object_components` for one with a part made of several shells (see [Next Steps](#next-steps)).

A 3MF is always imported as geometry only, whatever the app's "load behaviour" setting says and
whether the scene is empty or not: its printer, filament and process presets are not applied, your
unsaved preset edits are kept, and the project keeps its name. Use `load_project` to open a 3MF as
a project.

A G-code file (`.gcode`, `.g`) or a sliced 3MF bundle (`.gcode.3mf`) does not add objects: it
replaces the scene with a preview of its G-code, and the project takes the file's name. So
`load_model` loads one only onto an empty scene, and refuses it with an error (touching nothing)
when the plate has objects: `save_project`, then `new_project`, then load it. While the scene is a
G-code preview, model files are refused too; `new_project` returns to an editable scene.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `file_path` | string | Yes | Path to STL, OBJ, 3MF, STEP, AMF, SVG or DRC file |
| `include_preview` | boolean | No | Return turntable preview path |
| `multipart` | string | No | `merge` (default) or `separate`; with `import_options.load_as: separate_objects` the default is `separate` (an `info_messages` line says so) and an explicit `merge` is refused. When the file holds several objects at different heights, the slicer asks whether they are one object's parts: `merge` joins them into one object named after the file (as the GUI suggests), `separate` keeps each as its own object. Nothing splits a merged object again, so choose here. |
| `import_options` | object | No | Choices for a STEP, AMF or CAD 3MF import (a 3MF without project settings), in place of the user's saved ones; nothing is saved. Refused, before anything loads, for any other file and for a 3MF project. Keys: `keep_names`, `sort_names` (booleans), `load_as` (`assembly`, `single_object`, `separate_objects`; STEP and AMF only, and `separate_objects` AMF only: refused for a STEP, which takes `assembly` or `single_object`), `name_cleanup` (`remove` or `replace`) and `replacement` (the text for each character a name cannot hold; needs `name_cleanup: replace`). What it leaves out takes the saved choice; a STEP's tessellation always keeps the saved values. `info_messages` says whether "the call's options" or "the saved options" answered. |

**Example:**
```json
{"name": "load_model", "arguments": {"file_path": "/path/to/model.3mf", "multipart": "separate"}}
```

**Returns:**

| Field | Description |
|-------|-------------|
| `status` | `success`, or `error` when the file failed to load, **loaded but added no objects** (for example a ZIP, whose file picker cannot open under MCP), did not produce a G-code preview (unreadable G-code), or was refused (see above) |
| `file` | The path loaded |
| `loaded_objects` | One entry per object the load added, in the same shape as `get_scene_info`'s `model_objects`: `object_id` (the index every tool takes), `object_index` (the same number, kept for older readers), `internal_id` (the app's own number, which no tool takes), `name`, `instance_count`, `volume_count`, `position`, `rotation_degrees`, `scale` `{x,y,z}` of its first instance, `bounding_box` `{size_x, size_y, size_z, min, max}` and `mesh_warning` (with `mesh_warning_reason` when the object list shows its warning icon) and the texture fields `texture_layers`, `needs_bake`, `model_uv`. A merged multi-part file shows as one object with several volumes; a model scaled to fit the bed shows its scale. Empty for a G-code preview. |
| `filaments_added` | Filament slots the import added, because the model uses more filaments than the scene had (0 when none) |
| `project_renamed_to` | Present only if the project's name changed: never for a model file, and always for a G-code preview (named after the file, so a later `save_project {}` writes there) |
| `info_messages` | What happened, then what the slicer would have shown. A 3MF import says whether the file carried presets that were not applied. A prompt that offered a choice ends with the answer given, e.g. `"Object too large: ... scale it down to fit the print bed automatically? (auto-answered Yes)"`; the multi-part question also names the other `multipart` value |
| `error_messages` | The error dialogs the load raised, captured instead of shown: an STL the reader cannot parse ("Loading of a model file failed."), G-code with no valid moves, a 3MF with an invalid configuration. No dialog is left open. A load that added objects is `success` whatever it raised -- the objects are in the scene, and loading again would add them twice -- and lists these as warnings; only a load that added nothing is `error`, with their words as `message` |
| `active_warnings` | As for every scene tool, plus a `MeshErrors` warning for each object it added that the object list flags with its warning icon |

A 20 mm cube exported 1000 times too large, on a 256 mm bed:

```json
{
  "status": "success",
  "file": "/tmp/cube_20m.stl",
  "loaded_objects": [
    {"object_id": 0, "object_index": 0, "internal_id": "65", "name": "cube_20m.stl", "instance_count": 1, "volume_count": 1,
     "position": {"x": 128.0, "y": 128.0, "z": 127.0},
     "rotation_degrees": {"x": 0.0, "y": 0.0, "z": 0.0},
     "scale": {"x": 0.0127, "y": 0.0127, "z": 0.0127},
     "bounding_box": {"size_x": 254.0, "size_y": 254.0, "size_z": 254.0,
                      "min": {"x": 1.0, "y": 1.0, "z": 0.0}, "max": {"x": 255.0, "y": 255.0, "z": 254.0}},
     "mesh_warning": false}
  ],
  "filaments_added": 0,
  "info_messages": ["Object too large: Your object appears to be too large, do you want to scale it down to fit the print bed automatically? (auto-answered Yes)"],
  "active_warnings": {"count": 0, "warnings": []}
}
```

---

### auto_orient
Orient every object on the current plate for printing, as the plate's **Auto Rotate** does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `include_preview` | boolean | No | Include a preview, drawn once the orient has been applied |

Answered once the orient has been applied (see [Waiting for the job](#waiting-for-the-job)):

```json
{"status": "success",
 "objects": [{"object_id": 1, "name": "cube20.stl", "position": {"x": 188.0, "y": 128.0, "z": 10.0},
              "rotation_degrees": {"x": 90.0, "y": 0.0, "z": 0.0}, "scale": {"x": 1.0, "y": 1.0, "z": 1.0},
              "changed": true, "plate_index": 0, "plate_indices": [0], "on_bed": true,
              "instance_placement": [{"instance_id": 0, "plate_index": 0, "on_bed": true,
                                      "position": {"x": 188.0, "y": 128.0, "z": 10.0}}]}],
 "active_warnings": {"count": 0, "warnings": []}}
```

`objects` lists every object that was on the current plate, `changed` saying whether the orient
turned it. Before v2.5.0.6 this answered `orient_started` as soon as the orient was queued, and a
`get_object_info` right after still showed the old rotation.

---

### arrange_objects
Arrange the objects on a plate, as the plate's own **Arrange** icon does, or on every plate, as the
**A** key does, with the arrange menu's options.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `plate_index` | integer | No | The plate to arrange, made the current plate first, as the plate's icon does. Default: the current plate |
| `all_plates` | boolean | No | Every object on every plate that is not locked (the A key). It may add plates, and moves unprintable objects to a plate after the last. Not with `plate_index` |
| `spacing_mm` | number | No | Gap between objects, 0 for automatic spacing (the menu's Spacing), for the current print sequence's set |
| `auto_rotate` | boolean | No | Turn objects about Z to fit more (Auto rotate for arrangement) |
| `allow_multiple_materials` | boolean | No | Let objects of different filaments share a plate |
| `align_to_y_axis` | boolean | No | Line objects up along Y; not with `auto_rotate`. Kept until the app restarts or the printer changes, as the menu keeps it |
| `avoid_calibration_region` | boolean | No | Keep clear of the extrusion calibration area; only on a Bambu Lab printer that scans its first layer |
| `reset_options` | boolean | No | The menu's Reset, before the options this call gives |
| `include_preview` | boolean | No | Include a preview, drawn once the arrange has been applied |

The options are the arrange menu's, and are saved as the menu saves them: the app config's `arrange`
section, spacing and auto-rotate per print sequence (by layer, by object), align to Y in memory only.
Every later arrange uses them -- the GUI's, `clone_object`'s, `fill_bed_with_instances`'.

Printing by object with a per-object skirt (`skirt_type: per_object`) and a `min_skirt_length` other than
0, the app's arrange is not available (upstream d01410d54e: the skirt's loop count depends on each
object's hull), and `arrange_objects`, `clone_object` and `fill_bed_with_instances` are refused before
anything changes, naming the settings to change.
`arrange_options` reports the ones in force, with `for_print_sequence`, and `options_changed` which
this call changed; `for_print_sequence` names the set the options belong to, which is the global
print sequence's (the arrange reads them there). A plate-scoped arrange (and a bed fill) runs with
the plate's own print sequence, reported as `arranged_print_sequence`; when that differs from the
global one the plate is arranged with automatic spacing, as the plate's icon does, so a `spacing_mm`
in the call is refused (it would be saved and never used) and a saved spacing is noted in
`spacing_note`.

Answered once the arrange has been applied, with `objects` as `auto_orient` gives them: each one's
`position`, `plate_index` and `changed` where the arrange put it (see
[Waiting for the job](#waiting-for-the-job)). **An arrange re-sorts every object in the scene** by its
arrange order -- those on plates it did not arrange too -- so an object can have another `object_id`
afterwards though it did not move: `object_id_changes` lists each one (`object_id`,
`previous_object_id`, `name`), and each entry of `objects` carries its `previous_object_id` too.
With `all_plates`: `plate_count_before`, `plate_count`, and `plates_not_arranged` (`locked`, or
`print_sequence_differs`: plates the A key leaves as they are). Refused for a locked plate (unlock it
with `set_plate_settings`), with nothing to arrange, and while another job runs.

### Waiting for the job

`arrange_objects`, `auto_orient`, `flatten_object`, `clone_object` and `fill_bed_with_instances` start a
job the app runs in the background (an arrange, an orient or a bed fill) and wait for it before they
answer, so their answer, and its
preview, show the placement the job left, and no other call can land before it has been applied.

| `status` | When |
|----------|------|
| `success` | The job was applied: the placement it left |
| `arrange_started` / `orient_started` / `fill_bed_started`, `finished: false`, `ui_job` | Still running when the wait ran out: "Still arranging after 105.0 s: get_slicing_status's ui_job stays \"arranging\" until it has finished; then get_scene_info reads the result." The wait is the bridge's cap: 15 s below `ORCAMCP_TIMEOUT` (105 s at the default 120 s), a quarter below it under 60 s, none under 2 s. The bridge sends it with every tool call as `params._meta["orcamcp/wait_cap_s"]`; without it the app waits up to 105 s |
| `arrange_started` / `orient_started` / `fill_bed_started`, `finished: false` | The app began quitting during the wait |
| `cancelled` | The app cancelled the job before applying it (another job, a deleted object or a new project cancels it), or another job replaced it before it started: nothing moved, and its undo step restores nothing |
| `error` | The job failed; `message` says why |

While another job (an arrange, an orient or a bed fill) holds the app, each of these refuses to start:
"another job (an arrange, an orient or a bed fill) is running: poll get_slicing_status until ui_job is
null, then call auto_orient again".

A bed fill is two jobs: the fill, then the arrange of its plate, which the fill starts when it is
applied. `fill_bed_with_instances` waits for both; past the cap in the second, it answers
`fill_bed_started` with `ui_job` `other`, and `get_slicing_status`'s `ui_job` is null once it has ended.
Its one undo step undoes both, where the GUI's Fill bed takes two.

---

### get_mesh_health
Check an object's mesh for problems: holes and open edges (non-manifold), repaired facets, and loose
parts or stray shells, for one object and each of its volumes -- the errors behind the object list's
warning icon.

The icon state and its tooltip come from the object list's own code (`mesh_errors_info` in
`GUI_ObjectList.cpp`), so this reports what the GUI shows: the icon appears when a mesh has open
edges or recorded repairs. `tooltip` is the icon's tooltip in the app's language, as the list builds
it, less its last line: the GUI's "Click the icon to repair model object", which agents passed on to
users as an instruction. `mesh_warning_reason` is the one line the sidebar shows. A flagged object
also gets `advice`, what an agent can do: `repair_mesh` repairs open edges, and slicing closes each
layer's outline across gaps of up to 2 mm (`TriangleMeshSlicer`), so a small hole usually prints
closed and a wider one may not. An object with open edges also gets `next_steps`, naming
`repair_mesh`. A mesh that is only repaired (no open edges) prints as it is, and a repair leaves its
recorded repairs as they are.

- An object's `open_edges` and repairs count every volume, modifiers included, as the list does. Its
  `facets`, `shells` and `volume_mm3` count model parts only.
- Repair counts exist only for a mesh loaded from a 3MF that recorded them (its `mesh_stat`). An STL
  is repaired silently on import and records nothing, so a repaired STL reports clean.
- A model part with more than one shell also gets `shell_list`: the 10 shells with the most
  facets, most first, each with its area and bounding box in plate millimetres (instance 0). Facet
  count is not size: a coarse body can have fewer facets than a fine fragment, so read `area_mm2`
  and `bounding_box` to tell which shell is the stray one. The ids are `get_object_components`' ids, which
  `paint_object {selection: "component"}` takes; `get_object_components` lists every shell.
  Listing shells runs a flood fill off the GUI thread; on millions of facets it takes seconds.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |

**Example:**
```json
{"name": "get_mesh_health", "arguments": {"object_id": 0}}
```

**Response** (a part with a hole and a stray shell):
```json
{
  "status": "success",
  "object_id": 0,
  "object_name": "bracket",
  "mesh_warning": true,
  "tooltip": "Remaining errors:\n\t3 non-manifold edges",
  "mesh_warning_reason": "Error: 3 non-manifold edges.",
  "advice": "repair_mesh repairs it with the app's own repair, on every platform: it fills the holes and welds the cracks of each volume in place; painting is cleared unless keep_painting keeps it. Slicing also closes each layer's outline across gaps of up to 2 mm, so a hole that small usually prints closed; a wider one can leave that outline out of a layer, so check the sliced preview there.",
  "summary": {"facets": 1215, "shells": 2, "open_edges": 3, "manifold": false, "repaired": false,
              "errors_repaired": 0,
              "repaired_errors": {"edges_fixed": 0, "degenerate_facets": 0, "facets_removed": 0,
                                  "facets_reversed": 0, "backwards_edges": 0},
              "volume_mm3": 1000.5},
  "volumes": [
    {"volume_id": 0, "name": "bracket", "type": "part",
     "facets": 1215, "shells": 2, "open_edges": 3, "manifold": false, "repaired": false,
     "errors_repaired": 0, "repaired_errors": {"edges_fixed": 0, "degenerate_facets": 0,
     "facets_removed": 0, "facets_reversed": 0, "backwards_edges": 0},
     "mesh_warning": true,
     "tooltip": "Remaining errors:\n\t3 non-manifold edges",
     "mesh_warning_reason": "Error: 3 non-manifold edges.",
     "shell_list": {"total": 2, "listed": 2, "coordinate_frame": "plate", "instance_id": 0,
                    "shells": [{"component": 0, "facet_count": 1203, "area_mm2": 600.2,
                                "bounding_box": {"min": {"x": 118.0, "y": 123.0, "z": 0.0},
                                                 "max": {"x": 128.0, "y": 133.0, "z": 10.0}}},
                               {"component": 1, "facet_count": 12, "area_mm2": 6.0,
                                "bounding_box": {"min": {"x": 137.0, "y": 127.5, "z": 0.0},
                                                 "max": {"x": 138.0, "y": 128.5, "z": 1.0}}}],
                    "note": "Most facets first, at most 10; area_mm2 and bounding_box say which is small. get_object_components lists every shell; its ids are these, the ones paint_object {selection: \"component\"} takes."}}
  ],
  "next_steps": [
    {"tool": "repair_mesh", "arguments": {"object_id": 0},
     "why": "object 0 (\"bracket\") has 3 open edges: repair_mesh fills its holes and welds its cracks, each volume in place; painting is cleared unless keep_painting keeps it"}
  ]
}
```

Every row, the object and each volume, has `mesh_warning`; `tooltip` and `mesh_warning_reason` are
there only when it is `true`, the same shape `get_scene_info` and `load_model` use for their objects.

---

### repair_mesh

Texture displacement: a repair gives each repaired volume a new mesh and drops its texture paint; the answer's `texture_changes` says which (`paint_lost`: `{volume_id, name, layers}` per part, which no tool restores (`next_steps` gives `get_object_paint`; paint the region again with `paint_object` mode `texture`); `layers_lost`; `stacks_unused`; `uv_lost` (the part's UV channel, which `model_uv` layers need); `unwrap_edits_stale` (kept seams / islands / UV overrides made on the old mesh, which nothing checks against the new one); `paint_unused` (paint on a part that is no longer a model part); `assemble_objects` adds `paint_reassigned`), with an `info_messages` line and a `next_steps` entry (`paint_object` mode `texture`, or `set_texture_displacement` add). With `plate_index` / `all_plates`, and in `reload_from_disk` and `replace_volume_with_file`, `texture_changes` is a list with an `object_id` in each entry, and `info_messages` has one summary line when several objects are affected. Absent when nothing was lost.

Repair an object's mesh with the app's own repair -- the object list's Repair (Fix Model,
`ObjectList::fix_through_cgal`), on every platform, and the same code: upstream's `repair_mesh`
(`MeshRepair.hpp`, CGAL 6.2).

What it does, as the object list's Repair does:
- Each volume is repaired in place: its cracks are welded, its shells oriented consistently, its holes
  (open edges) filled, its self-intersections removed, and its shells of fewer than 4 facets (a flat
  sheet, a stray triangle) removed. No volume is split or deleted, and a closed stray shell, however
  small, stays in its volume (`get_object_components` lists shells). The object keeps its place.
- A volume from which no solid can be built (flat or empty) is left as it is; when others were
  repaired, the answer's `message` names it.
- The repaired mesh records no repairs, so its warning goes; a closed mesh whose warning shows repairs
  recorded at load is left as it is.
- The object is then dropped onto the bed.
- A repaired volume's painting is cleared unless `keep_painting` keeps it: remapped onto the repaired
  mesh, which the app calls experimental. Left out, the app's "Keep painted feature after mesh change"
  setting decides, and `keep_painting_from` says `app_setting`.

It changes nothing when there is nothing to repair (`changed: false` and a `message`), when it is
refused, when no volume could be repaired, or when the repair takes longer than this call may wait (a
little under the bridge's `ORCAMCP_TIMEOUT`). Otherwise it is one undo step, "Repairing model object".
When there is a repair to apply, an open toolbar tool (gizmo) is closed first, as the Repair needs, and
named in `closed_toolbar_tool`; closing a painting tool records its own undo step, as when the user
closes it. A `volume_id` the object does not have, negative included, is refused.

The repair, the remap of kept painting and the repaired meshes' convex hulls run off the app's main
thread, so the app stays responsive; the main thread only gives each repaired volume its new mesh.
Keeping painting is slow: minutes per 10,000 painted facets on the unoptimised dev build, all of it off
the main thread.

Refused while a slice, an export or an upload runs (`wait_for_slice` first), while an arrange or orient
runs, and while the app's own Repair runs.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | One of three | Object index (0-based): repair this one object |
| `plate_index` | integer | One of three | Repair every object with an instance on this plate (0-based, `get_scene_info`'s `plate_index`), as the plate menu's Fix All. The current plate stays as it is |
| `all_plates` | boolean | One of three | `true`: repair every object in the project, on every plate (locked ones included, as the app does not skip them) and on none, as Fix All Plates |
| `volume_id` | integer | No | Repair only this volume, as `get_mesh_health`'s `volumes` number them. Left out: every volume. Only with `object_id` |
| `keep_painting` | boolean | No | Remap the painting onto the repaired mesh instead of clearing it. Left out: the app's setting |

**Example:**
```json
{"name": "repair_mesh", "arguments": {"object_id": 0}}
```

**Several objects (Fix All).** Give exactly one of `object_id`, `plate_index` and `all_plates: true`
(`volume_id` only with `object_id`); anything else is refused, naming the three. A plate's objects are
those with an instance on it, once each, in index order; `all_plates` takes every object, those on no
plate and on locked plates included. The objects are repaired one after another within this call's one
wait (`tool_wait_cap`), as the app's Cancel keeps the plans made so far: those finished in time are
applied together under one undo step, "Repairing model object", and the rest are left as they are. The
answer's `objects` gives each one's `result`: `repaired`, `nothing_to_repair`, `failed` (a volume no solid
can be built from; the object's other volumes are still repaired, `changed: true`), `changed_meanwhile`
(changed in the app during the repair, left as it is), `deleted_meanwhile` (deleted in the app during it) or
`timed_out` (not reached within the wait, or not applied within 10 s past it); `counts`
are the app's notification counts (`failed` includes `changed_meanwhile` and `deleted_meanwhile`), `repair` is summed over what was
applied, and `next_steps` names `repair_mesh` with the first `timed_out` object. The same refusals apply as for one
object; an open toolbar tool is closed only when there is a repair to apply.

```json
{"name": "repair_mesh", "arguments": {"plate_index": 0}}
// -> {"status": "success", "changed": true, "scope": "plate", "plate_index": 0,
//     "keep_painting": false, "keep_painting_from": "app_setting",
//     "counts": {"repaired": 1, "failed": 1, "nothing_to_repair": 1, "timed_out": 0},
//     "repair": {"volumes_repaired": 1, "filled_holes": 1, ...},
//     "objects": [
//       {"object_id": 0, "object_name": "holed_cube.stl", "result": "repaired", "changed": true,
//        "repair": {...}, "open_edges_before": 3, "open_edges_after": 0, "mesh_warning_after": false,
//        "plate_index": 0, "on_bed": true},
//       {"object_id": 1, "object_name": "sheet.stl", "result": "failed", "changed": false,
//        "message": "Repairing object 1 failed on volume 0: ... Nothing was changed. ..."},
//       {"object_id": 2, "object_name": "cube.stl", "result": "nothing_to_repair", "changed": false,
//        "message": "Nothing to repair: object 2 is already closed, ..."}],
//     "message": "Repaired object 0. Failed: object 1 (\"sheet.stl\"): ... 1 object needed no repair."}
```

**Response** (a 20 mm cube with one facet missing: the hole is filled, and the cube stays one volume
where it was; taken from a live call on 2026-10-22):
```json
{
  "status": "success",
  "changed": true,
  "object_id": 0,
  "object_name": "holed_cube.stl",
  "keep_painting": false,
  "keep_painting_from": "app_setting",
  "repair": {"volumes_repaired": 1, "welded_vertices": 0, "removed_triangles": 0, "reversed_shells": 0,
             "filled_holes": 1, "removed_shells": 0, "self_intersections": 0},
  "before": {"facets": 11, "shells": 1, "open_edges": 3, "manifold": false, "repaired": false,
             "errors_repaired": 0,
             "repaired_errors": {"edges_fixed": 0, "degenerate_facets": 0, "facets_removed": 0,
                                 "facets_reversed": 0, "backwards_edges": 0},
             "mesh_warning": true, "volumes": 1, "painted": false,
             "position": {"x": 100.0, "y": 100.0, "z": 10.0}},
  "after": {"facets": 12, "shells": 1, "open_edges": 0, "manifold": true, "repaired": false,
            "errors_repaired": 0,
            "repaired_errors": {"edges_fixed": 0, "degenerate_facets": 0, "facets_removed": 0,
                                "facets_reversed": 0, "backwards_edges": 0},
            "mesh_warning": false, "volumes": 1, "painted": false,
            "position": {"x": 100.0, "y": 100.0, "z": 10.0}},
  "volumes": [
    {"volume_id": 0, "name": "holed_cube.stl", "type": "part", "facets": 12, "shells": 1, "open_edges": 0,
     "manifold": true, "repaired": false, "errors_repaired": 0,
     "repaired_errors": {"edges_fixed": 0, "degenerate_facets": 0, "facets_removed": 0,
                         "facets_reversed": 0, "backwards_edges": 0},
     "mesh_warning": false}
  ],
  "plate_index": 0,
  "plate_indices": [0],
  "on_bed": true,
  "instance_placement": [{"instance_id": 0, "plate_index": 0, "on_bed": true,
                          "position": {"x": 100.0, "y": 100.0, "z": 10.0}}],
  "active_warnings": {"count": 0, "warnings": []}
}
```
When some volume could not be repaired while others were, `message` names it: "Not every volume could
be repaired: ... Those volumes were left as they were; the others were repaired."

- `parts.split`: the parts the splits made (0: no volume had several shells); `dropped`: the parts
  with no volume deleted; `repaired`: the parts whose holes were closed.
- `before` / `after`: `get_mesh_health`'s numbers for the object, `mesh_warning`, how many `volumes`,
  whether any is `painted`, and `position` (the centre of its box, plate mm).
- `volumes`: `get_mesh_health`'s rows after the repair; with `volume_id`, `volume_ids_after` lists the
  volumes that one became.
- The placement fields are the transform tools'.

---

### split_object

Texture displacement: the pieces carry none of the object's texture paint or layers; `texture_changes` says what was lost (`paint_lost`, `layers_lost`, `stacks_unused`), with an `info_messages` line and a `next_steps` entry. Absent when nothing was lost.

Split an object as the object list's Split does: into objects, or one volume into parts.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `to` | string | Yes | `objects`: one object per solid part of a multi-part object, or per shell of a one-part object. `parts`: one part per shell of a volume |
| `volume_id` | integer | No | `parts` only: the volume to split; needed when the object has more than one volume |
| `keep_height` | boolean | No | `objects` only: the app's question when a piece would float and the object drops onto the bed -- keep each piece at its height (true, the default) or drop them onto the bed (false) |
| `keep_painting` | boolean | No | Remap painting onto the pieces instead of clearing it. Left out: the app's "Keep painted feature after mesh change" setting (`keep_painting_from` says which) |

**`to: "objects"`** (`Plater::split_object`): each piece keeps its place and is one of the last objects
afterwards (`new_object_ids`, `new_objects` as `get_scene_info` describes them); the original's index is
free, so every object after it moves down by one (`object_ids_shifted`). A multi-part object splits by
solid part (a part of several shells stays one object: split it to parts first), a one-part object by
shells even when it holds modifiers. Every piece gets the negative parts, modifiers, support blockers
and enforcers its box overlaps (one that overlaps none goes to the first piece), and a painted modifier
goes to the pieces of its part that hold its paint: `carried_volumes` lists each non-part volume with
the `object_ids` holding its copies, and a painted modifier no piece holds is dropped and named in
`dropped_volumes`. `floating_pieces` is
`kept_height` or `dropped_to_bed` when the app asked about floating pieces, `null` when none floated.

**`to: "parts"`** (`ObjectList::split`): the volume becomes one part per shell, named `<name>_1`, `_2`,
..., each keeping its filament and place (`pieces`: their volume ids). `next_steps` points at
`get_object_components`, which gives each part's size, to find a fragment that `delete_object` with
`volume_id` then deletes.

Refused before anything changes: a split that would leave one piece (one shell), `volume_id` or
`keep_height` with the other target, a split to parts of a cut object's volume (`invalidate_cut_info`
first: the list reads a cut object's rows as volume indices there), and any call while an arrange or
orient runs. `floating_pieces` is read from the prompt's key, not its text, so it holds in every
language. One undo step. An
open toolbar tool is closed first (`closed_toolbar_tool`).

```json
{"name": "split_object", "arguments": {"object_id": 0, "to": "parts"}}
{"name": "split_object", "arguments": {"object_id": 0, "to": "objects", "keep_height": false}}
```

The workflow an agent once had to hand to the user -- split to parts, delete the small piece, merge
the rest -- is `split_object` `to: "parts"`, `get_object_components`, `delete_object` with `volume_id`,
`merge_parts`.

---

### add_primitive_object
Add a primitive to the scene as a new object, as the canvas's Add Primitive does
(`ObjectList::load_shape_object`).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `shape` | string | Yes | `cube`, `cylinder`, `sphere`, `cone`, `disc`, `torus` |
| `size` | object | No | The primitive's size in mm, every field of its shape (as `add_volume`'s `size`): cube `x`, `y`, `z`; cylinder, cone, disc `diameter`, `height`; sphere `diameter`; torus `inner_diameter`, `tube_diameter`. Left out: the app's default size for the shape |

The new object is the scene's last one, placed as the canvas places it. The answer: `object_id` and
`object` (the object's description, as `get_scene_info` gives it). One undo step (the list's own). An
open toolbar tool is closed first (`closed_toolbar_tool`); refused while an arrange, orient or bed fill
runs. `add_volume` adds a primitive to an existing object instead.

```json
{"name": "add_primitive_object", "arguments": {"shape": "cylinder", "size": {"diameter": 20, "height": 30}}}
```

---

### add_volume
Add a volume to an object, as the object list's Add Part / Add Negative Part / Add Modifier / Add
Support Blocker / Add Support Enforcer / Add Painted Modifier does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `type` | string | Yes | `part`, `negative_volume`, `modifier`, `support_blocker`, `support_enforcer` or `painted_modifier` |
| `shape` | string | One of the two | A primitive: `cube`, `cylinder`, `sphere`, `cone`, `disc`, `torus` (`ObjectList::load_generic_subobject`) |
| `file_path` | string | One of the two | A model file whose meshes become the volume (the list's Load..., `ObjectList::load_subobject`; its file chooser is answered with this path) |
| `host_volume_id` | integer | No | `painted_modifier` only: the model part it is painted on (default: the object's first part, as the list's menu takes) |
| `depth_mm` | number | No | `painted_modifier` only: how far into the part the painted area reaches, 0 to 1000 mm; 0 (default) = through the part to its nearest unpainted surface |

- **A primitive** is sized the app's default for its shape (`primitive_size_fields`' own: a tenth of the bed's longest side for most, a thinner disc, a torus of its own proportions) and stands beside the object at its
  right-front corner, on the bed: `next_steps` points at `move_object` (and `scale_object`) with
  `volume_id`. As the object list does, it moves the object's rotation and scale from its instance into
  its volumes: `instance_transform_moved_to_volumes` says so when there were any, and `rotation_degrees`
  and `scale` read 0 and 1 afterwards, the object looking the same. Before v2.5.0.6 this also moved
  every other instance of the object by instance 0's offset and applied instance 0's rotation and scale
  to it a second time (probe AK).
- **A file's volume** keeps the position its file gives it, relative to the object's first volume. A
  STEP file is tessellated with the configured deflection (its dialog is answered).
- **A modifier** changes only the settings it is given: `next_steps` points at `set_object_config`
  with `volume_id`.
- **A painted modifier** (`type: "painted_modifier"`) takes no `shape`, `size` or `file_path`: it shares
  its host part's mesh and placement (`ObjectList::add_painted_modifier`), under the list's own "Add
  painted modifier" undo step. It is added painted nowhere (`painted_facets: 0`), so it changes nothing
  yet: `next_steps` points at `paint_object` with `mode: "painted_modifier"` and at `set_object_config`
  with its `volume_id`. The answer adds `host_volume_id` and `depth_mm`. `host_volume_id` or `depth_mm`
  with another type is refused; a host that is not a model part is refused (upstream's rule).

The answer: `volume` (its `volume_id`, `bounding_box` and `position` in plate mm) and every volume.
One undo step. An open toolbar tool is closed first (`closed_toolbar_tool`); refused while an arrange
or orient runs. The file is read first, as the list reads it: one the app cannot read, or with no mesh,
is refused with why, and nothing changes (the list's own Load... records its undo step before it reads
the file).

```json
{"name": "add_volume", "arguments": {"object_id": 0, "type": "modifier", "shape": "cube"}}
{"name": "add_volume", "arguments": {"object_id": 0, "type": "part", "file_path": "/path/to/boss.stl"}}
```

---

### set_volume_type

Texture displacement: a first part turned into a modifier keeps its layers, which the object no longer reads; `texture_changes.stacks_unused` says so (`get_texture_displacement` lists them as `ignored_stacks`). Absent when nothing changed.

Change a volume's type, as the object list's Change Type does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `volume_id` | integer | Yes | The volume |
| `type` | string | Yes | `part`, `negative_volume`, `modifier`, `support_blocker` or `support_enforcer` |

The object list keeps volumes sorted by type (parts first), so the volume's index can change:
`volume_id` in the answer is the new one, `previous_volume_id` the old, with `type`, `previous_type`
and every volume. Refused: the object's last solid part to anything but a part, a text or SVG volume to
a support blocker or enforcer (both refused by the list), and any volume of a cut object
(`invalidate_cut_info` first). The volume is selected by its own row, as the list maps rows to volumes
(probe AL fixes that map). The same type is a change of
nothing (`changed: false`, no undo step). A change marks the object's plates not sliced. One undo step;
an open toolbar tool is closed first; refused while an arrange or orient runs.

A part with painted modifiers on it that becomes anything but a part leaves them painted on nothing:
they print nothing. The answer lists their new ids in `orphaned_painted_modifiers`, says so in
`info_messages`, and `next_steps` points at `delete_object` with the first one's `volume_id`.
`painted_modifier` is not a type this tool takes (the list's Change Type does not offer it).

---

### assemble_objects

Texture displacement: only the first object's layers count in the assembly; another object's stack is reported in `texture_changes.stacks_unused`. Absent when nothing changed.

Assemble two or more objects into one object with their volumes as its parts, as the object list's
Assemble does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_ids` | array | Yes | Two or more objects, by `object_id` |

Each volume keeps its place, settings and filament; the new object, named Assembly, is the last object
afterwards (`object_id`), and the objects after each assembled one move down (`object_ids_shifted`).
It takes each object's first instance: `assembled_from` lists each object with how many of its
instances were left out. Refused: fewer than two objects, one listed twice, a piece of a cut (the list
does not assemble it; `invalidate_cut_info` first). One undo step ("Assemble"). `next_steps` points at
`get_object_info` of the assembly.

---

### merge_parts

Texture displacement: the merged mesh is new and has none of the texture paint or layers; `texture_changes` says what was lost (`paint_lost`, `layers_lost`), with an `info_messages` line and a `next_steps` entry. Absent when nothing was lost.

Merge an object's parts into one part, as the object list's Mesh boolean does
(`ObjectList::boolean`).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `keep_painting` | boolean | No | Remap painting onto the merged mesh instead of clearing it; left out: the app's setting |

The solid parts are joined by a union (`merged_volumes`) and the negative volumes subtracted
(`subtracted_volumes`); the new object keeps the name and the object's settings, and is the last object
afterwards. Not carried (`not_carried`): modifiers and support volumes, the parts' own settings and
filaments (`part_settings` lists the keys), layer ranges and brim ears. Every instance of the object
becomes part of one mesh in one instance (`instances_merged` says so for more than one). When the union
fails, the parts are joined without it and `boolean` says so, with the app's notification. A piece of
a cut: the app ends the cut's link for the others (`cut_info_invalidated_for`). Refused for one part
with one shell (nothing to merge). One undo step; `next_steps` points at `get_mesh_health` or
`get_object_components` when the result has open edges or several shells.

---

### mesh_boolean
Union, difference or intersection, as the Mesh Boolean tool (gizmo) does, of one object's parts or of whole
objects. It runs the gizmo's own steps (`MeshBooleanOps`): what it reads is captured on the main thread, the
boolean (MCUT, with CGAL where the gizmo falls back to it) runs on the call's thread within its wait, and the
result is applied under one "Mesh Boolean" undo step only if every input is still as captured.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `operation` | string | Yes | `union`, `difference` or `intersection` |
| `object_id` | integer | One of these two | Part mode: the object whose parts are combined; give `volume_ids` with it |
| `volume_ids` | array | With `object_id` | The parts, the source first (difference: the parts to subtract from); any type but a painted modifier |
| `tool_volume_ids` | array | Difference with `object_id` | The parts to subtract |
| `object_ids` | array | One of these two | Object mode: whole objects, the source first (difference: the objects to subtract from) |
| `tool_object_ids` | array | Difference with `object_ids` | The objects to subtract |
| `delete_input` | boolean | No | Difference: delete the tools; intersection: delete the inputs but the source. Not for a union, which always does |
| `keep_painting` | boolean | No | Remap the inputs' painting onto the result; left out: the app's setting (`keep_painting_from`) |

A union and an intersection take two or more inputs; a difference one or more in each list, no input in
both. In part mode the result replaces the first part in its place (`result_volume_ids`), named
"<name> - <operation>" with its type and settings; deleted parts are `deleted_volume_ids` (their ids before
the call). In object mode every instance must lie wholly on one plate and no object may be a piece of a cut;
each object enters as the volume it prints (its parts over every instance, less its negative volumes), and
each result is a new object, the last (`new_object_ids`, `objects` with their placement), with the source's
settings and first instance's place, its modifiers and support blockers and enforcers carried over; the
inputs it replaced are `deleted_object_ids`, and `object_id_changes` lists every object renumbered. A
difference leaves a source the tools leave nothing of as it was (`unchanged_volume_ids` /
`unchanged_object_ids`). The result is put on the bed unless it was sinking. An error, and nothing changed:
inputs that do not overlap (intersection), a boolean that fails (check `get_mesh_health`), one that takes
longer than the call may wait, or inputs changed in the app meanwhile. An open toolbar tool is closed first
(`closed_toolbar_tool`). Refused while an arrange, orient or bed fill runs.

With faces in the same plane (two equal cubes side by side), MCUT nudges the tool by microns and can leave
slivers a few microns thick on those faces, as in the gizmo: the volume is right, the box may reach the
tool's far side.

`merge_parts` is the object list's other Mesh boolean: every part of one object unioned, its negative volumes
subtracted, with no lists.

---

### invalidate_cut_info
End the link the app keeps between the pieces of a cut, as the object list's Invalidate cut info does,
for every piece of that cut (`objects`). Until then the object list does not move, rotate, scale,
mirror or delete a piece's solid parts and connectors on their own, nor assemble its pieces, and the
tools refuse them, naming this call. An object that is not part of a cut changes nothing
(`changed: false`). One undo step.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Any piece of the cut |

---

### reload_from_disk

Texture displacement: a reloaded part is a new mesh without its texture paint (or layers); `texture_changes` is a list of `{object_id, paint_lost, layers_lost, stacks_unused}` for the objects that lost some, with `info_messages` lines and a `next_steps` entry. Absent when nothing was lost.

Reload parts from the files they were loaded from, as the object list's Reload from disk does -- or,
without `object_id`, every object, as the plate menu's Reload All does. Each part takes its file's mesh
as it is now and keeps its place, settings, filament and type (painting as the app's "Keep painted
feature after mesh change" setting says).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | No | The object (default: every object) |
| `volume_id` | integer | No | One part of `object_id` |
| `file_path` | string | No | Where a source file that moved or was deleted is now, or another file to load into the part |

**Returns:**
```json
{"status": "success",
 "reloaded": [{"object_id": 0, "volume_id": 0, "name": "bracket.stl", "source_file": "/tmp/models/bracket.stl"}],
 "objects": [{"object_id": 0, "plate_index": 0, "on_bed": true, "...": "..."}],
 "active_warnings": {"count": 0, "warnings": []}}
```

The app finds a file where it was loaded from, else beside the object's own file (a project's folder).
When it is in neither place the app asks for it; `file_path` answers, as the user's pick would: a file of
the same name (its folder is then searched for the other missing ones), or another file, which replaces
the part ("Do you want to replace it?", answered Yes). The answer is used once: a file still missing after
it cancels the reload before anything changed, and the error names it. Without `file_path`, a missing file
is refused, naming it; with `file_path` and nothing missing, it is refused too (to load another file, use
`replace_volume_with_file`).

Refused: a part not loaded from a file (a shape added in the app); a piece of a cut, as the object list's
Reload from disk is off for one; while an arrange, orient or bed fill runs. Without `object_id`, as the app's
Reload All, every part loaded from a file reloads, a cut piece's too: the parts the cut went through were made
anew and name no file, and a part it left whole reloads as itself. A file that fails to load -- a source file, or the `file_path` that replaces a part -- is named in
`info_messages` ("Unable to reload"), and the others are still reloaded. `objects` gives each changed object's placement; `next_steps` names `get_mesh_health` /
`get_object_components` for a reloaded mesh that needs a look. An open toolbar tool is closed first
(`closed_toolbar_tool`): a painting tool left open kept painting the replaced meshes and wrote that into the
new ones when it closed, and the app's own reload now refuses under one, as its Replace does (probe BF). One
undo step, taken right before the first part changes -- for a part given another file, once that file has
loaded; none when nothing did (until v2.5.0.6 a failed load left one, and a scene not updated for the parts
already reloaded: probe BC).

---

### replace_volume_with_file

Texture displacement: the replacing mesh has none of the part's texture paint (or layers); `texture_changes` says what was lost (`paint_lost`, `layers_lost`, `stacks_unused`), with an `info_messages` line and a `next_steps` entry. Absent when nothing was lost.

Replace a part's mesh with another 3D file, as the object list's Replace 3D file does; with `folder`,
every part whose source file's name the folder holds, as Replace all with 3D files does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | The object |
| `volume_id` | integer | No | The part (needed with `file_path` when the object has several) |
| `file_path` | string | One of these two | The new file (STL, 3MF, STEP, OBJ, ...), holding one part |
| `folder` | string | | A folder holding a file of each part's source file name |

**Returns:** `replaced` (the parts loaded anew: `object_id`, `volume_id`, `name`, `source_file`),
`object_name`, `objects` (placement), `closed_toolbar_tool` when an open toolbar tool was closed first,
`active_warnings`, `next_steps` as `reload_from_disk`.

The new mesh takes the part's place, settings, filament, type and name -- the object's name too when it
has one part -- and its painting as the app's "Keep painted feature" setting says. A file of more than one
part is an error ("Unable to replace with more than one volume"), and nothing changes. With `folder`, a
part whose file is not there, or is its own source file, is skipped, as the menu skips it (the app's list
of what it replaced and skipped is in `info_messages`); a folder with no such file for any part is refused
before anything changes. One undo step for each part replaced, as the app takes them (so a `folder` that
replaced three parts takes three `undo` calls to take back), each taken once its file has loaded: a file that
fails to load leaves none. Refused: a piece of a cut; `file_path` and `folder` both or neither; while an
arrange, orient or bed fill runs.

---

## Transform Tools

### move_object
Move an object to a new position.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `x` | number | No | Plate X position/offset (mm) |
| `y` | number | No | Plate Y position/offset (mm) |
| `z` | number | No | Plate Z position/offset (mm), height above the bed |
| `relative` | boolean | No | Relative move (default: true) |
| `volume_id` | integer | No | Move this volume within the object instead of the whole object (see "A part's move, rotate, scale and mirror" below) |
| `center_on_plate` | boolean | No | Centre the box (the object's, every instance together, or `volume_id`'s) on the plate the object's first instance stands on, or the current plate, in X and Y only, as the move gizmo's Center button does. Refused with `x`, `y`, `z` or `relative`. The answer adds `centered_on_plate` (the plate index) |
| `include_preview` | boolean | No | Include preview |

**Coordinate frame.** `x`, `y` and `z` are plate millimetres along the *plate's* axes — the same
frame `get_object_info` reports `position` and `bounding_box` in, and the frame this tool's own
`position` comes back in. They are not the object's local axes, so a rotated object still moves,
turns and scales along the plate's X, Y and Z. Before v2.3.2 these tools transformed the object's
*mesh*, beneath the instance transform, so on an object whose instance carried a 90° X rotation a
−84 mm Y move came out as a +84 mm Z move and left the part floating 84 mm above the bed, sliced
that way with no error.

Every instance of the object moves by the same amount, so a multi-instance object keeps its
arrangement and the reported `position` — the whole object's bounding-box centre — is the one the
caller asked for.

**Examples:**
```json
// Relative move: shift 10mm in X
{"name": "move_object", "arguments": {"object_id": 0, "x": 10}}

// Absolute position: center of bed
{"name": "move_object", "arguments": {"object_id": 0, "x": 155, "y": 155, "relative": false}}

// Move onto plate 4 (whose area is x[307,563] y[-307,-51]): the object is re-homed onto plate 4
// and the response reports "plate_index": 3
{"name": "move_object", "arguments": {"object_id": 15, "x": 462, "y": -105, "relative": false}}
```

**Placement in the response.** Every transform re-homes each instance onto the plate whose area
now contains it, then answers about the plate each one is on:

| Field | Meaning |
|-------|---------|
| `instance_placement` | One entry per instance: `instance_id`, `plate_index` (the plate it is on, or `null`), `on_bed` (whether its own box is inside that plate's printable area) and `position` (that box's centre) |
| `plate_index` | The plate instance 0 is on after the transform, or `null` when it is on no plate |
| `plate_indices` | Every plate one of the object's instances is on, ascending |
| `on_bed` | Whether every instance is inside the plate it is on |
| `placement_warning` | Present only when `on_bed` is false: which instance is off its plate or on none. A one-instance object's reads as before: "Object positioned outside the printable area of plate N" or "Object is not on any plate" |

Before v2.5.0.6 `on_bed` measured the box around every instance against instance 0's plate, so an
object with a copy inside each of two plates read `on_bed: false`, "outside the printable area of
plate 0".

Before v2.3.2 `on_bed` was measured against whichever plate happened to be *selected*, so a correct
move into another plate's area was reported as "outside printable area"; `move_object` also left the
object registered on its old plate, which sliced it onto the wrong plate with no error.

---

### drop_to_bed
Drop an object, one of its instances, or one of its volumes onto the bed, as the app's Drop does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `instance_id` | integer | No | Drop this instance (then, as after any move, any other instance still above the bed comes down too unless the object's auto drop is off), as `get_object_info`'s `instance_placement` lists them. Left out: every instance |
| `volume_id` | integer | No | Drop this volume within the object instead, on instance 0. Not with `instance_id` |
| `include_preview` | boolean | No | Include preview |

The lowest point goes to Z=0 along the plate's Z, down from above the bed or up from below it
(`Selection::drop`). An object's lowest point is its model parts': modifiers, negative volumes and
support volumes do not count. The whole object moves every instance together, by the lowest one's
distance; then, as after any move (`GLCanvas3D::do_move`), an instance still above the bed comes down
too, unless the object's auto drop setting is off. Only the target object's instances are dropped
afterwards, where the GUI's move drops every floating object in the scene. A sinking object is lifted
whatever its auto drop. With `volume_id` the volume (a part or modifier) moves within the object, on
instance 0, until its own lowest point is at Z=0; then the object drops as after a part moves
(`dropped_to_bed_mm`).

One undo step ("Move object"). An object resting on the bed already (within 0.001 mm) answers
`changed: false` and `lowest_z_mm`, with no undo step. Refused: `volume_id` with `instance_id`, a
one-volume object's `volume_id`, a cut object's solid parts (`invalidate_cut_info` first), a missing
instance, and any call while an arrange, orient or bed fill runs. An open toolbar tool is closed first
for the volume form (`closed_toolbar_tool`).

**Examples:**
```json
// A floating object: its lowest point to Z=0
{"name": "drop_to_bed", "arguments": {"object_id": 0}}
// -> {"status": "success", "object_id": 0, "previous_position": {"x": 128, "y": 128, "z": 27},
//     "position": {"x": 128, "y": 128, "z": 20}, "lowest_z_mm": 7, "moved_z_mm": -7,
//     "instances_moved": [{"instance_id": 0, "z_change_mm": -7}], "plate_index": 0, "on_bed": true, ...}

// A raised part, within its object
{"name": "drop_to_bed", "arguments": {"object_id": 0, "volume_id": 1}}
// -> {"status": "success", "object_id": 0, "volume_id": 1, "previous_position": {...},
//     "position": {...}, "moved_z_mm": -5, "dropped_to_bed_mm": 0, ...}
```

---

### rotate_object
Rotate an object.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `x` | number | No | Rotation about the plate's X axis (degrees) |
| `y` | number | No | Rotation about the plate's Y axis (degrees) |
| `z` | number | No | Rotation about the plate's Z axis, the vertical (degrees) |
| `relative` | boolean | No | `true` (the default): `x`, `y` and `z` are the change in degrees. `false` is refused: absolute rotation is not supported |
| `volume_id` | integer | No | Rotate this volume within the object instead of the whole object (see "A part's move, rotate, scale and mirror" below) |
| `include_preview` | boolean | No | Include preview |

**Example:**
```json
{"name": "rotate_object", "arguments": {"object_id": 0, "z": 45}}
```

Every rotation is a change from where the object is. To reach an orientation, subtract its
`rotation_degrees` (from `get_object_info`) from the one wanted and pass the difference.
`relative: false` used to be accepted and applied as a change anyway; it is now refused with
"absolute rotation is not supported: pass the change in degrees, relative to rotation_degrees from
get_object_info".

**Coordinate frame.** `x`, `y` and `z` are plate millimetres along the *plate's* axes — the same
frame `get_object_info` reports `position` and `bounding_box` in, and the frame this tool's own
`position` comes back in. They are not the object's local axes, so a rotated object still moves,
turns and scales along the plate's X, Y and Z. Before v2.3.2 these tools transformed the object's
*mesh*, beneath the instance transform, so on an object whose instance carried a 90° X rotation a
−84 mm Y move came out as a +84 mm Z move and left the part floating 84 mm above the bed, sliced
that way with no error.

Rotations are applied X, then Y, then Z, about the object's bounding-box centre, so the object turns
in place. The `rotation_degrees` in the response are the instance's own — the same numbers
`get_object_info` reports — and now change to reflect what was asked; before v2.3.2 they never moved,
because the rotation went into the mesh instead.

**The object stays on the bed.** After the turn, the object is dropped back onto Z = 0, as the GUI
does after a rotation, unless it was sinking below the bed before; a sunk object stays sunk.
Instances with `auto_drop` off (set in some 3MF files) are left where the turn put them. Before
v2.5.0.6 a rotation about the centre left the object partly under the bed or floating above it.
`on_bed` measures the object's exact geometry; before v2.5.0.6 it measured the mesh's own box turned
with the object, whose corners sit below a tilted part, so a part standing on the bed read
`on_bed: false`.

**Placement in the response.** Every transform re-homes each instance onto the plate whose area
now contains it, then answers about the plate each one is on:

| Field | Meaning |
|-------|---------|
| `instance_placement` | One entry per instance: `instance_id`, `plate_index` (the plate it is on, or `null`), `on_bed` (whether its own box is inside that plate's printable area) and `position` (that box's centre) |
| `plate_index` | The plate instance 0 is on after the transform, or `null` when it is on no plate |
| `plate_indices` | Every plate one of the object's instances is on, ascending |
| `on_bed` | Whether every instance is inside the plate it is on |
| `placement_warning` | Present only when `on_bed` is false: which instance is off its plate or on none. A one-instance object's reads as before: "Object positioned outside the printable area of plate N" or "Object is not on any plate" |

Before v2.5.0.6 `on_bed` measured the box around every instance against instance 0's plate, so an
object with a copy inside each of two plates read `on_bed: false`, "outside the printable area of
plate 0".

Before v2.3.2 `on_bed` was measured against whichever plate happened to be *selected*, so a correct
move into another plate's area was reported as "outside printable area"; `move_object` also left the
object registered on its old plate, which sliced it onto the wrong plate with no error.

---

### scale_object
Scale an object.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `x` | number | No | Scale factor along the plate's X axis (must be > 0) |
| `y` | number | No | Scale factor along the plate's Y axis (must be > 0) |
| `z` | number | No | Scale factor along the plate's Z axis, the vertical (must be > 0) |
| `uniform` | boolean | No | Apply X scale to all axes. With `uniform`, give `x`: a `y` or `z` without it is refused ("uniform scales every axis by x: give x"), since it used to be ignored |
| `volume_id` | integer | No | Scale this volume within the object instead of the whole object (see "A part's move, rotate, scale and mirror" below) |
| `include_preview` | boolean | No | Include preview |

**Examples:**
```json
// Uniform scale: 150%
{"name": "scale_object", "arguments": {"object_id": 0, "x": 1.5, "uniform": true}}

// Non-uniform: double the height above the bed, whatever the object's rotation
{"name": "scale_object", "arguments": {"object_id": 0, "z": 2.0}}
```

**Coordinate frame.** `x`, `y` and `z` are plate millimetres along the *plate's* axes — the same
frame `get_object_info` reports `position` and `bounding_box` in, and the frame this tool's own
`position` comes back in. They are not the object's local axes, so a rotated object still moves,
turns and scales along the plate's X, Y and Z. Before v2.3.2 these tools transformed the object's
*mesh*, beneath the instance transform, so on an object whose instance carried a 90° X rotation a
−84 mm Y move came out as a +84 mm Z move and left the part floating 84 mm above the bed, sliced
that way with no error.

Scaling is about the object's bounding-box centre, so it grows in place, and the `scale` in the
response is the instance's own factor — the number `get_object_info` reports. The object is then
dropped back onto the bed (Z = 0), as the GUI does, unless it was sinking below it before. Before
v2.5.0.6 it was not: a uniform 1.49× scale of a 99 mm figurine left its feet 24 mm under the bed.
Factors must be positive: zero makes the instance transform singular, and a negative factor is a mirror, which
`mirror_object` does properly.

A *non-uniform* scale along plate axes on an object whose rotation is not a multiple of 90° is a
shear, and nothing can make it otherwise. It is applied, and the response carries a `skew_warning`
saying so. The GUI avoids this by refusing world coordinates for such an object; use `uniform: true`,
or unrotate the object first. Uniform scale is frame-independent and always exact.

**Placement in the response.** Every transform re-homes each instance onto the plate whose area
now contains it, then answers about the plate each one is on:

| Field | Meaning |
|-------|---------|
| `instance_placement` | One entry per instance: `instance_id`, `plate_index` (the plate it is on, or `null`), `on_bed` (whether its own box is inside that plate's printable area) and `position` (that box's centre) |
| `plate_index` | The plate instance 0 is on after the transform, or `null` when it is on no plate |
| `plate_indices` | Every plate one of the object's instances is on, ascending |
| `on_bed` | Whether every instance is inside the plate it is on |
| `placement_warning` | Present only when `on_bed` is false: which instance is off its plate or on none. A one-instance object's reads as before: "Object positioned outside the printable area of plate N" or "Object is not on any plate" |

Before v2.5.0.6 `on_bed` measured the box around every instance against instance 0's plate, so an
object with a copy inside each of two plates read `on_bed: false`, "outside the printable area of
plate 0".

Before v2.3.2 `on_bed` was measured against whichever plate happened to be *selected*, so a correct
move into another plate's area was reported as "outside printable area"; `move_object` also left the
object registered on its old plate, which sliced it onto the wrong plate with no error.

---

### mirror_object
Mirror an object along an axis.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `axis` | string | Yes | Plate axis to mirror across: "x", "y", or "z" |
| `volume_id` | integer | No | Mirror this volume within the object instead of the whole object (see "A part's move, rotate, scale and mirror" below) |
| `include_preview` | boolean | No | Include preview |

**Coordinate frame.** `x`, `y` and `z` are plate millimetres along the *plate's* axes — the same
frame `get_object_info` reports `position` and `bounding_box` in, and the frame this tool's own
`position` comes back in. They are not the object's local axes, so a rotated object still moves,
turns and scales along the plate's X, Y and Z. Before v2.3.2 these tools transformed the object's
*mesh*, beneath the instance transform, so on an object whose instance carried a 90° X rotation a
−84 mm Y move came out as a +84 mm Z move and left the part floating 84 mm above the bed, sliced
that way with no error.

The reflection is across a plate plane through the object's bounding-box centre, so the object stays
where it is, and a resting object stays on the bed (it is dropped to Z = 0 afterwards, as in the GUI,
unless it was sinking). Before v2.3.2 it reflected the mesh about the volume origin, which moved an asymmetric
object by its own width — and about the object's local axis, so on a rotated object "mirror z" was
not a vertical flip at all.

**Placement in the response.** Every transform re-homes each instance onto the plate whose area
now contains it, then answers about the plate each one is on:

| Field | Meaning |
|-------|---------|
| `instance_placement` | One entry per instance: `instance_id`, `plate_index` (the plate it is on, or `null`), `on_bed` (whether its own box is inside that plate's printable area) and `position` (that box's centre) |
| `plate_index` | The plate instance 0 is on after the transform, or `null` when it is on no plate |
| `plate_indices` | Every plate one of the object's instances is on, ascending |
| `on_bed` | Whether every instance is inside the plate it is on |
| `placement_warning` | Present only when `on_bed` is false: which instance is off its plate or on none. A one-instance object's reads as before: "Object positioned outside the printable area of plate N" or "Object is not on any plate" |

Before v2.5.0.6 `on_bed` measured the box around every instance against instance 0's plate, so an
object with a copy inside each of two plates read `on_bed: false`, "outside the printable area of
plate 0".

Before v2.3.2 `on_bed` was measured against whichever plate happened to be *selected*, so a correct
move into another plate's area was reported as "outside printable area"; `move_object` also left the
object registered on its old plate, which sliced it onto the wrong plate with no error.

---

### A part's move, rotate, scale and mirror (`volume_id`)
`move_object`, `rotate_object`, `scale_object` and `mirror_object` with `volume_id` change that volume
(a part, modifier, negative or support volume) within its object, as the object manipulation panel does
for a part selected in the object list in World coordinates:

- the same plate axes as for a whole object, on instance 0: a move's `x`, `y`, `z` are plate mm (the
  volume's box centre with `relative: false`), a rotation and a scale turn and grow the volume about its
  own box's centre, a mirror flips it across that centre. The volume is the object's, so every copy of
  the object shows the change, each in its own frame;
- then, as the GUI does after a part changed (`GLCanvas3D::do_move`, `do_rotate`, `do_scale`), an object
  with auto-drop comes down onto the bed: after a move one that floats, after a rotation or scale one
  that was resting, as for a whole object. `dropped_to_bed_mm` says how far (instance 0). Modifiers and
  support volumes never stand on the bed: only solid parts count;
- the answer: the volume's row as `get_object_info` lists it (`volume_id`, `name`, `type`,
  `bounding_box`, `position`), `previous_position`, `dropped_to_bed_mm`, `skew_warning` for a scale
  along plate axes that shears a turned part, and the object's placement fields. One undo step; a
  change of nothing (a move by zero, a scale of 1) takes none, with `changed: false`.

`volume_id` given as `null`, text that is not a whole number, a fraction or a negative number is refused
("omit volume_id for the whole object"): it is never read as the whole object. The same holds for
`delete_object`, `rename_object` and the settings tools, and for every true-or-false and text argument of
the part tools (`keep_height`, `keep_painting`, `shape`, `file_path`, ...): given `null`, it is refused
rather than read as left out.

Refused: a one-volume object (its only volume moves with the object: omit `volume_id`), a cut object's
solid parts and connectors (the object list does not move them on their own: `invalidate_cut_info`
first), and any call while an arrange or orient runs. An open toolbar tool is closed first
(`closed_toolbar_tool`).

```json
{"name": "move_object", "arguments": {"object_id": 0, "volume_id": 1, "x": 128, "y": 128, "z": 10, "relative": false}}
{"name": "scale_object", "arguments": {"object_id": 0, "volume_id": 1, "x": 0.5, "uniform": true}}
```

---

### flatten_object
Orient one object to lay flat on its best face, the way the GUI's **Orient** does for a selection.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `include_preview` | boolean | No | Include preview |

The object replaces the current selection and is turned, every instance of it; no other object
moves. Before v2.5.0.6 this oriented every object on the current plate. It answers once the orient
has been applied, with the object's placement as `rotate_object` reports it (`status: success`,
`position`, `rotation_degrees`, `scale`, `changed` and the placement fields; see
[Waiting for the job](#waiting-for-the-job)). One `undo` puts the object back; it comes back selected.

Refused, with nothing selected or oriented, when the job would not orient this object alone: another
job (an arrange or an orient) is still running; the object is marked not printable, which the orient
job leaves out (and, finding nothing selected, would orient every other object instead); an instance
of it is on a locked plate (the job does not turn it, but drops the whole object by its first
instance's new bottom, which moves the locked instance up or down, maybe into the bed; the message
names the instances); or the 3D view has not caught up with the object (it postpones its scene
reloads while another tab is shown, and this call first asks it to catch up), so the selection is
not exactly this object. Each message says what to do instead.

---

## Object Operations

### clone_object
Create copies of an object.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `count` | integer | No | Number of clones, 1 or more (default: 1). A count below 1 is refused before anything runs: it used to make no copy and still rearrange the plate |
| `duplicate` | boolean | No | Independent copies (true) vs linked instances (false) |
| `destination_plate` | integer | No | Target plate (default: current plate) |
| `include_preview` | boolean | No | Include preview |

**Example:**
```json
{"name": "clone_object", "arguments": {"object_id": 0, "count": 3, "duplicate": true}}
```

The copies are placed by an arrange of the destination plate, and the answer comes once it has been
applied: besides `copies_created`, `new_object_ids` (duplicates) or `total_instances` (instances), it
lists `objects`, every object on that plate with its placement, as `arrange_objects` does (see
[Waiting for the job](#waiting-for-the-job)). The arrange re-sorts every object in the scene: the
ids the answer gives (`source_object_id` / `object_id`, `new_object_ids`) are those after it, and
`object_id_changes` lists every object whose `object_id` changed. The copies and their arrange are one
undo step (the arrange's own step used to come after the copies, so an undo took back only the
arrange). While
another job runs it is refused before anything is copied.

---

### set_instance_count
Set how many instances (linked copies: one mesh, each placed on its own) an object has, as the GUI's
**Set number of instances** does, without its number dialog.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `count` | integer | Yes | How many instances, 1 to 1000 |
| `include_preview` | boolean | No | Include preview |

New instances go a small step from the last one (12.8 mm in X and Y on a 256 mm bed), as **Add
instance** puts them, not where there is room. When one stands on no plate -- many copies step past the
bed's edge -- `next_steps` names `arrange_objects` with `all_plates: true`, since a plate's arrange takes
only the instances it holds; when they only overlap another instance or stand partly off their plate,
`arrange_objects` for that plate. A lower count removes the last instances (**Remove instance**); to
remove a chosen one, `delete_object` with `instance_id`; to remove the object, `delete_object`. The
answer gives `instance_count_before`, `instance_count`, `added_instance_ids` or
`removed_instance_ids`, and each instance's placement (`instance_placement`). One undo step; the same
count is `changed: false`, with none. Refused, as the GUI's menu is, for an object with an unprintable
instance (make it printable with `set_object_printable`) and for a piece of a cut (`invalidate_cut_info`
ends the cut), and while an arrange, orient or bed fill runs. An open toolbar tool is closed first
(`closed_toolbar_tool`). A new instance that lands on a spiral-vase plate gives the object the vase's
settings, as in the GUI; the app's notice is in `info_messages`.

---

### fill_bed_with_instances
Fill the free space of a plate with instances of an object, as the GUI's **Fill bed with instances**
does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `instance_id` | integer | No | The instance whose plate is filled and whose placement the new ones copy (default 0) |
| `spacing_mm`, `auto_rotate`, `allow_multiple_materials`, `align_to_y_axis`, `avoid_calibration_region`, `reset_options` | | No | The arrange menu's options, as `arrange_objects` takes and saves them |
| `include_preview` | boolean | No | Include preview, drawn once the fill has been applied |

The plate the instance stands on is made current, the fill adds as many instances as its estimate of
the free area allows, then the plate's objects are arranged, as the GUI's fill does. The answer comes
once both are applied: `plate_index`, `instances_added` (0 when nothing more fits), `instance_count`,
`arrange_options`, every object on the plate with its placement, and `object_id_changes` (the arrange
re-sorts every object in the scene). The fill's estimate can add more than the arrange then fits:
`instances_on_no_plate` lists those, and `next_steps` names `arrange_objects` with `all_plates: true`
to put them on plates of their own, and their removal -- `set_instance_count` when they are the last
instances, else `delete_object` with the highest `instance_id`. One undo step undoes both, where
the GUI's takes two. Refused for an object with an unprintable instance or a piece of a cut, for an
instance on no plate, and while another job runs; see [Waiting for the job](#waiting-for-the-job).

---

### cut_object

Texture displacement: the pieces are new meshes without the original's texture paint or layers; `texture_changes` says what was lost, with an `info_messages` line and a `next_steps` entry. Absent when nothing was lost.

Cut an object at a specified Z height.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `z_height` | number | Yes | Cut height in plate mm, measured from the bed |
| `keep` | string | No | "below" (the default), "above", or "both". Any other value is refused, listing these: it used to be cut as "below" |

**Example:**
```json
{"name": "cut_object", "arguments": {"object_id": 0, "z_height": 25, "keep": "below"}}
```

`z_height` is in plate millimetres, the same frame `get_object_info` reports, and the object's own
rotation is accounted for: `Cut` brings each mesh into the cut plane's frame with
`get_matrix_no_offset()`, so the instance's rotation and scale are already applied there and the
handler only has to subtract the instance's offset.

It is the app's own horizontal cut (`Plater::cut_horizontal`'s), and its result goes in as the cut
tool's does (`Plater::apply_cut_object_to_model`): the pieces are the last objects afterwards
(`new_object_ids`), each on the plate and in the object list, and the original's index is free, so
every object after it moves down by one. One undo step ("Cut by Plane"). Before v2.5.0.6 the pieces
were added to the model alone -- on no plate, `get_scene_info` listed them under `unplaced_objects`,
and missing from the object list -- and the cut took no undo step, so an undo after it also undid the
call before it. Refused while an arrange or orient runs (the job finalizes through the object the cut
deletes); an open toolbar tool is closed first (`closed_toolbar_tool`).

---

### delete_object

Texture displacement: deleting a volume drops its texture paint, and the layers with it when it was the first model part; `texture_changes` says so (also `stacks_unused` when a stack is left on a part the object does not read). Absent when nothing was lost.

Remove an object from the project, or with `volume_id` one of its volumes, or with `instance_id` one of
its instances, as the object list's Delete does, in one undo step ("Delete Selected Objects"). Before v2.5.0.6 deleting an object took no
undo step, so an undo after it also undid the call before it.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `volume_id` | integer | No | Delete this volume (a part, modifier, negative or support volume) instead of the object |
| `instance_id` | integer | No | Delete this instance (as `get_object_info`'s `instance_placement` lists them) instead of the object; not with `volume_id` |
| `include_preview` | boolean | No | Include preview |

- **An object:** the objects after it move down by one. A piece of a cut asks, in the app, whether to
  delete it and end the cut's link for the other pieces; MCP answers Delete, and
  `cut_info_invalidated_for` lists those pieces (by their ids afterwards).
- **A volume:** refused for the object's last solid part (delete the object) and for a cut object's
  solid part, negative volume or connector (`invalidate_cut_info` first), as the object list refuses
  them. When one volume is left, its own settings move to the object, as the list moves them
  (`settings_moved_to_object`), and its transform moves into the instances. The answer lists the
  deleted volume and the volumes left, with the object's placement.
- **An instance:** the object list's Delete on that instance's row. The instances after it move down
  by one (`instance_ids_shifted`), and each stays on its plate: before v2.5.0.6 the plates kept every
  later instance under its old number (probe AM). Refused for the object's only instance, which is the
  object (the list's "Last instance of an object cannot be deleted"): delete the object. The answer
  gives `instance_count` and the placement of the instances left. To remove the last instances,
  `set_instance_count`.

An open toolbar tool is closed first (`closed_toolbar_tool`); refused while an arrange or orient runs.

---

### rename_object
Rename an object. The name is in the G-code (object labels, `EXCLUDE_OBJECT` names,
`{first_object_name}`), so the plates holding the object are marked not sliced, and the next slice
writes their G-code again with the new name.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `new_name` | string | Yes | New name |
| `volume_id` | integer | No | Rename this volume instead of the object |

It is the object list's rename: a one-part object's part takes the object's new name too, and
renaming a one-part object's part (`volume_id` 0) renames that part alone -- the list shows no row for
it, and the object keeps its name. An empty
name or one with a character the list refuses (`<>:/\|?*"`) is refused, and the same name again
changes nothing (`changed: false`, no undo step). A volume's name is not in the G-code, so renaming a
volume leaves the plates' results as they are.

---

### transform_objects
Apply transforms to multiple objects in batch.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `transforms` | array | Yes | Array of transform operations |

Each entry takes `object_id` plus any of `position` (absolute, unspecified axes preserved), `rotation`
(degrees, incremental) and `scale` (factors, or `{"uniform": v}`).

**Example:**
```json
{
  "name": "transform_objects",
  "arguments": {
    "transforms": [
      {"object_id": 0, "position": {"x": 10, "y": 0}},
      {"object_id": 1, "rotation": {"z": 90}},
      {"object_id": 2, "scale": {"uniform": 1.5}}
    ]
  }
}
```

All three are in the plate's frame, exactly as `move_object`, `rotate_object` and `scale_object`
apply them — see the coordinate-frame note on `move_object`. A rotation or scale drops a resting
object back onto the bed, as `rotate_object` and `scale_object` do, unless the entry gives
`position.z`: an explicit Z is kept as given, as `move_object` keeps it.

**All or nothing.** Every entry is checked before any is applied. If one is rejected -- an
`object_id` that is not an object, a value that is not a number (`{"z": "90"}`), a `position`,
`rotation` or `scale` that is not an object, or scale factors that are not all positive -- nothing is applied,
`status` is `error`, and `results` lists each rejected entry with its position in the batch
(`entry`), its `object_id` and the reason. A batch that applied the good entries and rejected the
rest used to leave an object moved but unreported, still counted on its old plate. One undo step
undoes the whole batch; a batch that changes nothing takes none.

On success `results` has one entry per transform, in order, with `entry`, `object_id`, `position`,
`changed` and the same placement fields the single-object transforms return (`instance_placement`,
`plate_index`, `plate_indices`, `on_bed`, `placement_warning`), each instance measured on the plate
it landed on. An object named in several
entries reports where it ended up in each.

---

## Plate Tools

### order_objects
Sort a plate's objects, as the plate menu's Order By does. On a by-object plate the object list's order is
the print order.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `by` | string | Yes | `name`, `filament`, `height` or `size` |
| `descending` | boolean | No | Sort descending. Default false (ascending) |
| `plate_index` | integer | No | The plate to sort, made current first. Default: the current plate |
| `all_plates` | boolean | No | Sort every plate. Not with `plate_index` |

Each plate's objects are sorted within the list positions that plate holds, so other plates keep theirs.
The app reverses a list that already has the order, so the tool sorts again until the direction asked is
the one the objects have. Objects already in that order: `changed: false`, no undo step; otherwise one
undo step. A sort renumbers objects, those on other plates too. An open toolbar tool is closed first
(`closed_toolbar_tool`); refused while an arrange, orient or other UI job runs.

**Returns:** `changed`, `by`, `descending`, `plates` (each `plate_index` with its `object_ids` in order),
`object_id_changes`, and `next_steps` (`get_scene_info`) after a change.

```json
{"name": "order_objects", "arguments": {"by": "height", "descending": true, "plate_index": 0}}
```

---

### add_plate
Add a new build plate to the project.

**Parameters:** None

**Returns:** New plate index

Refused while an arrange, orient or bed fill runs: the job places objects by the plates as they were
when it started, and a new plate can re-flow the plate grid.

---

### select_plate
Switch to a different plate. Refused while an arrange, orient or bed fill runs: a plate's arrange
applies its result to the current plate, so a plate selected under it would take the arranged objects.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `plate_index` | integer | Yes | Plate to select (0-indexed) |

---

### delete_plate
Remove a plate from the project. A slice in progress is cancelled first, and a Slice All run with it:
the response then carries `slice_cancelled: true` and an `info_messages` line saying so; call
`slice_all` again. Plates sliced before keep their results. A call that deletes nothing (an index out
of range, the last plate) leaves the slice running. Refused while an arrange, orient or bed fill runs.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `plate_index` | integer | Yes | Plate to delete |

---

### set_prime_tower_position
Move a plate's prime tower. The tower is printed plastic occupying bed area; without this tool an
agent could see a prime-tower collision and had no way to resolve it except asking the user to drag
the tower in the GUI.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `x` | number | Yes | Tower body front-left corner X, **plate millimetres** |
| `y` | number | Yes | Tower body front-left corner Y, **plate millimetres** |
| `plate_index` | integer | No | Plate to move the tower on (0-based). Default: the selected plate |

`x` / `y` are in the same frame `get_object_info` and `get_scene_info` report object bounding boxes
in, and are exactly what `get_scene_info` returns as `plates[].prime_tower.position`: read it,
adjust it, write it back. They are a **corner**, not a centre — see the note under `get_scene_info`.
The tool converts to the plate-local `wipe_tower_x` / `wipe_tower_y` project keys itself.

**Validation.** The position is refused when the tower **plus its brim** would not fit inside the
plate's printable area; the error carries `allowed_range` in plate millimetres. That range is the
one OrcaSlicer's own arranger clamps to, so a position this tool accepts is one the slicer keeps.
A tower too large for the plate at all is refused with a message saying so.

Overlapping an object, an excluded area or a collision volume (`kind: "exclusion_volume"`, when the tower's height
reaches its Z range) is **not** refused — an agent rearranging a plate moves
things through each other's way on purpose. The move is applied and the overlaps come back in
`conflicts`, with `conflict_note` warning that slicing will report a clearance error until it is
resolved.

`undo` puts the tower back: the tool takes a snapshot after validating and before writing.

**Example:**
```json
{"name": "set_prime_tower_position", "arguments": {"plate_index": 2, "x": 40.0, "y": 210.0}}
```

**Returns:**
```json
{
  "status": "success",
  "plate_index": 2,
  "previous_position": {"x": 165.0, "y": 250.0},
  "position": {"x": 40.0, "y": 210.0},
  "allowed_range": {"min_x": 4.0, "max_x": 189.0, "min_y": 4.0, "max_y": 209.0, "frame": "plate_mm"},
  "prime_tower": { "...": "the same object get_scene_info reports" },
  "conflicts": [],
  "active_warnings": {"count": 0, "warnings": []}
}
```

---

### set_plate_settings
Change a plate's own settings, as its settings dialog, its name editor and its lock icon do.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `plate_index` | integer | No | The plate (default: the current plate) |
| `name` | string | No | The plate's name, up to 250 characters; `""` for none |
| `locked` | boolean | No | A locked plate's objects stay where they are when arranging and orienting |
| `bed_type` | string | No | `"global"`, or a bed type the printer offers, as the config spells it: `"Cool Plate"`, `"Engineering Plate"`, `"High Temp Plate"`, `"Textured PEI Plate"`, `"Textured Cool Plate"`, `"Supertack Plate"` |
| `print_sequence` | string | No | `"global"`, `"by layer"` or `"by object"` |
| `first_layer_filament_order` | `"auto"` or array | No | Every filament number (1-based) once, in the order the first layer prints them |
| `other_layers_filament_order` | `"auto"` or array | No | Ranges `{from_layer (2 or more), to_layer (null or left out: the last layer), order}`, each with every filament once; ranges may not share a layer |
| `spiral_vase` | string | No | `"global"`, `"on"` or `"off"` |

Only what the call gives changes, in one undo step ("Plate Settings"); the same settings again answer
`changed: false`, with none. The answer's `settings` are in this tool's own argument shape -- sent back
as they are, they change nothing -- `effective` says what applies (the plate's own setting, else the
global one: the project's bed type, the print settings' sequence and vase), and `changed_settings`
which changed. `get_scene_info` reports both for every plate.

- **The plate made current:** a change to a slicing setting (all but `name` and `locked`) first makes
  the plate the current one, as its settings icon does (`current_plate_index`), and the plate loses its
  slice. `print_sequence: "by object"` leads to `arrange_objects` of the plate (`next_steps`), as the
  app's notice suggests.
- **Spiral vase:** `"on"` is the dialog's Enable, answered Yes to its question ("Change these settings
  automatically?"; its No cancels the vase, so no argument asks for it; the question is in
  `info_messages`): every object on the plate gets the object settings the vase needs -- one wall, no
  top shell, no infill, no support, traditional timelapse. They are the object's, so its copies on other
  plates print with them too: `vase_settings_applied` lists each object changed, its settings and
  `also_on_plates`. Before v2.5.0.6 only the plate's first object got them (probe AN). `"off"` and
  `"global"` leave those settings on the objects; `next_steps` then names `reset_object_config` for
  them. On a plate that follows a vase turned on in the print settings, `"on"` changes nothing (the
  plate keeps following it; `spiral_vase_note`).
- **Name:** a rename runs what the plate's own rename runs after the name (`Plater::refresh_after_plate_rename`): when the
  plate's slice was valid and the new name invalidates it (a G-code export that uses `{plate_name}`), the answer carries
  `slice_invalidated: true` and, on the current plate, the re-export starts.
- **Refused, before anything changes:** a change to a plate's own bed type on a printer that is not
  Bambu Lab's (the dialog greys it out there; the plate follows the global bed type, `apply_config`'s
  project `curr_bed_type`), a bed type the printer does not offer, a filament order that does not list
  each filament once, a custom order while the project has mixed filaments (the dialog turns it off), a
  range starting before layer 2, ending before it starts or overlapping another, and a name over 250
  characters. A value the plate already has is never refused, whatever the printer offers now (a plate
  from a Bambu Lab project keeps its bed type): the settings a plate reports can always be sent back.
- **Refused while an arrange, orient or bed fill runs:** an arrange of every plate locks the plates whose
  print sequence differs while it runs and unlocks them after, and a plate's arrange applies its result
  to the current plate. `select_plate`, `add_plate` and `delete_plate` are refused then too, and
  `get_slicing_status` puts back the plate a Slice All run moved from only once no such job runs.

---

## Preset & Config Tools

### get_presets
List the presets available for the **selected printer**. The list is exactly what the preset combo
boxes show: visible presets compatible with the current printer, system and user alike.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `type` | string | No | `printer`, `filament`, `print`, or `all` (default) |
| `vendor` | string | No | Only presets from this vendor (case-insensitive substring) |
| `name_contains` | string | No | Only presets whose name contains this (case-insensitive) |
| `summary` | boolean | No | Default `true`: identifying fields only. `false` adds every config key of every match. |
| `limit` | integer | No | Max presets per type. Default 25 with `summary`, 5 without. `0` = no cap. |
| `installed` | boolean | No | Default `true`: the presets installed. `false`: what is not installed yet, which `install_presets` installs (see below) |

**Why it is capped and summarised:** the unfiltered full-config response is ~1.9 MB and the
unfiltered `summary` response is still ~54,600 characters — both over an MCP client's per-result
limit, so the tool could not be answered at all. `summary` decides whether each preset carries its
`config` blob; `limit` decides how many presets of each type come back. The response shape is
otherwise unchanged (the same `printerPresets` / `filamentPresets` / `printProcessPresets` arrays).

When the cap dropped anything, the response carries a top-level `hint` naming the filters, and
`query.truncated` is `true`. `query.counts` still reports **every** preset that matched;
`query.returned` reports how many are in the arrays.

**Example - find a PETG profile for the current printer in one call:**
```json
{"name": "get_presets", "arguments": {"type": "filament", "name_contains": "PETG", "vendor": "Flashforge"}}
```

**Returns:**
```json
{
  "filamentPresets": [
    {
      "name": "Flashforge PETG Pro @FF C5P",
      "is_default": false,
      "is_selected": true,
      "is_system": true,
      "vendor": "Flashforge",
      "version": "02.03.00.01",
      "filament_type": "PETG"
    }
  ],
  "query": {
    "type": "filament",
    "vendor": "Flashforge",
    "name_contains": "PETG",
    "summary": true,
    "limit": 25,
    "compatible_with_selected_printer_only": true,
    "counts": {"filamentPresets": 4},
    "returned": {"filamentPresets": 4},
    "truncated": false
  }
}
```

`filament_type` (filaments) and `printer_model` (printers) are included whenever the preset has
them, so material searches do not need the full config.

**Returns (unfiltered, truncated):**
```json
{
  "filamentPresets": ["... 25 presets ..."],
  "query": {
    "type": "filament",
    "vendor": "",
    "name_contains": "",
    "summary": true,
    "limit": 25,
    "compatible_with_selected_printer_only": true,
    "counts": {"filamentPresets": 318},
    "returned": {"filamentPresets": 25},
    "truncated": true
  },
  "hint": "Showing 25 of 318 filamentPresets. Narrow it with type, vendor or name_contains, raise limit, or pass limit: 0 for the whole list."
}
```

**Not installed (`installed: false`):** what the Setup Wizard's printer and filament pages offer, and
`install_presets` installs:
- printers of the vendors installed whose model and nozzle are not enabled;
- printers of a vendor not installed at all, when `vendor` names it (its folder or its name, a part of
  either): `vendors_not_installed` lists those vendors. Their profiles are read as shipped, off the
  app's main thread, as the wizard reads them;
- filaments of the vendors installed (the Orca filament library among them) not enabled that suit the
  selected printer. A vendor's own filaments come with its printer.

`type` is `printer`, `filament` or `all`; `summary: false` is refused (install one to read its
settings). Each entry says what `install_presets` needs:

```json
{
  "status": "success",
  "printerPresets": [{"name": "Flashforge AD5X 0.6 nozzle", "vendor": "Flashforge", "vendor_id": "Flashforge",
                      "printer_model": "Flashforge AD5X", "nozzle": "0.6", "installed": false}],
  "vendors_not_installed": ["Anker", "Anycubic", "BBL", "..."],
  "filamentPresets": [{"name": "Generic PETG HF @System", "vendor": "Generic", "filament_type": "PETG", "installed": false}],
  "query": {"type": null, "installed": false, "vendor": "", "name_contains": "", "limit": 25,
            "counts": {"printerPresets": 3, "filamentPresets": 41}, "returned": {"printerPresets": 3, "filamentPresets": 25},
            "truncated": true},
  "hint": "Showing 25 of 41 filamentPresets. ... Printers of a vendor not installed (vendors_not_installed) are listed when vendor names it. install_presets installs them by name."
}
```

---

### install_presets
Install printer and filament presets the user has not installed, as the Setup Wizard does, without its
window. A printer's vendor profiles are laid into the app's data folder (`system/<vendor>`) when its
vendor is not installed yet, and its model and nozzle are enabled in the app config; a filament is
enabled. The install is the wizard's own, `PresetBundle::apply_vendor_config`, in the merge mode the
cloud sync uses (it adds to what is installed and removes nothing), followed by what the wizard's Finish
runs: every preset reloaded, the preset tabs and selectors refreshed, the app config saved.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `printers` | string[] | No | Printer preset names, as `get_presets {installed: false}` lists them |
| `filaments` | string[] | No | Filament preset names |
| `vendor` | string | No | The vendor of printers not installed, when its folder does not begin their names (Bambu Lab's is `BBL`) |

At least one name is needed. A printer of a vendor that is not installed is found among the vendors
whose folder begins its name, or the one `vendor` names.

**Returns:**
```json
{
  "status": "success", "changed": true,
  "installed": {"printers": [{"name": "Anker M5 0.4 nozzle", "vendor": "Anker", "vendor_id": "Anker",
                              "printer_model": "Anker M5", "nozzle": "0.4", "installed": true}],
                "filaments": []},
  "already_installed": [],
  "vendors_added": ["Anker"],
  "filaments_enabled": ["Generic PLA @System"],
  "selected_printer": "Flashforge Creator 5 Pro 0.4 nozzle",
  "selection_kept": true,
  "filament_maps_restored": ["filament_map"],
  "project_settings_changed": [],
  "filaments": [...],
  "next_steps": [{"tool": "select_preset", "arguments": {"type": "printer", "name": "Anker M5 0.4 nozzle"},
                  "why": "'Anker M5 0.4 nozzle' is installed, not selected: ..."}]
}
```
`filaments_enabled` is every filament the app enabled, the ones the app adds with a new printer (its
default materials) too. The printer is not selected, unlike the wizard's Finish: a switch replaces the
filament slots and their colours, so it is its own call (`next_steps`). `selection_kept` says whether the
reload left the printer, print preset and filament slots selected as they were. It keeps each preset the
printer still shows and replaces one it does not (upstream's `load_selections`) -- a slot left on a
preset the printer does not show, for instance -- and `selection_changed` names each: `{"preset": "printer" | "print" | "filament", "slot"
(a filament's), "before", "after"}`. The reload gives every
slot extruder 1 again (upstream's `load_selections`); the install puts the project's filament maps back
(which extruder, nozzle and nozzle volume each slot prints with), and `filament_maps_restored` names them.
`project_settings_changed` lists any other project setting the reload changed. A call that names only what is installed changes nothing: `changed: false`, `already_installed`.

Refused, installing nothing: no names; a name no catalog has (the message says where to look); while
slicing or exporting (`wait_for_slice` first) or while an arrange, orient or bed fill runs; over unsaved
preset changes, which the reload would drop (the message names each preset and its changed settings:
`save_preset` keeps them, `reset_preset` drops them) -- the wizard asks about them first; and while the
project carries presets of its own (a 3MF's embedded presets), which the reload would drop too (it resets
every preset collection): the message names them, and the way through is `save_project`, `new_project`,
`install_presets`, then `load_project` the file again, which brings them back. There is no
undo: it writes the data folder. Creating a new printer or filament preset from a template (the
sidebar's Create printer / Create filament) is not an MCP tool yet: `clone_preset`, `apply_config` and
`save_preset` make a printer of one installed.

---

### get_edited_presets
Every setting of the selected printer, print and filament presets, unsaved ones marked: 25-48 KB. For
a few settings, or which presets are selected, use `get_config_values` (under 1 KB).

**Parameters:** None

**Returns:** Current presets with `dirty_options` arrays showing modified settings. Every key of
three presets: 25-48 KB. For a few settings, or which presets are selected, use `get_config_values`.

---

### get_config_values
Which presets are selected, and the values of just the settings you name. A cheap read an agent
can repeat as it works.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `keys` | array of strings | No | Setting keys to read. Omit for the selected presets alone |
| `dirty_only` | boolean | No | Only settings whose value differs from the saved preset. With no `keys`: every unsaved change. Default `false` |

**Returns (no arguments):** the selected presets, about 400 bytes with four slots:
```json
{
  "status": "success",
  "presets": {
    "printer": {"name": "Flashforge Creator 5 Pro 0.4 nozzle", "dirty": false},
    "print": {"name": "0.20mm Standard @FF C5P", "dirty": true},
    "filaments": [
      {"slot": 1, "name": "Flashforge PLA @FF C5P", "dirty": false},
      {"slot": 2, "name": "Flashforge PETG Pro @FF C5P", "dirty": false}
    ]
  }
}
```

**Returns (`keys`):** each value grouped under where it lives, which is the `type` `apply_config`
takes for it. A filament setting has one value per slot.
```json
{
  "status": "success",
  "values": {
    "print": {"support_type": "tree(auto)", "support_threshold_angle": "30"},
    "filament": {"filament_type": ["PLA", "PETG"]},
    "project": {"filament_colour": "#FFFFFF;#1A1A1A"}
  },
  "dirty": {"print": {"support_type": {"saved": "normal(auto)"}}}
}
```

| Field | Meaning |
|-------|---------|
| `values` | `print`, `filament`, `printer` and `project` groups, present only when a key lives there. Values are the slicer's text, as `get_edited_presets` shows them and `apply_config` accepts them. Credentials (`printhost_apikey`, `printhost_password`, `flashforge_obico_token`) are never shown: a set one reads `"<redacted>"`, an empty one `""` |
| `dirty` | The keys whose value differs from the saved preset, with the saved value; a changed credential is `{changed: true, secret: true}`, with neither value. For a filament key: `slots`, the slots whose preset the Filament tab is editing, and their `saved` value. Omitted when nothing differs. With `dirty_only` and no `keys`, every unsaved change as `{key: {value, saved}}` (filament: `{slots, value, saved}`) |
| `not_judged` | `{keys, reason}` for the project settings asked for: they have no saved preset to compare with, so neither `dirty` nor its absence says anything about them. Listed with `dirty_only` too, rather than dropped |
| `not_in_presets` | Known keys that belong to no preset type nor the project (an object-only key such as `extruder`) |
| `unavailable` | `{group: {key: {hidden, disabled}}}` for the keys a settings tab hides or greys out, each a reason text or `null` (`"no reason given"` when recorded without text); left out for keys the tab shows. Read from the tab's option state registry, so it is empty headless |

A key's group comes from the preset type that defines it, so a filament setting is still recognised
when a slot's preset no longer exists (its value there is `null`). A key no preset type lists but a
preset carries all the same, such as `print_settings_id`, comes from the selected preset that carries
it.

A dozen keys cost well under 1 KB. An unknown key is an error naming it, in `unknown_keys`;
`get_valid_config_keys` lists the valid ones.

---

### select_preset
Switch to a different preset. To change individual settings, use `apply_config`.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `type` | string | Yes | "printer", "filament", or "print" |
| `name` | string | Yes | Preset name |
| `slot` | integer | No | With `type: filament`: the 1-based filament slot to set, like the sidebar combo |

**Behaviour change (2.5.0.6):** `type: filament` without `slot` is refused when the project has more
than one physical slot. It switched the Filament settings alone, and no slot printed with the preset
(the app changes a slot from the settings only while that slot's settings window is open). With one
physical slot it still switches slot 1.

**Returns (`type: printer`):** what the switch left in the filament slots, because upstream's
*Remember printer configuration* (on by default) replaces every slot's colour on a printer switch:
```json
{
  "status": "success",
  "printer": "C5P",
  "colors_source": "mixed",
  "filaments": [
    {"slot": 1, "preset": "Flashforge PETG Pro @FF C5P", "type": "PETG", "color": "#1A1A1A",
     "previous_color": "#D4AF37", "color_source": "remembered", "is_mixed": false},
    {"slot": 2, "preset": "Flashforge PLA Silk @FF C5P", "type": "PLA", "color": "#26A69A",
     "color_source": "default", "is_mixed": false}
  ]
}
```
Each slot's `color_source` is observed, by comparing the colours before and after the switch:
`unchanged`, `remembered` (the colour last saved for that printer), `default` (`#26A69A`, upstream's
fill for a slot nothing was saved for) or `other`. `colors_source` sums them up: `unchanged`, the
one source every changed slot shares, or `mixed`. `set_filament_color` and `select_preset {slot}`
save the colours for the selected printer, so a switch away and back returns them. The remembered filaments
apply only to a project that is unsaved and uses filament 1 alone (upstream #18093): a saved project, or one using
another filament, keeps its own filaments and colours across the switch. An unknown printer name is an error.

---

### apply_config
Change settings of the selected print, filament or printer preset, or of the project, several in one
call. The change stays unsaved in the preset until `save_preset`. To switch presets, use
`select_preset`; for one object only, `set_object_config`; for a slot's colour on the plate,
`set_filament_color`.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `settings` | array | Yes | Array of setting changes |
| `filament_slot` | integer | No | The filament slot (1-based) whose preset the `filament` settings change. Required with more than one physical slot |
| `include_sharing_slots` | boolean | No | With `filament_slot`: change its preset even when other slots use it too (default false) |

**Setting object format:**
```json
{"type": "print|filament|printer|project", "key": "setting_name", "value": "new_value"}
```
`project` writes the project config — that is where `filament_colour` and the flush volumes live.

**Examples:**
```json
// Change layer height
{"name": "apply_config", "arguments": {
  "settings": [{"type": "print", "key": "layer_height", "value": "0.2"}]
}}

// Multiple settings
{"name": "apply_config", "arguments": {
  "settings": [
    {"type": "print", "key": "layer_height", "value": "0.15"},
    {"type": "print", "key": "wall_loops", "value": "3"},
    {"type": "print", "key": "sparse_infill_density", "value": "20%"}
  ]
}}
```

**Returns:**
```json
{
  "status": "success",
  "applied_keys": ["layer_height"],
  "invalid_keys": [],
  "unknown_keys": [],
  "rejected_values": [],
  "duplicate_keys": [],
  "active_warnings": {"count": 0, "warnings": []}
}
```

**A slot's filament settings:** the Filament settings edit one filament preset at a time, and every slot
using that preset prints with the change. `filament_slot` points them at that slot's preset first, as the
slot's **Edit** in the sidebar does (without opening the settings), so the change goes where it is meant:

```json
{"name": "apply_config", "arguments": {
  "filament_slot": 3,
  "settings": [{"type": "filament", "key": "nozzle_temperature", "value": "235"}]
}}
```

The answer says where it went: `"filament": {"slot": 3, "preset": "Generic PETG", "slots": [3]}`, the
preset and every slot using it. Refused, changing nothing:
- `filament_slot` on a mixed slot (it has no preset of its own: `set_mixed_filament`), or out of range;
- a preset other slots share, unless `include_sharing_slots: true` -- the message names how to give the
  slot its own: `clone_preset {type: filament, source_name, new_name}`, then
  `select_preset {type: filament, name, slot}`;
- switching the Filament settings to another slot's preset while they hold unsaved changes, which the
  switch would discard: `save_preset` or `reset_preset` first;
- **behaviour change (2.5.0.6):** `filament` settings without `filament_slot` when the project has more
  than one physical slot. They went to whichever preset the Filament settings happened to show, which
  may have been no slot's at all. With one physical slot they go to slot 1, as before.

**Duplicates:** listing the same `type` + `key` twice in one call applies the **last** value (the
same as two separate calls would). Each such key is reported in `duplicate_keys` as
`{"type", "key", "occurrences", "applied_value"}` so a batch built programmatically cannot lose
half its writes silently. `set_object_config` reports the same array per object.

**Colours:** a colour-typed key (`filament_colour`, `extruder_colour`, ...) must be `#RRGGBB` or
`#RRGGBBAA`; an empty value means "no colour". Anything else (`B17C38`, `#GGGGGG`) is rejected into
`invalid_keys` with the previous value kept, instead of being stored and later decoded as black.

**The global bed type:** `curr_bed_type`, type `project`, is set as the sidebar's bed-type list sets it
(`Plater::priv::on_select_bed_type`): the list and the bed picture follow, the plates that follow the
global bed type lose their slice (a plate with its own keeps it; `set_plate_settings` sets a plate's),
and the printer remembers it, so it survives a restart and a switch to another printer and back. Before
v2.5.0.6 only the value was written, and a restart brought the old one back. **Behaviour change:** a
value the printer's list does not offer is rejected (`rejected_values`, with the offered ones), and so
is any change on a printer with one bed type -- neither Bambu Lab's nor `support_multi_bed_types` --
where the sidebar greys its list out; its own bed type is accepted as no change. `curr_bed_type` sent
with any other type is rejected: it is the project's.

**Lists:** a key that `get_valid_config_keys` reports as `strings` / `ints` / `bools` / `floats` takes
a JSON array, and the joined string form keeps working:

```json
{"type": "project", "key": "filament_colour", "value": ["#00FFFF", "#FF00FF", "#FFFF00", "#808080"]}
{"type": "project", "key": "filament_colour", "value": "#00FFFF;#FF00FF;#FFFF00;#808080"}
```

Both apply the same four colours. The separator differs per type inside the slicer (`;` for string
lists, `,` for numeric and boolean lists), which is exactly why passing an array is the safer form.

**Why a key failed:** `invalid_keys` is the union of two different problems and stays that way, but
each has its own field now:

| Field | Meaning |
|---|---|
| `unknown_keys` | No such config key. Check `get_valid_config_keys`. |
| `rejected_values` | The key exists; this value was not accepted. Each entry is `{"key", "reason", "expected"}`, where `expected` names the shape that would have worked. |
| `unavailable` | Settings just written that a settings tab hides or greys out: `[{key, hidden, disabled}]`, each a reason or `null`, read after the tabs updated. Left out when none |

Four more refusals land in `rejected_values`:

- **A filament slot the project cannot take there.** A setting that names a slot by its number
  (`support_filament`, `support_interface_filament`, `wipe_tower_filament`, the per-feature
  `*_filament_id` keys) takes 0 (the default) or a slot the project has; support and the wipe tower take
  a physical slot only, as the Print settings' lists offer them (a mixed slot would reach the slicer
  unresolved). `set_object_config` and `set_object_layer_range` refuse the same, and `extruder` there too.
  Before v2.5.0.6 the objects and ranges stored any number, and `apply_config` reported a mixed support
  filament applied while the Print settings put the default back.
- **An excluded bed area whose edges cross.** `bed_exclude_area` with more than one point must make one simple
  polygon (`is_valid_bed_exclude_area`), as the printer settings' field insists; `expected` is
  `points x1xy1,x2xy2,... forming a simple polygon`.
- **A value the settings' own rules changed right after it was written** (the rules the Print, Filament
  and Printer settings apply as a user edits them, such as a support style the support type does not
  have): the entry's `reason` says what the value is now, and the key is not in `applied_keys`.
- **A plugin manifest.** `plugins` (the process preset's), `printer_plugins` and `printer_asset_plugins`
  (the printer preset's) list, by capability, which plugins a preset needs; the app rewrites them as
  plugins are enabled and disabled. Whatever value a call sends, the key is refused with
  `a plugin manifest the app keeps itself` and the preset keeps its manifest.

```json
{
  "status": "partial",
  "applied_keys": [],
  "invalid_keys": ["layer_height"],
  "unknown_keys": [],
  "rejected_values": [
    {"key": "layer_height", "reason": "an array was given for a key that is not a list",
     "expected": "a number"}
  ]
}
```

---

### clone_preset
Clone an existing preset with a new name. Creates a user preset from any source (including system presets).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `type` | string | Yes | Preset type: "printer", "filament", or "print" |
| `source_name` | string | Yes | Name of the preset to clone |
| `new_name` | string | Yes | Name for the new cloned preset |

**Example:**
```json
{"name": "clone_preset", "arguments": {
  "type": "print",
  "source_name": "0.20mm Standard @BBL X1C",
  "new_name": "My Custom 0.20mm"
}}
```

**Returns:**
```json
{
  "status": "success",
  "message": "Preset cloned successfully",
  "new_preset": "My Custom 0.20mm"
}
```

---

### save_preset
Save current dirty changes to a preset. If name is provided, saves as a new preset. Otherwise saves to the current preset (fails for system presets).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `type` | string | Yes | Preset type: "printer", "filament", or "print" |
| `name` | string | No | Save as new preset with this name. Omit to save current. |

**Examples:**
```json
// Save changes to current preset
{"name": "save_preset", "arguments": {
  "type": "print"
}}

// Save as new preset
{"name": "save_preset", "arguments": {
  "type": "print",
  "name": "My New Preset"
}}
```

**Returns:**
```json
{
  "status": "success",
  "message": "Preset saved successfully",
  "saved_preset": "My New Preset"
}
```
`saved_preset` is the name it was saved as, also when `name` is omitted. For `type: filament`, `slots`
lists the filament slots now using it.

It saves as the settings tab's Save button does (`Tab::save_preset`, with the name given instead of its
name dialog). So a filament preset saved under a new name takes over every slot that used the old one,
and one saved from a system preset is made compatible with the selected printer only, as in the GUI.
Before 2.5.0.6 only the file was written: the slots stayed on the old preset, which no longer carried the
change, and the new filament preset was compatible with every printer.

**Note:** Cannot overwrite system presets: give a `name`. A preset for one slot alone: `clone_preset`,
then `select_preset {type: filament, slot}`.

---

### delete_preset
Delete a user-created preset. Cannot delete system/default presets or presets with dependents.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `type` | string | Yes | Preset type: "printer", "filament", or "print" |
| `name` | string | Yes | Name of the preset to delete |

**Example:**
```json
{"name": "delete_preset", "arguments": {
  "type": "print",
  "name": "My Custom Preset"
}}
```

**Returns:**
```json
{
  "status": "success",
  "message": "Preset 'My Custom Preset' deleted successfully"
}
```

**Safety:** System presets and presets with child dependents cannot be deleted.

---

### reset_preset
Discard all unsaved changes to the current preset and revert to the last saved state.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `type` | string | Yes | Preset type: "printer", "filament", or "print" |

**Example:**
```json
{"name": "reset_preset", "arguments": {
  "type": "print"
}}
```

**Returns:**
```json
{
  "status": "success",
  "message": "Preset changes discarded for print"
}
```

**Use case:** Undo experimental changes made via `apply_config` without saving them.

---

### get_valid_config_keys
List the setting keys of a category, to find the key for a setting (`support_type`,
`sparse_infill_density`, ...).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `category` | string | No | "per_object" (the default), "print", "filament", "printer", "toolchanger", "project", or "all". Any other value is refused, listing these: it used to return no keys |
| `include_descriptions` | boolean | No | Add each key's description |

---

### get_preferences
Read the app's preferences as the Preferences dialog shows them (print, filament and printer settings are
`get_config_values`'). Built on upstream's table of them (`Ops::preferences()`), which the dialog builds its rows from.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `keys` | array | No | Preference keys, e.g. `["ui_color_set", "use_12h_time_format"]` |
| `tab` | string | No | `general`, `files`, `behaviour`, `control`, `graphics`, `online` or `developer` |

**Returns:** `items`, each `{key, tab, section, label, kind, value}`, with a choice's `choices` (`{value, label}`), a
number's `min` and `max`, `stored: false` where nothing is stored (the value is the one the dialog shows),
`restart_needed: true` for one read at the next start, and `refused` (the reason) for one `set_preferences` does not
write; `total`; `unknown_keys` for named keys that are no preference and not stored. Among them: `ui_color_set`
(`default`, `deutan`, `protan`, `tritan`: the colour-blind friendly sets of the preview's scales and the painting,
measure and cut tools), `use_12h_time_format`, `preview_dim_previous_layers` and
`preview_dim_previous_layers_brightness`.

---

### set_preferences
Change preferences as their controls in the Preferences dialog do (`Ops::set_preferences`): every key and value is
checked first, so a refused call changes nothing; then they are written together, the app configuration saved, and
each one's effect run (the preview redrawn in the new colours, the theme, the sidebar's lists, ...). Not an undo step.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `values` | object | Yes | `{key: value}`: a checkbox as true or false, a choice as one of its values, a number within its range |

**Returns:** `changed`, `[{key, before, after}]` (typed as `get_preferences` gives them; `stored_before: false` where
`before` was the dialog's fallback; `restart_needed: true` where it applies at the next start, with a `note`), and
`unchanged`, the keys already at the value given. **Refused** with `code` and the message: `not_a_preference` (with
`similar` keys and a `get_preferences` next step), `preference_refused` (the language, the login region, the network
plug-in, file associations, upstream's MCP server switch and port: their controls restart the app, sign out or reach
outside it), `no_such_choice` (with `choices`), `out_of_range` (with `range`), `not_a_boolean`, `not_a_number`,
`not_a_whole_number`, `not_a_text`, `not_a_folder`.

---

## Per-Object Config Tools

### get_object_info
One object's position, rotation, scale, bounding box, placement, and every volume (part, modifier,
negative volume, support blocker) with its type and filament. It does not check the mesh:
`get_mesh_health` reports holes and open edges, `get_object_components` loose parts and stray shells.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |

**Texture fields:** the object has `texture_layers`, `needs_bake` and `model_uv` as `get_scene_info`
describes them, and each volume row (here, and in the part tools' `volumes`) has `model_uv` (the part has
a UV channel), `texture_layers` (its layer count when it owns the stack, else `0`) and
`texture_paint_layers` (the slots whose mask holds readable paint -- not a stale or all-unpainted mask --, `[]` for none).

**Painted modifiers:** a painted modifier's volume row (`type: "painted_modifier"`, here and in the part
tools' `volumes`) adds `host_volume_id` (the part it is painted on; null when that part is no longer a
part, so it prints nothing), `depth_mm`, `painted` (whether any of it is painted) and `settings` (the keys
it sets). Here it also has `painted_facets` and `coverage_percent` of its host's surface (the part tools
leave them out: they read the paint).

**Placement fields:** alongside `position`, `bounding_box`, `rotation_degrees` and `scale`, the
response carries the same placement fields the transform tools return:

| Field | Meaning |
|-------|---------|
| `instance_placement` | One entry per instance: `instance_id`, `plate_index` (the plate it is on, or `null`), `on_bed` (whether its own box is inside **that** plate's printable area) and `position` (that box's centre) |
| `plate_index` | The plate instance 0 is on, or `null` if it is on none |
| `plate_indices` | Every plate one of the object's instances is on, ascending |
| `on_bed` | Whether every instance is inside the plate it is on |
| `placement_warning` | Present only when `on_bed` is false: which instance is off its plate or on none |

`position` and `bounding_box` stay the object's: for an object with copies on two plates they span
both, and `instance_placement` says where each copy is. Before v2.5.0.6 `on_bed` measured that box
against instance 0's plate, so such an object read `on_bed: false`.

Before v2.3.2 `on_bed` here was measured against whichever plate happened to be *selected*, and
`plate_index` was not reported at all. Plates do not share a coordinate range, so an object sitting
correctly on plate 4 read as off the bed whenever another plate was selected.

`on_bed` still only means "inside the plate in XY, and not sunk below Z". It does not check for
collisions with other objects or the prime tower, and a part floating above the bed passes it.

**Which box.** `position` (the box's centre), `bounding_box`, `on_bed` and, in `get_scene_info`,
the object's `printed_footprint` and `occupancy` footprint and height are all the object's exact
box: every vertex of every instance, transformed. In `get_scene_info` each plate's entry for an
object covers only the instances that plate holds, listed in `instances_on_plate` (on the entry and
on its `occupancy` item), and its `rotation_degrees` and `scale` are the first of those copies';
`instance_count` stays the object's total, and `get_object_info` stays object-wide (instance 0). Before v2.5.0.6 an object with a
copy on another plate was reported under each plate with the box spanning both, so its footprint on
plate 0 could be 347 mm wide. `move_object`'s `position` and
`transform_objects`' `position` are read and written in the same box. Before v2.5.0.6 they used the
mesh's own box turned with the object, whose corners stand off a rotated part: a T-shaped part
tilted 30 degrees and resting on the bed read `min.z` -4 mm, with a footprint several millimetres
too wide labelled `footprint_is_exact: true`. The exact box is cached on the object, so only the
first call after a change walks the mesh, and that walk costs the same as the old box's did.

**Filament fields:** `filament` is the object's own slot. `filaments_used` is every slot the object
actually prints with — volumes, painted facets and layer ranges — and `volumes` lists every volume
of the object, not just the printable parts `get_object_components` shows:

```json
"filament": 3,
"filaments_used": [1, 3],
"volumes": [
  {"volume_id": 0, "name": "Base",          "type": "part",     "own_filament": null, "effective_filament": 3,
   "bounding_box": {"min": {"x": 118, "y": 118, "z": 0}, "max": {"x": 138, "y": 138, "z": 20}}, "position": {"x": 128, "y": 128, "z": 10}},
  {"volume_id": 1, "name": "Base Modifier", "type": "modifier", "own_filament": 1,    "effective_filament": 1,
   "bounding_box": {"min": {"x": 123, "y": 123, "z": 5}, "max": {"x": 133, "y": 133, "z": 15}}, "position": {"x": 128, "y": 128, "z": 10}}
]
```

Each volume's `bounding_box` and `position` (its centre) are plate millimetres on instance 0: where the
volume is, which `move_object` and friends with `volume_id` read and write.

`type` is one of `part`, `modifier`, `negative_volume`, `support_blocker`, `support_enforcer`.
`own_filament` is `null` when the volume inherits the object's slot; `effective_filament` is what
prints. A volume's own slot beats the object's, so when `filaments_used` has more than one entry
this is where to look for the volume responsible — and `volume_id` here is the index
`set_object_filament` takes.

---

### get_object_config
Get per-object configuration overrides, or with `volume_id` those of one volume (the answer adds its
`volume_id`, `volume_name` and `volume_type`).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `volume_id` | integer | No | That volume's overrides instead of the object's |

---

### set_object_config
Override settings for one object only (supports, infill, walls, layer height, ...), leaving the
presets and the other objects alone.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `volume_id` | integer | No | Set these on this part or modifier instead of the object (also on each `configs[]` entry) |
| `settings` | array | Yes | Array of `{key, value}` pairs |

**Example:**
```json
{"name": "set_object_config", "arguments": {
  "object_id": 0,
  "settings": [
    {"key": "sparse_infill_density", "value": "30%"},
    {"key": "enable_support", "value": "1"}
  ]
}}
```

**Which keys.** An object takes the settings its tab in the app offers: object and region settings
(layer height, supports, walls, infill, ...) and its filament (`extruder`). A part or modifier
(`volume_id`) takes region settings only (walls, infill, speeds, ...), as its tab in the app does, and a
modifier changes only the settings it is given, inside it. Any other key -- a printer, filament or
whole-print setting, which the slicer never reads per object -- is refused into `rejected_values`
with the reason and where it belongs (`apply_config`), as is an object-only key such as
`layer_height` on a part ("omit volume_id") and `extruder` on a part (`set_object_filament` with
`volume_id`). A negative volume, support blocker or enforcer takes no settings: the slicer reads them
from parts and modifiers only. Before v2.5.0.6 any key was stored on the object, and one never read
there was reported applied. The object list's settings row follows each change.

**Lists and failures:** identical to `apply_config` — a list-typed key takes a JSON array or the
joined string, `unknown_keys` holds keys that do not exist, and `rejected_values` holds
`{"key", "reason", "expected"}` for values this key would not take. `invalid_keys` remains the union
of both, per object. `settings` that is not a list of `{key, value}` -- an object such as
`{"wall_loops": 3}`, or an item without a `key` or `value` -- is refused with an error saying what is
wrong (the same check `apply_config`, whose items also need a `type`, and `set_object_layer_range`
make).

---

### reset_object_config
Clear per-object configuration overrides.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `keys` | array | No | Specific keys to reset. Omitted: every override but the object's filament (`extruder`), which stays, as the GUI's reset leaves it. `reset_count` is how many were cleared; a reset that clears nothing takes no undo snapshot |
| `volume_id` | integer | No | Reset this volume's overrides instead of the object's; its filament stays too |

An empty `keys`, or one that is not a list of setting names, is refused: both used to reset every
override. Leave `keys` out to reset them all.

---

## Layer Range Tools

### get_object_layer_ranges
Get layer-specific settings for an object. Range Z is measured from the object's own base, not from
the bed, so it equals plate Z only while the object sits on the bed.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |

---

### set_object_layer_range
Set settings for a specific Z height range. `z_min`/`z_max` are measured from the object's own base,
not from the bed, so they equal plate Z only while the object sits on the bed — moving the object up
does not move its ranges.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `z_min` | number | Yes | Range start (mm above the object's own base) |
| `z_max` | number | Yes | Range end (mm above the object's own base) |
| `settings` | array | Yes | Array of `{key, value}` pairs |

**Example:**
```json
{"name": "set_object_layer_range", "arguments": {
  "object_id": 0,
  "z_min": 10,
  "z_max": 20,
  "settings": [{"key": "layer_height", "value": "0.1"}]
}}
```

**Returns:**
```json
{
  "status": "success",
  "object_id": 0,
  "range": [10, 20],
  "applied_count": 1,
  "applied_keys": ["layer_height"],
  "invalid_keys": [],
  "unknown_keys": [],
  "rejected_values": []
}
```

A range with `range_spiral_mode` on prints as a spiral vase band (unless the whole print's `spiral_mode`
is on, which wins). As the range's settings page does, the call then sets what such a band needs --
`wall_loops` 1, `top_shell_layers` 0, `bottom_shell_layers` 0, `sparse_infill_density` 0%,
`alternate_extra_wall` off -- whatever the call gave for them, and lists them in
`spiral_settings_applied` (`[{key, value}]`). The `range_spiral_*` settings are taken by a range only:
`set_object_config` refuses them, as the object list offers them on a height range alone.

**Lists and failures:** the same shape as `apply_config` and `set_object_config`, with two
differences — a layer range reports no `duplicate_keys`, and a call where nothing applied returns
`status: "error"` — otherwise a list-typed key takes
a JSON array or the joined string, `unknown_keys` holds keys that do not exist, `rejected_values`
holds `{"key", "reason", "expected"}` for values this key would not take, and `invalid_keys` is the
union. `applied_count` counts only what was written, so `status` is `partial` when some keys applied
and `error` when none did, or when `settings` is empty (`message` says so). A call where nothing applied leaves the object's ranges as they were.

**Every range has a `layer_height` and an `extruder`**, as the GUI's object list gives a new range
them: the object's own layer height (its override, else the selected process preset's, within what
the nozzle of the extruder that prints the range prints -- the range's own extruder, else the
object's) and extruder `0` (the object's), unless `settings` gives them. The range as stored must
print on that nozzle: an `extruder` whose nozzle cannot print the range's layer height is rejected
too, in `rejected_values`, and the range keeps its extruder. A range without a
layer height crashed the next slice, and a range a loaded file carries without one is completed the
same way when its objects enter the scene. A
`layer_height` the printer cannot print -- 0 or less, or outside its `min_layer_height` ..
`max_layer_height` for the nozzle of the filament that prints the range (its own, else the object's; each tool's own on a toolchanger; three quarters of the nozzle when the maximum is 0) -- is
rejected in `rejected_values`, as the object list's range editor refuses it.

---

### delete_object_layer_range
Remove a layer range configuration. Range Z is measured from the object's own base, not from the bed.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index |
| `z_min` | number | No | Start of the range to delete, with `z_max` |
| `z_max` | number | No | End of the range to delete, with `z_min` |

Pass both bounds to delete that one range, or neither to delete **every** range of the object.
One without the other is refused, naming the missing bound: it used to delete every range. The
response's `deleted_count` says how many went; `0`, and no undo step, when the range was not
there.

---

## Slicing Tools

### slice_all
Slice every plate in the project, one after another, exactly as the GUI's **Slice All** button does.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `all_plates` | boolean | No | `true` (default) slices every plate; `false` slices only the currently selected plate |

**Returns:**
```json
{
  "status": "slicing_started",
  "scope": "all_plates",
  "plates_to_slice": 4,
  "selected_plate_at_call": 0,
  "note": "Slicing all 4 plates. The plate selection walks to the last plate while it runs; get_slicing_status restores plate 0 when the run ends.",
  "active_warnings": {"count": 0, "warnings": []},
  "next_steps": [{"tool": "wait_for_slice", "why": "the slice runs in the background: wait_for_slice returns once it is over, with each plate's result"}]
}
```

**`status`** says what actually happened:

| `status` | Meaning |
|----------|---------|
| `slicing_started` | A slice is running (for every plate: the run is under way) |
| `not_started` | Nothing new is slicing. `reason` and `message` say why and what to do |

| `reason` | Meaning |
|----------|---------|
| `busy_slicing` | The pipeline is busy (`get_slicing_status`'s `busy`): a slice or Slice All run, a G-code export, an upload, or the last slice still stopping. `message` says which, e.g. "Slice All is slicing plate_index 2 of 5 plate(s)" or "a G-code export is running". Nothing was started: call `wait_for_slice`, which waits the same state out, then `slice_all` again. Started then, a slice would be stopped by the previous one's completion |
| `already_sliced` | Every plate asked for already has a valid result: nothing to do, and `wait_for_slice` reports `done` |
| `busy_job` | An arrange, orient or bed fill holds the app: poll `get_slicing_status` until `ui_job` is null, then call `slice_all` again |
| `nothing_to_slice` | No printable object fully on the plates asked for: an object marked unprintable, or partly outside its plate, does not count (`get_object_info`'s `on_bed` and `placement_warning` say which), and neither does one taller than the printable height, which the app leaves out of the slice (`active_warnings`: "laid over the boundary of plate or exceeds the height limit"). A refusal the app gives words for comes first: with a `printable_height` of 0, which the build volume takes for no limit, the object stays in the slice and the app's validation refuses it, reported as `invalid` with its words ("The object ... exceeds the maximum build volume height.") |
| `invalid` | The app refuses a plate it was asked for as it stands, the way the GUI greys its Slice button, ahead of `nothing_to_slice`; `message` says which check, the first that applies: its validation (the plate's validation result, not a guess from `active_warnings`; `message` gives the app's words, e.g. "Prime Tower is partially outside the printable area"), plugins slicing needs but that are missing, a mixed filament that lost a component, a plate not ready to slice (an object partly off the plate or over its height, or a filament that cannot print where it is), or the plate's last slice having failed, which the app does not retry until something on the plate changes. A setting fixed just before the call counts: the app takes in a settings change 0.5 s after it, and `slice_all` applies one still waiting first (so do `get_slicing_status`, `get_print_estimate` and `export_gcode`), so it is not refused on the failure the fix removed |
| `no_printer` | The selected printer is the app's built-in default, whose settings match no real printer: no printer is installed yet (a new data folder, where an agent's launch shows no setup wizard), or one is installed and not selected. Checked before the plate, whose validation would otherwise fail on the default's settings ("Add G92 E0 to layer_gcode"). `message` says what to do, and `next_steps` names the call: `get_presets` of the printers that can be installed, or `select_preset` of the one installed |
| `unknown` | No signal explains it; `active_warnings` may |

**Note:** Async operation. Call `wait_for_slice`, which returns once the run is over; `next_steps`
names it (for `slicing_started` and `busy_slicing`), `get_slicing_status` for `busy_job`, and
`get_print_estimate` with a sliced plate's `plate_index` for `already_sliced`. `get_slicing_status` reads the state at any moment.

**Plate selection.** Slicing every plate is driven by the slicer's own per-plate chaining, which
selects each plate in turn, so the selection moves while the run is in progress. The first
`get_slicing_status` poll after the run ends selects the plate that was current when `slice_all`
was called again and reports it as `restored_selected_plate`. This matters because
`export_gcode` and `get_preview_base64` all answer about the *selected* plate.
`get_print_estimate` takes an optional `plate_index` and answers about the selected plate only when
that is omitted.

**A plate already sliced** (its slice finished, and nothing changed it since, even if a preset was
selected again) is counted as sliced without slicing it again. A plate is only ever counted as sliced
if, when its slice (or skip) is taken in, its current slice is finished and it passes validation: an
edit, an undo or an arrange in between leaves it not sliced.

**`slice_all` during a Slice All run starts nothing** (`not_started`, `busy_slicing`, naming the
plate the run is on), whatever `all_plates` says: slicing one plate would end the run half done.

**Deleting a plate during the run** cancels it: the run walks the plates by position, which the
deletion shifts. `delete_plate` says so (`slice_cancelled: true`, "the plate list changed during Slice
All; the run was cancelled, call slice_all again"), and so do `undo` and `redo`, which rebuild the
plate list; a slice that had already finished is not reported as cancelled. A plate the run cannot
start because the app is busy with another job (an arrange, say) ends the run with that plate not
sliced, rather than counting it as sliced: `get_slicing_status` says `slice_run.ended_early`. Plates sliced before keep their results. The plate
restored when the run ends is the one that was selected at the call, wherever it now stands, or none
if it was the deleted one.

Until v2.3.2, `slice_all` sliced only the current plate despite its name: a four-plate project was
left with three unsliced plates and no error.

---

### cancel_slice
Cancel the slice in progress, as the Cancel on the app's slicing notification does. A Slice All run
ends there too -- also between two plates, where the app's Cancel used to do nothing and the run went
on -- and the plates it sliced before keep their results. No undo step: slicing is not an edit.

**Parameters:** None

**Returns:**
```json
{
  "status": "success",
  "cancelled": true,
  "run": "slice_all",
  "plate_index": 1,
  "slice_run": {"ended_early": false, "cancelled_at_plate": 1, "cancelled_by": "cancel_slice", "scope": "all_plates",
                "plates": [0, 1, 2], "skipped": [], "outcome": "cancelled",
                "message": "Slice All was cancelled by cancel_slice at plate_index 1; plate_index 1, 2 has no slice result: call slice_all to slice it"},
  "restored_selected_plate": 0,
  "active_warnings": {"count": 0, "warnings": []}
}
```

| Case | Answer |
|------|--------|
| A slice or a Slice All run in progress | `cancelled: true`, `run` (`slice` or `slice_all`) and the `plate_index` it was on. The answer comes once the app has taken in the cancel: `slice_run` is `get_slicing_status`'s (outcome `cancelled`), and `restored_selected_plate` when a Slice All run's plate selection was put back, as `get_slicing_status` does after a run. If the cancelled slice is still stopping, `next_steps` names `wait_for_slice`, which ends on outcome `cancelled` too |
| Nothing slicing, or the last slice already ended (its completion being taken in) | `cancelled: false`, with a `message` saying which |
| A Slice All run ended between plates that were all sliced already | `cancelled: true`, but `slice_run.outcome` is `done`: the cancel left no plate without its result |
| An export or an upload in progress | `status: "error"`: it is not a slice. `wait_for_slice` waits for it |

A cancel stops the slicing thread first, as the app's Cancel does: organic tree supports check for a
cancel only between phases, so on the unoptimized dev build that wait can take a while.

---

### export_gcode
Export sliced G-code: a plain `.gcode` of the selected plate, or the plate sliced file (`.gcode.3mf`)
of the selected plate or of every plate.

A `.gcode` is written in the background, as the GUI's Export G-code writes it, and the call waits for it
(on the call's own thread, within the wait cap the bridge sends from `ORCAMCP_TIMEOUT`, as `arrange_objects`
waits for its job; a quit releases it):

| `status` | Meaning |
|----------|---------|
| `success` | The file is written: `output_path`, `bytes` (its size), `format: "gcode"`, `waited_s` |
| `export_started` | Still being written past how long the call waits (`finished: false`, `waited_s`): not a failure. It is complete once `wait_for_slice` returns (`get_slicing_status`'s `busy` is false again, `busy_reason` was `exporting`), and `get_slicing_status`'s `last_export` (in `wait_for_slice`'s `slicing_status`) says whether it was written or failed; `next_steps` names `wait_for_slice`. A failure after the call stopped waiting also shows the app's error dialog, as for the GUI's own exports. Also with `finished: false` and a `message` when the app began quitting during the wait |
| `error` | Nothing was written; `message` says why (below) |

```json
{"status": "success", "output_path": "/tmp/out/box.gcode", "format": "gcode", "bytes": 162448, "waited_s": 0.6,
 "active_warnings": {"count": 0, "warnings": []}}
```

Until v2.5.0.6 the call answered `export_started` as soon as the export was scheduled, and an agent that read
the file then read it half written. An export that started and then failed is an `error` with the app's
words ("The G-code export failed: Copying of the temporary G-code to the output G-code failed. ..."), one
cancelled or taken off before it was written (a new project, a project opened) says so.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `output_path` | string | Yes | Where to write: a `.gcode` file, or a `.gcode.3mf` for the plate sliced file (a file dialog cannot open under MCP) |
| `all_plates` | boolean | No | With a `.gcode.3mf`: every plate with a printable object, each sliced, in one file (default false: the selected plate). A `.gcode` holds one plate, so `all_plates` with one is refused |

A path ending in `.3mf` but not `.gcode.3mf` is refused: a project is `export_3mf`'s.

An export that did not start is `status: "error"` with the reason as `message`: the scene has no objects, "Another export job is
running." while the previous export is still writing (call it again once `busy` in
`get_slicing_status` is false), or "the plate failed validation: ..." with the app's words for the
plate being exported (the selected one, never another plate's) -- the app's export refuses such a
plate without a word, and nothing was ever written. The plate must be sliced: without a slice result
its G-code has not been checked ("... has not been checked: slice_all, then wait_for_slice, first").
A plate whose slice failed its G-code check is refused as the GUI's Export button is off, with the
problems in words ("The export did not start: plate_index 0 failed the app's check of its sliced
G-code, ...: a toolpath is above the printer's printable height. ..."); `get_slicing_status`'s
`plates[].gcode_check` lists them. An error dialog the app raised is added as `error_messages`.

**The plate sliced file (`.gcode.3mf`)** is what File > Export > Export plate sliced file (Ctrl+G) and
Export all plate sliced file write: the G-code inside a 3MF, with the plates' thumbnails, which
printers and the app (`load_model` onto an empty scene) open as a sliced project. It is written at
once, through the app's own export, whose file dialog the path answers:

```json
{"status": "success", "output_path": "/tmp/out/box.gcode.3mf", "format": "gcode.3mf", "plates": [0, 2], "bytes": 81234,
 "active_warnings": {"count": 0, "warnings": []}}
```

`plates` are the plates whose G-code the file holds. Refused before anything is written, as the GUI's
items are off: the selected plate (or, with `all_plates`, any plate with a printable object on it --
empty plates and plates of unprintable objects do not count, and at least one must be there) without
a slice result ("slice_all, then wait_for_slice, first"), or whose G-code check failed; the scene
empty; another export running; slicing in progress. The project keeps its name: this is an export,
not a save. A write that fails is an error with the app's words ("Export failed ..."); until
v2.5.0.6 the app reported it exported anyway (probe AZ).

---

### get_print_estimate
Get print time and material estimates for one plate. Requires a valid slice result for that plate
(`get_slicing_status` reporting `state: "done"`).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `plate_index` | integer | No | Which plate to report, 0-based. Omitted = the currently selected plate. Reading another plate does not change the selection. |

An out-of-range `plate_index` is an error naming the valid range, never a silent fall back to the
selection. `plate_index` in the response is always the plate actually read, so it can be compared
against what was asked for.

**Returns:**
```json
{
  "status": "success",
  "state": "done",
  "plate_index": 0,
  "estimated_time": "38m 26s",
  "estimated_time_seconds": 2306.4,
  "estimated_time_silent": null,
  "printed_layers": 92,
  "object_layers": 92,
  "support_layers": 61,
  "layer_count": 92,
  "filament": {
    "total_length_mm": 4553.2,
    "total_volume_mm3": 10795.3,
    "total_weight_grams": 13.71,
    "total_cost": 0.34,
    "per_filament": [
      {"filament": 1, "volume_mm3": 10795.3, "length_mm": 4553.2, "weight_grams": 13.71, "cost": 0.34}
    ]
  },
  "filament_changes": 0,
  "extruder_changes": 128,
  "time_by_feature": {
    "outer_wall": 402.1, "inner_wall": 511.8, "overhang_wall": 12.4, "gap_fill": 20.3,
    "infill": 716.0, "ironing": 0.0, "support": 188.2, "support_interface": 41.7, "brim": 18.9, "skirt": 0.0,
    "prime_tower": 96.5, "travel": 204.6, "tool_changes": 71.3, "other": 22.4, "unattributed": 0.2
  },
  "active_warnings": {"count": 0, "warnings": []}
}
```

The numbers are read from the plate's own slice result, so they match the G-code's
`; estimated printing time (normal mode)` and `; total filament used [g]` comments. `filament`
entries are `null`, never `0`, when the slicer did not record the property they need (a filament
with no configured density has an unknown weight). `filament` is 1-based, as in every other
filament tool.

**Layers.** `printed_layers` is the G-code's own layer count (`; total layers count`, the
`total_layer_count` placeholder): the layers the G-code actually changes to. A height whose tool
ordering prints nothing -- a cone tip too thin for a wall -- has no layer change in the file, so
the file counts it neither and `printed_layers` can be below `object_layers`. `object_layers` and
`support_layers` count the distinct print heights of each kind on its own (heights closer than
0.0001 mm counted once), so with support synchronised to the object's layers and no height skipped
`printed_layers` equals `object_layers`, not their sum. When printing by object, each object's
heights count once per instance, as the G-code counts them. The three are `null` for a plate with
no sliced objects.

`layer_count` is deprecated in favour of `printed_layers`. It is still an integer, and it now counts
printed layers too (`0` when there are none to count). This is a correction: before v2.5.0.6 it was
the tallest object's layer count *plus* its support layer count, so a 70 mm part at 0.2 mm with
support read 649 layers instead of 350.

**Time by feature.** `time_by_feature` splits `estimated_time_seconds` (normal mode) into seconds
per feature, to a tenth: the same per-move times the preview legend sums by line type.

| Key | Time spent on |
|-----|---------------|
| `outer_wall`, `inner_wall`, `overhang_wall`, `gap_fill` | The walls; together, the layer plan's `perimeters` |
| `infill` | Sparse and internal solid infill, top and bottom surfaces, bridges |
| `ironing` | Ironing; the layer plan's `infill` draws it. Apart because it can be most of a layer's time on little of its G-code (an hour on one layer of a 5 h print, 2026-10-22) |
| `support`, `support_interface` | Support (with its transition layers), and its interface |
| `brim`, `skirt`, `prime_tower` | Those extrusions |
| `travel` | Moves without extrusion |
| `tool_changes` | What the `filament_changes` / `extruder_changes` below cost: load, unload and tool-change time |
| `other` | Retracts, wipes, seams, pauses, custom G-code and custom extrusions |
| `unattributed` | The total less every move's time: what the processor adds to its total without a move (a trailing filament change), and rounding |

Every key is always present (`0` when unused), and the parts add up to the total. **To explain why
two slices differ**, read `time_by_feature` after each and subtract key by key: the keys whose
seconds changed account for the difference. A dwell (G4) or wait in custom G-code is counted with the
move after it, as the preview's legend counts it.

**Tool changes are two counters, not one.** They are the same pair the G-code preview's legend
shows, and they mean different things:

| Field | GUI label | Counts |
|-------|-----------|--------|
| `extruder_changes` | Tool changes | The printer switched to a different physical extruder / tool head |
| `filament_changes` | Filament change times | A nozzle was loaded with a *different* filament |

On a toolchanger whose heads each keep their own filament, `filament_changes` is legitimately `0`
while every tool change is counted in `extruder_changes`. On a single-nozzle AMS/MMU printer it is
the other way round. Before v2.3.2 this tool reported `filament_changes` under the name
`total_toolchanges`, which is why a four-head toolchanger interleaving ABS with a PETG support
interface was told it made no tool changes at all; the `total_toolchanges` key is gone.

**Other statuses:**

| Status | State | Meaning |
|--------|-------|---------|
| `in_progress` | `slicing` | The background slicer is still running |
| `error` | `idle` | The current plate has no valid slice result - run `slice_all` first |

---

### add_layer_gcode
Put a pause, a filament change, custom G-code or the printer's template G-code at the start of a
sliced layer, as the Preview's layer slider's menu does (right-click a layer: Add Pause, Change
Filament, Add Custom G-code, Add Custom Template).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `type` | string | Yes | `pause`, `filament_change`, `custom` or `template` |
| `layer` | integer | One of these two | The layer, as the slider numbers them (1 is the first) |
| `z` | number | | Or its height in mm: the printed layer nearest to it |
| `plate_index` | integer | No | The plate (default: the current one), made current first, as the slider edits the plate the Preview shows. It must have been sliced as the settings are now |
| `filament` | integer | With `filament_change` | The filament slot to change to (1-based) |
| `gcode` | string | With `custom` | The G-code, 1 to 1023 characters (the slider's window holds 1023) |

**Returns:**
```json
{"status": "success", "changed": true, "plate_index": 0,
 "added": {"layer": 42, "z_mm": 8.4, "type": "pause"},
 "layer_gcodes": [{"layer": 42, "z_mm": 8.4, "type": "pause"}],
 "slice_result_valid": false,
 "undo": "not an undo step, as the Preview's layer slider's edits are not: delete_layer_gcode (or add_layer_gcode) changes it back",
 "active_warnings": {"count": 0, "warnings": []},
 "next_steps": [{"tool": "slice_all", "why": "plate 0's layer G-code changed, so it lost its slice: ..."}]}
```

The slider's rules hold, and a call they rule out is refused before anything changes:

- Nothing at a layer while the plate prints by object (`set_plate_settings` `print_sequence: "by layer"` first).
- A filament change only where the slicer takes one: on a project of several filaments, on a plate whose
  objects print with one of them as the slicer counts them (a part, a painting, a feature's filament such
  as its walls' or infill's make several; a mixed slot counts once), and to a slot the project has. Spiral
  vase mode is not a reason (upstream #17054): a vase plate's change prints, on a flat change layer.
- The template only when the printer has template G-code (`template_custom_gcode`).
- On a layer that already has G-code: custom G-code's text and a filament change's filament are
  edited in place, and `replaced` says what was there; any other kind there must be deleted first
  (`delete_layer_gcode`), as the slider offers only Delete. The same again changes nothing
  (`changed: false`).

A pause records the plate's filament, a filament change the slot and its colour, as the slider does.
`printer_gcode_empty` says when the printer's pause G-code is empty, so the pause writes nothing.

The layers are the current plate's slice, once a settings change the app has not taken in yet has been
applied: another plate's Print keeps the layers it was last sliced with until it is current again, and
a changed layer height or object makes them another slice's, so the call is refused then, asking for a
slice. The plate loses its slice, as in the app; `next_steps` names `slice_all`. Its layers stay known
until the next slice, while the Print's layers are still that slice's (each object's slicing and support
steps, by the stamp they took when done), so several can be added in a row. Refused while the slicing
pipeline is busy or an arrange, orient or bed fill runs, and on a G-code preview. **Not an undo step**: the
app's undo history does not hold layer G-code, so an undo neither removes nor restores it.

What needs no layer is checked before the plate is made current, so such a refusal (by object,
a template the printer lacks, a plate never sliced, nothing to delete) changes nothing. Once the call has
made the plate current, or brought its Print up to settings changed since, every answer says so, success
or refusal: `plate_made_current` {`previous_plate_index`, `switched`, `slice_invalidated`: the plate's slice
was made with other settings and is gone}.

---

### delete_layer_gcode
Delete the G-code at a layer, as the slider's Delete does (Delete Pause, Delete Custom G-code, ...).
Takes `layer` or `z`, and `plate_index`; answers as `add_layer_gcode`, with `deleted`. A plate with no
G-code at a layer is refused before it is made current, a layer with none of its own after. Not an undo step.

---

## Visualization Tools

### render_plate_view
Picture a plate so an agent can read it: parts in distinct colours on a light background, the
plate outline, a 10 mm grid, the origin with X/Y, and each object's index painted on it. Every
view also returns the numbers that make the picture checkable without looking at it.

**Coordinates are bed millimetres** — the same frame `get_scene_info` reports positions and
`plates[].bounding_box` in. Plate N sits at `plates[N].bounding_box`; plate 2 of a 256 mm bed
starts at x ≈ 307. A camera aimed at another plate's area returns a flat image and says so.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `plate_index` | integer | Yes | Plate to render (0-based). Its objects are drawn, including any hanging over its edge. |
| `views` | array | No | Views to render. **Omit for a contact sheet** of `iso`, `top` and `front` fitted to the plate, composed side by side into one image. |
| `save_to_file` | boolean | No | Write a PNG to the system temp directory and return its path (recommended) instead of inline base64. |
| `resolution` | integer | No | Pixels per view side (default 512, 32–2048). Prefer `fit` to an object over more pixels. |
| `image_format` | `"png"` / `"jpeg"` | No | Default `png` for files, `jpeg` for inline base64. |
| `overlays` | boolean / object | No | `true` (default) draws all; `false` none; or `{outline, grid, origin, labels, excluded}` booleans. `excluded` draws the hatched excluded areas and collision volumes (a height-limited one drawn at its height; in a layer plan, dashed when not at that layer). |
| `light` | `"default"` / object | No | One directional light with no highlight, so relief casts readable shading; a face square to it is drawn at about 0.9 of its colour, one turned away at about 0.28. **To rake what a view shows use `{from: "left" \| "right" \| "top" \| "bottom", elevation_deg}`**: the light comes from that side of each view's image, `elevation_deg` (1-90, default 20) above the surface the camera sees, so a low one grazes it (`{from: "left", elevation_deg: 12}` for a 0.3 mm texture); `{from: "front"}` lights from the camera. It turns with every view's camera. In bed axes instead: `{azimuth_deg, elevation_deg}` (azimuth 0 = from +X, counter-clockwise from above) or `{direction: [x,y,z]}` (the way the light travels); these can light a face from behind and give a dark picture. 3D views only (refused with `layer_view`). Each entry answers `light: {direction, azimuth_deg, elevation_deg, applied}` with the bed-axes light that view used (and `from`, `bed_elevation_deg` for a camera-relative one; the answer is accepted back); `applied: false` with a `warning` when the app's `mcp_render` shader did not build on this driver (`shader_fallback: true`) or nothing was drawn. |
| `section` | `"app"` / object | No | Cut the objects open with a plane and draw the cut faces flat dark grey, as the 3D view's section view does; **the side the normal points to is removed**. `"app"`: the cut the 3D view shows now (an error when its section view is off). `{normal: [x,y,z], point: [x,y,z]}`: the plane through the point. `{normal, ratio}`: the section view's own sweep, `ratio` above 0 up to 1, from the end of the bounding sphere of the current plate's volumes (this plate's own instances, for a plate that is not the current one; "app" also falls back to all volumes when the current plate is empty, as the view does) the normal points to (0, nothing cut) to the opposite end (1, everything), `GLCanvas3D::section_view_plane`. `{plane: "x"\|"y"\|"z", at_mm, remove?: "above"\|"below"}`: square to an axis, removing the larger coordinates unless `remove: "below"`. `frame: "plate_local"` reads `point` (and `at_mm` for x and y) from the plate's front-left corner. 3D views only (refused with `layer_view`), cut with any camera, light and paint tint. Needs the `mcp_render` shader: without it the call is an error, not an uncut picture. Each entry answers `section: {normal, point, source, removes, ratio_used?, cap_color, empty, objects: [{object_id, section_area_mm2, islands, effect, instances?}], notes?}`: the plane used (the closest point to the origin), per drawn object the area of its cut face (the parts unioned, negative volumes subtracted -- what prints; the 3D view's own caps cut each part on its own and subtract nothing -- and only where z >= 0: a sunk part's cut below the bed is neither drawn nor counted; summed over the instances on the plate, listed in `instances` when there are several) and its outlines, and `effect`: `cut`, `keeps_all` or `removes_all`. `empty: true` with a `notes` entry when the plane cuts no object (a plane that only keeps or only removes everything). The answer's `section` goes back in as the same plane. |
| `color_by` | `"object"` / `"filament"` / `"relief"` / `"detail"` / `"triangle_size"` | No | Part colours; `relief`, `detail` and `triangle_size` colour a texture's depth, the facet angle and the triangle size of any mesh: see *Relief and detail*. |
| `relief_range_mm` / `detail_range_deg` | number | No | The scale of `color_by` relief / detail. |
| `views[].compare_with` | string | No | See *Before and after* below. |
| `texture_preview` | boolean or object `{resolution_mm, budget_k}` | No | Draw each textured object as its bake would make it: the true displaced surface and the texture's colours (palette colours in filament colours), computed as the bake computes it, simplified only by a triangle budget (the render's cap, 1 million per part, unless the object form sets one) -- instead of the flat unbaked mesh. The object form `{resolution_mm, budget_k}` takes the bake's own arguments (same ranges; `0`/`null` and `-1`/`null` automatic) and previews exactly the bake planned with them; `texture_preview.requested` reports them back in that shape. **Nothing is baked or changed** (no model change, no undo step, the project is not marked dirty). Default false. See *Texture preview* below. Refused with `paint` texture, a `section` or a `layer_view`. |
| `layer_view` | `"first_layer"` / object | No | A top-down plan instead of a 3D render: the **first-layer plan**, or **any sliced layer** as `{layer: N}` or `{z: mm}` — see below. Ignores `views`. |

**A view** is one of:
```json
{"preset": "iso" | "top" | "front" | "back" | "left" | "right" | "low", "fit": "plate" | {"object_id": 8}}
{"camera_position": [x, y, z], "target": [x, y, z], "frame": "bed_mm" | "plate_local"}
```
`fit` defaults to the plate (its footprint at the height of what is on it). Fitting an object
frames it and zooms to it: a closer camera, not more pixels. It frames the object's instances on
the requested plate; an object that plate does not hold is an error naming the plate(s) it is on.
Before v2.5.0.6 it framed instance 0 whichever plate that was on. `low` looks at the first layers from
the front, slightly downward — brims, support feet, bottom edges. `frame: "plate_local"` lets an
explicit camera be given relative to the plate's front-left corner. `fit` takes `{object_id}`, the index
every tool takes; `{object_index}` is the same number, kept (both given and different is an error).
A view is **strict**: a key it does not declare (`fov`, `zoom`, `distance`) is refused with -32602 and the list of
keys a view takes, where it used to be ignored. `camera` (the object a render returned) is declared and accepted.

| View key | Type | Description |
|----------|------|-------------|
| `preset`, `fit`, `frame`, `camera_position`, `target` | | As above. `fit` also takes `{box: {min: [x,y,z], max: [x,y,z]}}` and `{point: [x,y,z], radius_mm: r}`, in bed mm (plate-local with `frame: "plate_local"`, a preset too). One fit form per view. |
| `camera_mode` | `"fit"` (default) / `"exact"` | `fit`: `camera_position` and `target` give the direction; the picture is zoomed to the view's `fit` and the eye may be moved back. `exact`: the eye is at `camera_position`, looking at `target`, and nothing moves it; takes no preset and no `fit`. |
| `projection` | `"perspective"` (default) / `"orthographic"` | In fit mode an orthographic view is zoomed to the fit's orthographic limit. |
| `fov_deg` | number 5-120 | Exact perspective: the vertical field of view (default 30). |
| `ortho_height_mm` | number > 0 | Exact orthographic: the height of the image in mm (required there). |
| `camera` | object | A camera a render returned as `views[i].camera`, sent back unchanged: the same view is drawn again at its viewport's resolution (a `resolution` that differs is an error). The view takes no other key. |

A returned `camera` carries its `plate_index` and is replayed only on that plate (another is refused). It also goes back as the view itself (its `view_matrix`, `projection_matrix` and `viewport`, with the
informational keys it carries, which are ignored), and `preset: null` there is no preset. `fit` is strict: a key or form it
does not know (`{"object": 2}`) is refused, in a layer plan's `fit` too. Every view's entry says `shader_fallback`: true when
the app's `mcp_render` shader could not be built on this driver, so options that need it (V3's `light`) were not applied.

**Close-ups.** A close-up is a small fit, not more pixels: `{"preset": "iso", "fit": {"point": [x, y, z], "radius_mm": 6}}`
frames the 12 mm cube around the point (not the sphere) with the 1.08 margin, about 19 mm of height from iso, and the
answer's `camera.mm_per_pixel` says the scale on the target plane (at 512 px, about 0.040 mm per pixel; a 20 mm box at 640
px gave 0.038). An explicit `{camera_position, target}` in fit mode now frames the view's `fit` (before, it was
always the plate's drawn objects plus 20%). The camera is never promised: fit mode backs the eye away until the near
plane is 100 mm from what is drawn, and the drawn depth includes the whole build volume, so most preset and fit views
answer `camera.moved: true`, `camera.camera_position` the eye the picture was drawn from and `camera.requested_position`
the one asked for (`moved: false` only when the eye was already far enough). The framing is unaffected. `camera_mode: "exact"` is the way to a real perspective from a chosen point,
e.g. `{"camera_position": [60, 0, 20], "target": [60, 40, 20], "camera_mode": "exact", "fov_deg": 40}` or, for a measured
side view, `"projection": "orthographic", "ortho_height_mm": 20` (512 px: 0.0390625 mm per pixel). Exact near is
max(0.5 mm, 1% of the eye's distance from the target) and anything nearer the eye is clipped, not drawn (`camera.near_mm`
says where it is: a part 0.2 mm in front of an eye 100 mm away is cut); far is the farthest corner of the plate and the
drawn parts, plus 10 mm. A region inside a part is hidden by the part.

**Paint.** `paint` draws the painted facets of every part on the plate over the unbaked surface: `{"plate_index": 0,
"paint": ["support"], "views": [{"preset": "iso", "fit": {"object_id": 0}}]}` shows support enforcers and blockers in the gizmos' own
colours on grey, and the legend says how many facets and mm2 each covers. Texture masks are drawn where they are painted, not as a
baked relief. The tints do not need the `mcp_render` shader (`shader_fallback` is still reported for `light`). A scene that changes
while the paint is being prepared answers "the scene changed ..."; paint that needs more than the call's wait answers an error naming
`ORCAMCP_TIMEOUT` and one channel at a time.

`paint: ["painted_modifier"]` tints each painted modifier's area on its part, one colour each, and its
legend entry names it (`object_id`, `volume_id`, `host_volume_id`) with the `settings` it applies there. A
painted modifier whose part is no longer a part is left out and named in `tint_notes`. It is refused with
`texture` in the same picture (their tints share colours: ask them in separate pictures).

**Texture preview.** `texture_preview: true` draws, in place of each previewed part's flat mesh, what `bake_texture_displacement` would make of it: the bake's own capture (`capture_texture_bake`, with the colour settings the bake tool uses) planned (`plan_texture_bake`) with the render's cap (1,000,000 triangles per part) as the triangle budget, on every instance on the plate. A part under the cap is as the unbudgeted panel preview (flat faces harvested); a part whose refinement is over it is **simplified to it in the same plan, never thrown away**: the part reports `simplified_to_cap: true`, `triangles_unsimplified` and a note naming `texture_preview: {resolution_mm: X}`, the value at which it would fit unsimplified (computed from the refinement's size); only a part that is still over the cap (geometry the bake merely preserves) is `too_large` and drawn unbaked. The object form `texture_preview: {resolution_mm, budget_k}` plans with those values (a budget over the cap, or 0, is held to the cap); on a classic part they are not used (`classic_budget_k` is), and the answer says so. For a **classic** part (`pipeline` classic) the bake's preparation (remesh and refinement) is planned first, on a copy, so the preview shows the surface the bake would make (`preparation`: `applied`, `unchanged`, or `paint_lost` when the bake would refuse it; the preview then shows the unprepared mesh). Texture colours draw in the palette's colours, **the part's own colour paint is carried onto the preview** as the bake carries it (so it is still there under the texture's colours), and the rest in the part's colour. It previews each object on the plate that holds texture layers with paint (`needs_bake`); the others draw as usual. When every view fits an object (`fit` `{object_id}`, or a box or point that only some objects reach) only those objects are previewed (`outside_fit` lists the others); otherwise all of them, so fit a view to one object to save time. The work runs on the HTTP thread within the call's wait: kept previews first, then the lightest, so one slow object cannot starve the rest. An object whose preview does not finish is drawn unbaked and listed `timed_out`; one that was never started because the wait ran out is `not_reached` (raise `ORCAMCP_TIMEOUT`). A part over 1,000,000 triangles (before or after the preview) is `too_large` with its count and drawn unbaked; one render draws at most 2 million preview triangles in all (`undrawn: over_render_total` for the rest, which stay cached), and the upload is held to the call's time (`undrawn: draw_deadline`). The previews of the last 4 objects (2 million triangles in all; the answer's `cache` says how much is held) are kept by a content key -- never the captured meshes or images -- one per object, until its layers (the image included), paint, mesh, placement, colour paint or the palette change: a second render of the same state answers `cached: true` at no cost; edits drop the entry, deleted objects are pruned, and a new or opened project drops them all. Each entry answers `texture_preview: {requested, previewed, complete, objects: [{object_id, parts: [{volume_id, triangles_base, triangles_preview, skipped?}], cached, seconds, preparation?, panel_open?, timed_out?, not_reached?, undrawn?, note?}], skipped: [{object_id, reason, next_steps?}], no_texture_layers: [ids], outside_fit?, cache: {objects, triangles, bytes, max_objects, max_triangles}, note?}`; `skipped` lists objects with layers that were not previewed (painted nowhere, with the `paint_object` next step; too large) and `note` says so when nothing at all was previewed. With the texture panel open on an object its strokes since the panel last wrote them into the model are not in the preview (`panel_open`: the panel is not closed, a render changes nothing). `objects_in_frame` boxes are the unbaked parts', and the fit boxes too. Other `paint` channels are refused when painted on a previewed part (they are drawn on the unbaked mesh); `light` works, and shows the relief best at a raking angle. The next steps of `set_texture_displacement`, `paint_object` (mode texture) and `get_texture_displacement` name this render for an object with unbaked paint.

**Section.** `section` removes what lies on the normal's side of a plane and draws the cut: `{"plate_index": 0, "section": {"plane": "z", "at_mm": 15}, "views": [{"preset": "iso", "fit": {"object_id": 0}}]}` on a 30 mm cube shows the lower half with a 900 mm2 dark grey cap (`section_area_mm2`). The faces are computed from the parts' meshes (sliced at the plane, unioned, negative volumes subtracted; the 3D view's `MeshClipper` caps each part on its own and subtracts nothing, so ours matches what prints) on the HTTP thread, so a heavy mesh counts against the call's wait (an error naming `ORCAMCP_TIMEOUT` when it runs out). The cut face of a mesh with an inner cavity shows the cavity as a hole. An object with open edges gets a note: slicing drops an open outline, so its cut face may be missing or too small (`repair_mesh` closes it). A plane that cuts nothing is not an error: the answer's `section.empty` and `notes` say whether it kept or removed every object.

**Relief and detail.** `color_by: "relief"` colours each facet by the signed distance of its centroid from the surface the part had **before its texture** (the *reference*), on 15 steps: raised red, sunk blue, white within half a step of it (the middle step spans zero). The reference is, by case: (1) **unbaked, with `texture_preview`** -- the part's own mesh, so the picture shows exactly what the bake would add (`reference: "unbaked_surface"`); (2) **baked by `bake_texture_displacement` in this session** -- the bake keeps the mesh it displaced in memory (8 parts or 256 MB, least recently used dropped; dropped with the project on New or Open) and uses it only while the part still has the mesh the bake made, so an undo, a redo onto another mesh, a repair or a new bake ignores it (`reference: "pre_bake_mesh"`); (3) **anything else** -- a mesh baked in the texture panel, a model loaded already textured, an earlier session's bake, a part with unbaked layers and no `texture_preview` -- has no reference: it keeps its colour, is listed in `relief.not_coloured` with the reason (`unbaked: add texture_preview`, or `no reference`, with `color_by: detail` as the way to see it) and the notes say so. Never guessed. The distance is to the **nearest point of the reference surface**, not along the displacement, so steep relief reads shallower than its depth, and it is in **bed mm** (the part's instance transform included; a 1.5x instance is not read 1.5x too small). A second bake of a part keeps the mesh it started from, so it measures that bake's own increment, not the sum of both. A part of a previewed object that no texture layer reaches is `not_reached` (not `unbaked`). `relief_range_mm` (> 0) sets the scale's half range (default: the 99th percentile of |distance| over all parts, `range_source: measured_p99`, so one spike does not wash the rest out to white; the true extremes stay in each part's `min_mm` / `max_mm`, and facets beyond the scale take the end colours and are counted in `beyond_scale`). The answer's `relief`: `{mode, unit: "mm", complete, applied, scale: {from, to, bins: 15, step, range_source}, how_to_read, legend: [{from, to, color}], objects: [{object_id, parts: [{volume_id, reference, triangles, min_mm, max_mm, mean_abs_mm, beyond_scale: {sunk, raised}}]}], not_coloured: [{object_id, volume_id, reason}], notes}`; the colour step in mm is `scale.step`. The colours are shaded by the lights, so read the legend by hue and combine with a raking `light` (the next step after a bake does).

`color_by: "detail"` needs **no reference** and works on any mesh -- a panel bake, a model loaded already textured, a long-triangle cylinder: each facet is coloured by its **largest angle to the facets it shares an edge with** (12 steps, pale = flat or smooth, dark = a sharp facet angle, measured in the instance's real scale). It shows a texture's pattern, the stair-stepping of a texture sampled too coarsely, and bands where the mesh's triangles are larger or smaller than their neighbours' (a coarse band on a curved wall has wider angles than a fine one). `detail_range_deg` (> 0) sets the darkest angle (default: the measured 98th percentile, rounded up to a whole degree). The answer's `detail`: the same shape with `unit: "deg"` and, per part, `max_deg`, `mean_deg`, `p50_deg`, `p90_deg`, `beyond_scale`, `open_edges` (edges with no neighbour) and `edge_mm: {min, median, max}` (triangle edge lengths) and `slabs`. A degenerate facet (no normal) is skipped as a neighbour. Facet angles do not see a band of large **flat** triangles (all 0), so:

`color_by: "triangle_size"` colours each facet by its **longest edge in mm** on a log scale (10 steps, blue fine to red coarse; the scale is the 2nd to 98th percentile of the sizes over all parts, and the legend is in mm), which shows aliasing bands and changes of density that angles cannot. It is a value of `color_by` of its own because it measures size, not angle, and has a different unit and scale. The answer's `triangle_size` has `scale: {from, to, bins, spacing: "log", ratio_per_step}` and per part `longest_edge_mm: {min, p50, p90, max, mean}`, `beyond_scale: {finer, coarser}`, `open_edges` and `slabs: [{z_mm: [from, to], triangles, median_edge_mm}]`: the median longest edge per 2 mm slab of bed Z (at most 64 slabs; thicker for a taller mesh), so a band shows in numbers as well as in colour (`detail` carries `slabs` too). With `texture_preview` all three modes colour the **unbudgeted** preview, which cannot predict the bands the bake's own triangle budget (`budget_k`) makes: bake, then colour the baked mesh; colour-painted parts coloured this way lose their filament colours; a part over 1,000,000 triangles is `too_large`, one picture colours at most 2,000,000 triangles (`over_render_total`), and the distances run on the HTTP thread within the call's wait (a part not reached is `timed_out`, `complete: false`, drawn in its own colour). `objects_in_frame[].color_source` is `relief` / `detail` / `triangle_size` for the parts coloured. The success answer of `bake_texture_displacement` carries a `render_plate_view` next step with `color_by: relief` and a raking light.

**Before and after.** A view's `compare_with` is the `file_path` of an earlier `render_plate_view` picture of this session (a PNG saved with `save_to_file`, of the same plate). The view is drawn with **that picture's camera and size** and the answer's picture is three columns of that size: *before*, *now*, and *difference* (now in pale grey, every pixel whose colour changed by more than 24 of 255 in red). `comparison` gives `before` (the path), `changed_pixels`, `changed_fraction`, `changed_box` `[x0, y0, x1, y1]` (inclusive, a column's pixels; null when nothing changed), `threshold`, `columns` and `x_offsets` (`[0, resolution, 2 * resolution]`; the camera, `objects_in_frame` and `screen_bbox` are of the *now* column, so subtract `x_offsets[1]` from a pixel x of the sheet before `pick_facet`). Nothing is undone or changed to make the earlier state: render before the change with `save_to_file`, make it (`bake_texture_displacement`, a transform, a setting), then render with `compare_with`. The view takes no preset, `fit` or camera of its own (only the earlier picture's camera, unchanged, which must equal the record's), one view per call, and not with `layer_view`; send the **same overlays, light, section and paint** in both pictures, or those differences count as changes (labels and anti-aliasing at a moved edge count too). Only pictures this server wrote and still remembers are read (the last 64 PNG or JPEG files of this process; an arbitrary path, a picture from before the app started, a JPEG, another plate, another resolution, and a file over 64 MB are refused with what to send). The path is matched in its canonical form (two spellings of one file are one picture), a file whose size or time changed since it was written is refused, a layer plan (`layer_view`) is refused as having no camera, and both pictures are flattened onto the render's opaque background before the difference and the sheet (the renders are opaque already). The sheet's columns are at most 1024 px wide: a larger picture is compared at full size but shown scaled, and `comparison` then has `column_px`, `x_offsets` in column pixels and `scaled` (scale `changed_box` by `column_px / resolution` to read it off the sheet). The comparison sheet is not itself remembered.

**Examples:**
```json
{"name": "render_plate_view", "arguments": {"plate_index": 1, "save_to_file": true}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true, "paint": ["support"],
  "views": [{"preset": "iso", "fit": {"object_id": 0}}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true, "color_by": "filament"}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true, "section": {"plane": "z", "at_mm": 15},
  "views": [{"preset": "iso", "fit": {"object_id": 0}}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true, "color_by": "relief",
  "light": {"azimuth_deg": 30, "elevation_deg": 15}, "views": [{"preset": "iso", "fit": {"object_id": 0}}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true, "color_by": "detail", "detail_range_deg": 12,
  "views": [{"preset": "iso", "fit": {"object_id": 0}}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true,
  "views": [{"compare_with": "/private/var/folders/xx/T/orcamcp_render_1790422180_48213_1_0.png"}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true, "texture_preview": true,
  "light": {"azimuth_deg": 30, "elevation_deg": 12}, "views": [{"preset": "iso", "fit": {"object_id": 0}}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true, "light": {"from": "left", "elevation_deg": 12},
  "views": [{"preset": "iso", "fit": {"point": [128, 128, 15], "radius_mm": 6}}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true,
  "views": [{"camera_position": [60, 0, 20], "target": [60, 40, 20], "camera_mode": "exact", "fov_deg": 40}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true,
  "views": [{"camera": {"view_matrix": "...", "projection_matrix": "...", "viewport": [0, 0, 512, 512]}}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 1, "save_to_file": true,
  "views": [{"preset": "low", "fit": {"object_id": 8}}, {"preset": "top"}]}}
{"name": "render_plate_view", "arguments": {"plate_index": 1, "save_to_file": true, "layer_view": "first_layer"}}
{"name": "render_plate_view", "arguments": {"plate_index": 0, "save_to_file": true,
  "layer_view": {"z": 10.0, "features": ["support", "support_interface"], "color_by": "filament"}}}
```

**Returns** an array with one entry per view (or one contact-sheet entry):
```json
[{
  "file_path": "/private/var/folders/xx/T/orcamcp_render_1790422180_48213_1_0.png",
  "frame": "bed_mm",
  "plate_origin": [307.2, 0.0],
  "objects_in_frame": [
    {"object_index": 8, "name": "Top Frame-SOLID-2", "color_source": "palette", "color": "#e35a3d",
     "screen_bbox": [206, 184, 437, 315], "clipped": false}
  ],
  "scene_current": true,
  "uniform_image": false,
  "overlays": {"outline": true, "grid": true, "origin": true, "labels": true, "excluded": true},
  "camera": {"preset": "low", "fit": {"object_index": 8}, "input_frame": "bed_mm",
             "camera_mode": "fit", "projection": "perspective", "fov_deg": 11.2, "mm_per_pixel": 0.31,
             "moved": true, "requested_position": [...], "replayed": false, "plate_index": 1, "near_mm": 109.0,
             "camera_position": [...], "target": [...], "view_matrix": [...], "projection_matrix": [...],
             "viewport": [0, 0, 512, 512], "type": "perspective", "pixel_origin": "top_left"}
}]
```
- `objects_in_frame` lists every volume that projects into the view, with its bounding box in
  image pixels (top-left origin). `clipped` means the box extends past the frame or behind the
  camera.
- `uniform_image: true` means the picture is a single flat colour, and `hint` says why: the 3D
  scene has no model volumes at all, none of them are printable on this plate (with a pointer to
  `get_scene_info`), or they were drawn and the camera looked elsewhere (with the plate's extent to
  aim at). Check it before reading the image.
- Pictures are drawn from the 3D scene whichever tab the app is showing, and the tab is left as it
  is. `scene_current` says whether that scene was up to date: `false`, with a `warning` line, means
  the hidden 3D view could not be refreshed (possible on Linux, where a hidden canvas may refuse
  its GL context), so the picture may not show the latest changes. Before v2.5.0.6 they were drawn from the canvas on screen: after a slice switched the app to
  Preview, every render came back blank with "no printable volumes".
- A preset or `fit` frames the whole box it fits, height included, with a little room on every
  side, so a fitted object is never `clipped`. Before v2.5.0.6 the zoom ignored the height and was
  sized for the wrong view direction, so a tall object came back `clipped` with a full-frame box.
- Files go to the system temp directory (`$TMPDIR` on macOS, `%TEMP%` on Windows, usually `/tmp`
  on Linux), not a literal `/tmp`. When the app starts it removes render and preview images older
  than an hour; younger ones may belong to another OrcaMCP running at the same time.
- Entries add, for the option asked: `light` (`direction`, `azimuth_deg`, `elevation_deg` in bed axes, `from` and
  `bed_elevation_deg` for a camera-relative one, `applied`), `paint` with `tint_legend` and `tint_notes`, `section`
  (`section_area_mm2`, the instances cut, `notes`), `texture_preview` (per object `cached`, `skipped`, `timed_out`,
  `not_reached`, `too_large`, `complete`), `relief` / `detail` / `triangle_size` (scale, legend, per-part numbers),
  `comparison`, and `color_by`; `shader_fallback` is on every entry.
- `camera` is what `pick_facet` needs to turn a pixel back into a ray; pass it unchanged. On a
  contact sheet each entry under `views` carries its own `camera`, `column` and `x_offset` to add
  to a pixel's x first.

**First-layer plan** (`layer_view: "first_layer"`): a top-down, orthographic plan drawn from the
plate's sliced first layer — each object's footprint in its colour, its brim loops as darker
lines, the support first layer hatched grey, the wipe tower in grey — plus the overlays. It shows
what prints at the plate's lowest height: an object on a raft is drawn as its raft (hatched like
support, outlined in the object's colour, `on_raft: true`), since its own first layer prints on
top of the raft, and support that starts higher up, standing on the part, is left out. On an
unsliced plate it falls back to model footprints with the configured brim width as a ring and
reports `source: "footprints"` instead of `"sliced"`. The entry adds `has_brim` and `on_raft` per
object, `support_present` (a raft counts), `wipe_tower_present` and `camera.mm_per_pixel`. This is the view for
"is the brim wide enough" and "where do the support feet land".

**Sliced layer plan** (`layer_view: {layer: N}` or `{z: mm}`): one layer of the plate's sliced
G-code, top-down, drawn from the same moves the Preview draws, each line at its real width. It is
the view for "does the interface cover this overhang", "which tool prints the support" and "what
changed on layer 400". An unsliced plate (or one whose slice is out of date) is an error saying to
call `slice_all` and `wait_for_slice` first.

| Key | Type | Description |
|-----|------|-------------|
| `layer` | integer | Layer number from 1, as the Preview's layer slider numbers layers: `1..printed_layers` of `get_print_estimate`. |
| `z` | number | A height in mm. The nearest printed layer is drawn; a height exactly between two goes to the lower. Give `layer` or `z`, not both. |
| `features` | array | Draw only these: `perimeters` (walls and gap fill), `infill` (sparse, solid, top, bottom, bridges, ironing), `support`, `support_interface`, `brim`, `skirt`, `prime_tower` — the same names `get_print_estimate`'s `time_by_feature` uses, which also counts `ironing` apart. Default all. Start G-code purge lines are never drawn. |
| `filaments` | array | Draw only these filament slots, 1-based as `get_scene_info`'s `filaments_used`. Default all. |
| `color_by` | `"feature"` / `"filament"` | `feature` (default): the Preview's feature colours. `filament`: each slot's colour, as the Preview's Filament view. |
| `fit` | `"plate"` / `{"object_index": n}` | Frame the plate (default), or that object with everything of its own on this layer: its support lines (tree feet included) and, on the first layer, its brim and raft. |

A line's filament is the one the G-code really prints it with, so support set to "any" filament,
flushing into infill and mixed filaments show as they print. The entry adds:

```json
{
  "layer_view": "layer", "source": "gcode",
  "layer": {"number": 51, "of": 60, "z": 10.25, "requested_z": 10.2, "also_at": []},
  "filaments": [1],
  "extruded_mm2": {"perimeters": 93.22, "infill": 858.42, "support": 0.0, "support_interface": 0.0,
                   "brim": 0.0, "skirt": 0.0, "prime_tower": 0.0},
  "extruded_mm2_by_filament": {"1": {"perimeters": 93.22, "infill": 858.42, "support": 0.0, "...": 0.0}},
  "object_mm2": 951.64, "support_mm2": 0.0,
  "objects_at_height": [{
    "object_index": 0, "name": "cap_on_stem.stl",
    "object_layer": {"number": 51, "print_z": 10.25, "height": 0.2},
    "support_layer": null,
    "overhang": {"area_mm2": 829.44, "tolerance_mm": 0.2,
                 "support_below": {"z": 9.85, "gap_mm": 0.2, "support_mm2": 742.31, "interface_mm2": 742.31,
                                   "searched_to_mm": null}}
  }],
  "drawn": {"features": ["support", "support_interface"], "filaments": "all", "color_by": "feature"},
  "legend": [],
  "nothing_drawn": true,
  "hint": "Nothing on layer 51 matches the features and filaments asked for. This layer prints perimeters, infill, with filaments 1.",
  "objects_in_frame": [{"object_index": 0, "name": "cap_on_stem.stl", "screen_bbox": [64, 64, 448, 448], "clipped": false}],
  "frame": "bed_mm", "plate_origin": [0.0, 0.0],
  "camera": {"type": "orthographic", "pixel_origin": "top_left", "mm_per_pixel": 0.078, "...": "..."}
}
```

That is `{"z": 10.2, "features": ["support", "support_interface"], "fit": {"object_index": 0}}` on a
30 mm cap over an 8 mm stem, sliced on a four-head toolchanger with tree supports in filament 2: the
cap's first layer has no support in it (the 0.2 mm gap is layer 50, the interface layer 49, at
`support_below.z`), and 742 of the 829 mm² that hang past the stem have interface lines under them.

- `layer.z` is the height the layer prints at. With `z`, the entry also has `requested_z`, and
  `also_at` lists other layer numbers at the same height (a by-object print reaches each height
  once per object).
- The areas are the whole layer's, whatever the filters draw: each line's length times its width,
  so where two lines overlap the area counts twice. `object_mm2` is perimeters plus infill,
  `support_mm2` support plus interface. `filaments` is every filament printing on the layer, in
  the order they start.
- `objects_at_height` says, per object, which of its own layers print at this height. Support can
  have heights of its own (`independent_support_layer_height`), so at a support-only height
  `object_layer` is `null`: nothing of the object prints there, and its layer spanning this height
  is one number up or down. Layer numbers here count from 1 within the object.
- `overhang` (on an object layer with one below it) is polygon arithmetic on the sliced layers, not
  pixels, and it reports facts, not a verdict.
  - `area_mm2` is the part of this layer more than `tolerance_mm` beyond the layer below.
    `tolerance_mm` is half the nozzle printing this object's outer walls on this layer, so it
    differs per object and per nozzle.
  - `support_below` is the support under this overhang. Support layers belong to the whole object,
    so the one right at the overhang's bottom may have been built for another overhang elsewhere.
    The search goes down from the overhang's bottom, at most 2 mm, and stops at the first support
    layer whose lines lie under this overhang (more than 0.01 mm² of it).
    - It gives that layer's height `z`, `gap_mm` from it up to the overhang, and how much of the
      overhang its support lines (`support_mm2`) and its interface lines alone (`interface_mm2`) lie
      under, measured with the lines' width.
    - `gap_mm` is what to read first. A gap near the configured top Z distance
      (`support_top_z_distance`; 0 for a zero-gap interface) means this is the contact layer holding
      the overhang up.
  - When no support layer within those 2 mm has lines under the overhang, `support_below` is the
    nearest support layer below, such as a raft 10 mm down. It has its `z` and `gap_mm`, both areas 0,
    and `searched_to_mm: 2`: nothing touches the overhang. `searched_to_mm` is `null` whenever
    something was found.
  - `support_below` is `null` when there is no support layer below at all.
  - The areas are ribbon areas: sparse support covers only the part its lines run under, while a
    dense interface should come close to `area_mm2`.
- `legend` has one entry per colour in the picture, with the area it drew; the image shows the same
  legend in its top-right corner unless `overlays.labels` is off. `nothing_drawn: true` means the
  filter matched no line on this layer, and `hint` says what the layer does print.

---

### get_preview_base64
Read an image file OrcaMCP wrote (`render_plate_view`, `include_preview`) back as a base64 data URI,
for remote or containerized clients. It renders nothing: call `render_plate_view` first.

**When to use:** Only use this tool if you do NOT have direct filesystem access to read the `preview_path`. Agents with local filesystem access (like Claude Code CLI) should use the Read tool instead.

**Where `preview_path` comes from.** Tools that take `include_preview` (the transforms, `load_model`,
`get_scene_info` and others) add a turntable preview of the selected plate as `preview_path`. If the
preview cannot be made, the tool still succeeds -- its change has been applied -- and says why in
`preview_error` instead. Before v2.5.0.6 a failed preview could make a transform report an error for
a change it had made, so a retry applied it twice.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `path` | string | Yes | Path to the preview image file (from `preview_path` in other tool responses) |

**Example:**
```json
{"name": "get_preview_base64", "arguments": {
  "path": "/private/var/folders/xx/T/orcamcp_preview_1790422180_48213_2_turntable.jpg"
}}
```

**Returns:**
```json
{
  "status": "success",
  "preview_base64": "data:image/jpeg;base64,/9j/4AAQSkZJRg...",
  "source_path": "/private/var/folders/xx/T/orcamcp_preview_1790422180_48213_2_turntable.jpg"
}
```

**Security:** Only the images this server wrote can be converted: an `orcamcp_preview_*` or
`orcamcp_render_*` PNG or JPEG named the way it names them (`<prefix><time>_<pid>_<sequence>_<tag>`),
directly inside the system temp directory, checked after `..` and links are resolved. Every other path is rejected. Before v2.5.0.6 the check only looked for the
prefix anywhere in the path, so `<anywhere>/orcamcp_render_/../<file>` passed.

---

### show_view
Change what the user sees in the OrcaMCP window, when the user asks to be shown something: the tab,
as the tab bar switches it, and the 3D view's camera, as the View menu turns it. Every other tool
leaves the user's view alone: `render_plate_view` draws images for the agent, and `slice_all` puts
back the view its Slice button's event changes.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `tab` | string | No | `prepare` (the 3D view), `preview` (the sliced G-code), `device`, `home`, `project`, `calibration`, or `multi_device` -- as the window has them now (a printer's web interface is a page of `device`) |
| `camera` | string | No | A View menu view: `default` (Default View: the plate from the front, zoomed to the bed), `iso`, `top`, `bottom`, `front`, `back` (the menu's Rear), `left`, `right` |
| `zoom_to` | string | No | Fit the view to the current `plate`, the `bed` or every object (`objects`) |
| `object_id` | integer | No | Select that object, as a click on its row does, and zoom to it (Prepare only, as the object list's double-click) |

**Returns:**
```json
{"status": "success", "changed": true, "previous_tab": "prepare",
 "user_view": {"tab": "preview", "camera": {"view": "top", "projection": "orthographic", "target": [128.0, 128.0, 0.0], "zoom": 2.4},
               "plate_index": 0},
 "slice_started": "the Preview tab slices the selected plate when it has no result, as it does for the user",
 "active_warnings": {"count": 0, "warnings": []},
 "next_steps": [{"tool": "wait_for_slice", "why": "the Preview tab started slicing the selected plate, as it does for the user: ..."}]}
```

The tab changes first, then the camera: a view keeps the zoom, a zoom keeps the view, and an object's
zoom comes last. `user_view` says what the user sees afterwards: the tab, the camera -- its `view` by
name when it looks along one, else `null` (the user turned it) -- and the current plate. Called with no
arguments it changes nothing (`changed: false`) and reports `user_view`.

As for the user: switching to `preview` slices the selected plate when it has no result
(`slice_started`, recorded as a slice of that plate so `wait_for_slice` follows it) and closes an open
toolbar tool (`closed_toolbar_tool`); a Bambu multi-extruder printer's filament check may ask on the
way, and suppression answers it. Refused: a tab the window does not have now (the answer lists those it
has); `camera`, `zoom_to` or `object_id` with a tab other than Prepare or Preview showing, where the View
menu is off; `object_id` in Preview; `zoom_to` with `object_id`. No undo step: the view is not an edit.

---

## Adaptive Layer Height Tools

### apply_adaptive_layer_height
Enable adaptive layer height for better surface quality.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | One of the two | The object to apply to |
| `object_ids` | array | One of the two | The objects to apply to |
| `quality` | number | No | 0.0 (fastest: thickest layers, fewest) to 1.0 (finest: thinnest layers, most). Default: 0.5 |
| `include_preview` | boolean | No | Include preview |

Orca's own `quality_factor` runs the other way: 0 is the finest, the value of the GUI's Quality / Speed
slider. The tool sends `quality_factor = 1 - quality` and answers both, `quality` (clamped to 0-1) and
`quality_factor`. Through v2.6.0.6 it sent `quality` unchanged, so 1.0 gave the fastest profile, not the
finest (on 2026-12-18 an object cut into 147 layers at 1.0 and 324 at 0.0).

Each object's result carries `estimated_layer_count`: the object layers the slicer will cut the new
profile into (support and raft not included). A profile with fewer than two points has none to
count: it reports `0` and says why in `estimated_layer_count_note`. Before v2.5.0.6 it was the
height divided by the mean of the thinnest and thickest layer, which is not the mean layer height
of a profile that is mostly one or the other.

---

### clear_adaptive_layer_height
Disable adaptive layer height.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_ids` | array | No | Objects to clear (omit for all) |
| `include_preview` | boolean | No | Include preview |

---

## Filament & Colour Tools

### add_filament_slot
Add a physical filament slot, as the sidebar's **+** button does (`Sidebar::add_custom_filament`).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `color` | string | No | The slot's colour on the plate, `#RRGGBB`. Default: the sidebar's next colour, as the button takes |
| `preset` | string | No | A filament preset for the slot (compatible with the selected printer). Default: the last physical slot's (a mixed slot's preset is never copied), as the button gives it |

The new slot goes after the last physical slot: mixed slots, which sit at the end, move up one, and so
does everything that names one -- objects, parts, painted facets, layer ranges, the per-feature filaments
of objects, parts, layer ranges and the print preset, and every item of the layer list's custom G-code
(probe AT: upstream moved the objects, parts and paint only), and the slot takes its place in each plate's
own filament mapping as in the project's (probe AW: upstream appended it there, so on a plate mapped by
hand the new slot took the first mixed slot's extruder). Only a printer that changes filaments on one extruder
(`single_extruder_multi_material`) or a Bambu Lab printer takes more slots, as only those show the
button; on any other printer each extruder holds one filament and the slots follow the extruders.

**Returns:**
```json
{
  "status": "success",
  "slot": 3, "preset": "Generic PLA", "color": "#ED1C24",
  "renumbered": [{"from": 3, "to": 4}],
  "filaments": [...],
  "active_warnings": {"count": 0, "warnings": []}
}
```
Every plate loses its slice. Not an undo step, as in the app, and undo does not reverse it: the undo history
holds the objects, not the slots, so an undo right after a change that renumbered mixed slots brings back
the objects' old slot numbers while the slots stay as they are, putting objects on the wrong slots. When
that applies, the answer carries `undo_warning` saying so, and `next_steps` names `get_scene_info`, whose
`filaments_used` shows each object's slots. `delete_filament_slot` takes a slot away again.

It works on every printer, as the sidebar's + button now does; on a printer that maps a slot's number to
its tool (a multi-tool printer), check the slots still match the printer's physical tools.

Refused, changing nothing: 64 slots; a G-code preview on the plate (the app would
close it and start a new project: `new_project` first); a `color` that is not `#RRGGBB`; an unknown or
incompatible `preset`; while slicing or exporting (`wait_for_slice` first) or while an arrange, orient or
bed fill runs.

---

### delete_filament_slot
Delete a filament slot, physical or mixed, as its **Delete** in the sidebar does, or with `merge_into`
as its **Merge with** does (`Sidebar::delete_filament`, `change_filament`).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `slot` | integer | Yes | The slot to delete, 1-based |
| `merge_into` | integer | No | Move its objects, parts and painted facets to this slot (1-based, numbered as before the delete). Default: slot 1, as Delete does |
| `allow_breaking_mix` | boolean | No | Delete or merge a slot a mixed slot is made of anyway (default false) |
| `allow_tool_shift` | boolean | No | Delete or merge a physical slot before later ones on a printer that maps a slot's number to its tool, though every later slot then prints from the tool of the slot before it (default false) |

The app renumbers everything after the deleted slot: objects, parts, painted facets, layer ranges,
a plate's filament order, a tool change in the layer list, and every setting that names a slot by its
number -- support, support interface, wipe tower and the per-feature filaments -- in each object, part
and layer range and in the print preset, which is left with unsaved changes. One that named the deleted
slot moves to `merge_into`, or without it becomes the default (0); support and the wipe tower take the
default when `merge_into` is a mixed slot, since they print from a physical filament only (probes AO, AQ,
AU: upstream renumbered only the plater's own copy, wrote a part's number into its object, and dropped a
merged slot's support filaments instead of moving them).

The layer list's custom G-code is renumbered the same way, every item of it, as an add renumbers them: a
tool change or colour change to the deleted slot moves to `merge_into`; without it, it is dropped (its
filament is gone, and upstream drops such a tool change too). A pause or custom G-code only records the
filament printing there, so it stays, on `merge_into` or slot 1 (probe AV: upstream renumbered tool changes
only, moved only the first to a merged slot, and numbered it twice, so it landed a slot too low).

**Returns:**
```json
{
  "status": "success",
  "deleted_slot": 2, "merged_into": 4, "merged_into_now": 3,
  "renumbered": [{"from": 3, "to": 2}, {"from": 4, "to": 3}],
  "tool_numbers_shifted": true,
  "objects_changed": [{"object_id": 0, "filaments_before": [2], "filaments_after": [3]}],
  "filaments": [...]
}
```
`tool_numbers_shifted` is there when the slot went before later ones on a printer that maps a slot's
number to its tool (`Sidebar::delete_shifts_tools`): slot 3 now prints from tool 2, and so on.
`objects_changed` is every object that printed with the deleted slot (a part, a modifier or painted
facets on it count): its effective filaments before, and after, numbered as they are then. An object on
other slots only is renumbered, which `renumbered` says. Every plate loses its slice. Not an undo step, as
in the app, and undo does not reverse it: an undo right after brings back the objects' old slot numbers
(from before the delete) while the slots stay, putting objects on the wrong slots. The answer then
carries `undo_warning` and a `get_scene_info` next step; `add_filament_slot` adds a slot back.

Refused, changing nothing: a slot out of range, or `merge_into` out of range or the slot itself; the
project's last physical slot; a physical slot before later ones on a printer that maps a slot's number to
its tool, unless `allow_tool_shift: true` -- the app asks the same before it shifts them; a slot a
mixed slot is made of, which the delete breaks (the mix loses that component), unless
`allow_breaking_mix: true` -- the app warns only when the slot is merged into that mix, in a box MCP
answers, never opens (probe AP), and breaks it silently on a plain delete; deleting slot 1, or the only slot using the Filament
settings' preset, while those settings have unsaved changes -- the app would re-select that preset and
ask what to do with them -- `save_preset` or `reset_preset` first; a G-code preview on the plate; while
slicing or while an arrange, orient or bed fill runs. `delete_mixed_filament` deletes a mixed slot too.

---

### set_object_filament
Assign a filament slot to a whole object, or to one volume of it. To colour only part of a surface,
paint it: `paint_object` with `mode: color`.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `filament` | integer | Yes | Filament slot, 1-based (physical or mixed) |
| `volume_id` | integer | No | Volume index (0-based, as `get_object_info`'s `volumes` lists them; parts and modifiers only). Omit or `-1` for the whole object |
| `include_modifiers` | boolean | No | Whole-object form only. `true` (default): modifiers lose their own slot too. `false`: keep them, as the GUI's object row does |

**What the whole-object form does, and why:** a volume's own slot beats the object's
(`ModelVolume::extruder_id`). Setting only the object's slot therefore changes nothing visible when
its parts or modifiers carry their own — the parts keep printing their old slot and the plate keeps
its prime tower. So the whole-object form also erases the own slot of every part and, unless
`include_modifiers: false`, of every modifier. A modifier pinned to another slot is how a two-colour
inlay is made; pass `false` to keep those and read `other_slots` for what they still force.

**Response:**
```json
{
  "status": "success",
  "object_id": 30, "filament": 3, "volume_id": null,
  "cleared_overrides": [
    {"volume_id": 1, "name": "Base Modifier",  "type": "modifier", "was_filament": 1},
    {"volume_id": 2, "name": "Wheel Modifier", "type": "modifier", "was_filament": 1}
  ],
  "effective_filaments": [3],
  "other_slots": [],
  "single_filament": true
}
```

Read the response, not `status`. `effective_filaments` is every slot the object still prints with
(volumes, painted facets, layer ranges); the object is on one filament only when it has one entry.
`cleared_overrides` names each volume that lost its own slot and what it held. The object list rows
are refreshed too; until v2.5.0.4 they kept showing the old number for modifiers after an MCP write,
which made a correct write look like a failed one.

Written after an agent set 45 objects to slot 3, read `extruder_id == 3` back on every one and
reported success, while every object still printed in slot 1 from modifiers no tool listed.

---

### suggest_color_mix
Suggest the closest achievable 2–3 component filament mix for a target colour, from the printer's
loaded physical filaments. Optionally create the mixed slot.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `target_color` | string | Yes | Target colour, exactly `#RRGGBB` |
| `material_type` | string | No | Restrict components to this filament type (e.g. `PLA`). Default: the type of filament slot 1. |
| `create` | boolean | No | Create the mixed slot. Default `false`. |

**Returns:**
```json
{
  "status": "success",
  "target_color": "#BA44ED",
  "recipe": {
    "components": [1, 2],
    "ratios": [50, 50],
    "predicted_color": "#BC7FF7",
    "measured": false
  },
  "delta_e": 8.4,
  "exact_match": false,
  "gamut": "inside",
  "gamut_delta_e_threshold": 20.0,
  "slot": null
}
```

**Exact matches are successes.** When `target_color` is already one of the loaded filaments, the
answer is "load that slot, no mix required" — a single-component recipe at ratio 100,
`delta_e: 0`, `exact_match: true`, `status: "success"` and an explanatory `message`. `status:
"error"` is reserved for calls that could not be answered. With `create: true` an exact match
reports the matching slot and `created: false`; there is nothing to create.

**How the mix actually works — read this before choosing filaments.** A mixed slot **alternates
layers** of its components, so the result is close to a weighted average of the component RGB
values, *not* subtractive pigment mixing. Cyan + magenta gives lavender, not blue; magenta + yellow
gives salmon, not red. A CMY filament set does not behave like printer inks.

**Gamut.** `gamut` is `"inside"` while `delta_e` is below `gamut_delta_e_threshold` (CIE76 ΔE 20)
and `"outside"` at or above it, with a `message` explaining why. The threshold is calibrated from
real results: usable mixes land at ΔE 3.6–14, while pure red from a cyan/magenta/yellow set lands
at ΔE 54. An `"outside"` recipe is the engine's closest attempt, not an answer — load a closer
filament instead of mixing.

### get_color_palette
Enumerate an achievable palette of filament mixes (pairs, and optionally triples) from the loaded
physical filaments — a shortlist to choose from before painting.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `max_count` | integer | No | Max entries. Default 12, cap 48. |
| `max_components` | integer | No | `2` for pairs only, `3` to include triples. Default 2. |
| `material_type` | string | No | Restrict to this filament type. |

**Returns:**
```json
{
  "status": "success",
  "palette": [
    {"components": [1, 2], "ratios": [70, 30], "predicted_color": "#5FC9E8", "measured": true}
  ],
  "unreachable_hues": [
    {"hue_degrees": 30, "name": "orange"},
    {"hue_degrees": 210, "name": "azure"}
  ],
  "gamut_delta_e_threshold": 20.0,
  "active_warnings": {"count": 0, "warnings": []}
}
```

`measured: true` means the colour came from the standard recipe table rather than the blend model.
Entries within ΔE 5 of a loaded filament, or of an already-accepted entry, are dropped, and the
list is ordered by hue.

`unreachable_hues` lists the 30-degree hue sectors that **no loaded filament and no enumerated mix
reaches** — nothing this set can put on the plate lands anywhere near them. It is computed over the
whole enumeration and over the loaded filaments themselves, so `max_count` never affects it and a
colour already in the machine is never listed. With cyan, magenta, yellow and a gray loaded and the
default `max_components: 2`, orange and azure come back here; with `max_components: 3` every sector
is reached and the list is empty.

A sector is a coarse instrument: a colour can be far out of reach while its sector is not empty.
Pure red from that set is ΔE 54 away, but the 0–30 sector still counts as reached because magenta
and yellow at 30/70 land on the orange-red `#F9A05A`. Use `suggest_color_mix`’s `gamut` and
`delta_e` for one specific target; use `unreachable_hues` for “what is this set missing entirely”.

---

## Painting Tools

All four tools take and report **plate millimetres** — the same coordinate *frame*
`get_object_info` reports its `bounding_box` and `position` in. They are never object-local.
But for the *numbers*, use `paint_object`'s or `get_object_paint`'s own `bounding_box` in
their responses, not `get_object_info`'s: that one spans every instance of the object, and
matches these tools' single-instance box only when the object has one instance. Band from the box
these tools report, not from `get_object_info`. (Before v2.5.0.6 `get_object_info`'s box was also
looser under rotation: the untransformed box's corners, transformed. It is now the exact box.) A facet belongs to the band or region containing its
**centroid**, so a triangle is painted whole or not at all.

Paint is stored on the *volume*, so it applies to every instance of an object. `instance_id`
(default `0`) only decides which instance's transform your coordinates are read through; it
does not restrict which instances are painted. **Brim ears are the one exception**: they are
object-level data, not per-volume, and slicing resolves them through instance 0 only — see
`set_brim_ears` and `get_object_paint` below.

Four fields decide whether you read these responses correctly. `original_facets`, reported
**per volume** by both `paint_object` and `get_object_paint`, is that volume's own mesh
triangle count; `original_facets_total`, reported at the top level by both, is the sum over
the volumes the call addressed. (They are two names because they are two numbers: on a
single-part object they agree, on a multi-part one they do not.) `facets_selected`, reported
by `paint_object` only, counts facets the selection *covered* — including ones covered but
set to state `0` (unpainted) — so none of those is "how much of the object is painted".
`coverage_percent`, reported per state by both tools, is the honest measure: it is
area-weighted, and a paint stroke can subdivide a triangle into several leaf triangles, so a
state's `facet_count` can exceed `original_facets` and the two must never be divided one by
the other.

### paint_object
Paint an object's surface as the GUI's paint tools do: filament colours for a multi-colour print,
support enforcers and blockers, the seam, fuzzy skin, or the mask of a texture displacement layer --
per-triangle paint, the same data the paint gizmos write. To put a whole object or volume on one filament, use `set_object_filament`. Painted
support enforcers do nothing while `enable_support` is off; `next_steps` then names the
`set_object_config` call that turns it on with a `(manual)` `support_type`, for support only where
painted. A paint panel open in the app (the colour, support, seam, fuzzy skin or texture panel) is
closed, in every mode, as the user would close it, right before the write and only when the write changes
something (a refused call, or a repaint of what is there, leaves it open and takes no undo step). Closing
takes the panel's own "Leaving ..." undo step. The answer's `closed_toolbar_tool` names it.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `selection` | string | Yes (but see `depth_mm`) | `bands`, `box`, `sphere`, `all`, `visible`, `connected`, `planar`, `component` or `state` |
| `mode` | string | No | `color` (default), `support`, `seam`, `fuzzy_skin`, `texture`, `painted_modifier` |
| `depth_mm` | number | No | `painted_modifier` only: how far into the part the painted area reaches, 0 to 1000 mm (0 = through the part to its nearest unpainted surface). With a selection it is written under the paint's undo step; alone, with no selection, only the depth changes ("Change painted modifier depth") |
| `texture_layer` | integer 0-7 | `texture` | The slot of the texture displacement layer whose paint this writes. The object must have a layer in that slot. Refused with any other mode |
| `view` | object | `visible` | `{direction, vector, frame_layer}`: `direction` is a named view (`iso`, `top`, `bottom`, `front`, `back`, `left`, `right`) or `current` (the 3D view's camera now), `vector` is `[x, y, z]`, the direction the view looks along in plate axes (give one of the two); `frame_layer` (0-7) keeps only the facets inside that texture layer's projection frame |
| `volume_id` | integer | No | Part index (0-based); omit or `-1` for every model part. `painted_modifier`: the painted modifier, required |
| `instance_id` | integer | No | Whose transform reads your coordinates (default 0) |
| `axis` | string | `bands` | `x`, `y` or `z` — the plate axis the bands run along |
| `filaments` | array | `bands` + `color` | One 1-based slot per band, split evenly. `0` = unpainted |
| `bands` | array | `bands` | Explicit `[{from, to, filament\|state}]` in plate mm |
| `from` / `to` | number | No | Even-split range; defaults to the painted volumes' own extent. Ignored when explicit `bands` are given |
| `box` | object | `box` | `{min: [x,y,z], max: [x,y,z]}` in plate mm |
| `sphere` | object | `sphere` | `{center: [x,y,z], radius: n}` in plate mm |
| `seed` | object | `connected` / `planar` | `{point: [x,y,z]}` in plate mm (snapped to the nearest surface), or `{volume_id, facet}` from `pick_facet` |
| `angle` | number | No | `connected` only: stop the fill at edges sharper than this many degrees. Default 30 — the gizmo's smart-fill default |
| `plane_distance_mm` | number | No | `planar` only: how far (plate mm) a face's vertices may sit from the seed facet's plane and still be painted. 0 to 10, default 0 — the gizmo's plane offset |
| `connected_only` | boolean | No | `planar` only: paint only the parallel faces connected to the seed, the faces between them and the parallel faces they enclose. Default false — the gizmo's "Include connected faces" |
| `component` | integer | `component` | A shell id from `get_object_components`. Needs `volume_id` when the object has several parts |
| `filament` | integer | `box`/`sphere`/`all`/`connected`/`planar`/`component`/`state` + `color` | 1-based slot; `0` = unpainted |
| `match_filament` | integer | `state` + `color` | Repaint every facet now painted with this filament (`0` = the unpainted facets) |
| `match_state` | string | `state`, non-color | Repaint every facet now in this state: `none`, `enforcer`, `blocker` (`fuzzy_skin` for `enforcer` in that mode, `painted` in `texture`) |
| `state` | string | `box`/`sphere`/`all`/`visible`/`connected`/`planar`/`component`/`state`, non-color | `none`, `enforcer`, `blocker`; in `fuzzy_skin` mode, `fuzzy_skin` is also accepted as a synonym for `enforcer` (there is no `blocker`); in `texture` mode `painted` (or `enforcer`) and `none` (there is no `blocker`) |
| `replace` | boolean | No | `true` (default) discards this mode's existing paint first. `selection: state` always keeps the rest; `replace: true` is refused there |

**Notes:**
- **Texture layers.** `mode: texture` writes the mask of one texture displacement layer (`texture_layer`, its
  slot): where the layer applies is where its mask is painted (`state: painted`), and `state: none` unpaints.
  It changes the mask only; nothing reaches the print until the layers are baked into the mesh. It is one
  undo step (plus the open paint panel's own "Leaving ..." step when this call had to close one; a refused call, or a repaint of what is there, closes nothing and takes none), refused while an arrange, orient or bake runs or when the slot holds no layer. The answer
  adds `texture_layer`, `needs_bake` (some layer of the object is painted, so a bake would change the
  mesh), `plate_index` (the plate of the object's first instance, -1 on none) and, when the layer is now painted on no part, a `next_steps` entry that paints it on the whole object; while paint is unbaked, one that renders `texture_preview`.
  `get_texture_displacement` reads each layer's paint per part; `bake_texture_displacement` turns it into geometry (the answer's `next_steps` names it while paint is unbaked).
- **Painted modifiers.** `mode: painted_modifier` paints where a painted modifier (`add_volume` type
  `painted_modifier`) applies its own settings: `volume_id` names the painted modifier (required; without it
  the answer lists the object's painted modifiers, or names the `add_volume` call that adds one), and its
  paint lies on its host part's surface, which it shares. States are `painted` (or `enforcer`) and `none`.
  Every selection works; a `connected` or `planar` seed `{volume_id, facet}` from `pick_facet` names the host, and is
  taken as the painted modifier's (the same facets). Before anything is read the modifier is brought onto
  its host's current mesh, as the app does before every slice (a host repaired or reloaded since). One undo
  step "Paint Object (painted_modifier)", the depth included when given. The answer adds `volume_id`,
  `host_volume_id`, `depth_mm`, `depth_changed`, `painted_facets` and `coverage_percent` of the host's
  surface, and `next_steps` while the modifier is painted nowhere (`paint_object`) or has no settings of its
  own (`set_object_config` with its `volume_id`). A modifier whose part is no longer a part is refused with
  the app's words for it ("The part this modifier was painted on has been removed.") and the `delete_object`
  that removes it. `remap_paint` does not take this mode (one state); `selection: state` does, without
  `depth_mm`, but not from `painted` to `none`, which `clear_object_paint` does. A depth-only call (no
  `selection`) refuses a selection's own arguments (`box`, `state`, `seed`, ...), which would otherwise be
  ignored.
- **`visible`** paints the facets seen from `view`, in any mode: a facet whose normal faces the view
  (from the eye under a perspective `current` camera, along the view direction otherwise) and that no
  facet of any model part of the object hides (a ray from its centroid toward the viewer, started
  1e-4 mm off the surface). It is what the texture panel's "Project only on visible" selects. A named
  view or `vector` is orthographic; `current` is the 3D view's camera as it is now. With `frame_layer`
  a facet must also project inside that layer's frame (the layer must have a view projection through a frame).
  Only the target instance's own model parts can hide a facet: other instances and objects never do, as in the panel. `current` with the canvas not yet drawn is the default camera.
- An even split (`filaments`) is colour-only. The other three modes take explicit `bands`
  with a `state`, because alternating enforcer and blocker along an axis means nothing.
- `fuzzy_skin` has no `blocker`: `EnforcerBlockerType::FUZZY_SKIN` is an alias of `ENFORCER`.
- Bands are half-open `[from, to)`, except the one band reaching furthest along the axis,
  whose `to` is closed, so a centroid sitting exactly on the outer edge is still painted. A
  box or sphere region is inclusive on every face / at the surface (`<=`/`>=`, not `<`/`>`).
- Explicit `bands` need not tile the object and may overlap; the first match wins, and
  facets outside every band keep their previous state.
- `connected` is the GUI's smart fill: the region reachable from the seed without crossing
  an edge whose dihedral angle exceeds `angle`. It is how to paint a *feature* — a bag, a
  sleeve, a wheel — without knowing its coordinates. The response carries `seed` as
  resolved: `volume_id`, `facet`, `point`, `snap_distance_mm`, `angle`.
- `planar` is the GUI's planar fill: every face parallel to the seed facet's (the same ~0.8°
  test) whose vertices all lie within `plane_distance_mm` of its plane — so a seed on one
  cube's top paints the top of every cube at the same height, connected or not. Only faces
  facing the same way as the seed's are taken: sides and facing-away faces never.
  `connected_only: true` limits it to the parallel faces connected to the seed, the faces
  between them and the parallel faces they enclose. The response carries `seed` as resolved,
  with `plane_distance_mm` and `connected_only` in place of `angle`. Refused outside `planar`,
  naming the argument.
- A `seed: {point: [...], volume_id: N}` ignores `volume_id`: a point seed always resolves
  to the nearest surface across every part in scope, and the response's `seed.volume_id`
  reports which part actually won. Pass `{volume_id, facet}` (from `pick_facet`) instead if
  you need to name the part explicitly.
- `component` ids are per volume and deterministic for a given mesh (discovery order by
  lowest facet index).
- **On a multi-part object, `connected` and `planar` seed exactly one part — the one the seed point or
  facet resolved to.** With `replace: true` (the default), every *other* part in scope has
  its existing paint for this mode cleared, the same behaviour `box` and `sphere` selections
  have always had. Because a seed inherently touches one part, this is the common case for
  `connected`, not a corner case: pass `replace: false` to paint on top instead of resetting
  the rest of the object.
- If the scene changes while the fill is being computed (an object added, removed, or moved,
  or a mesh replaced), the call fails with a message that says the scene changed and asks you
  to retry — this is a retry signal, not a rejected request; the selection was never applied.
  With `replace: false` the same applies to the paint itself: the new facets are computed on
  top of the paint the volume carried when the call started, so if that paint is edited (in
  the gizmo, or by another call) while the fill runs, the call is refused rather than writing
  a result that would silently drop the edit. `replace: true` has no base to lose and is never
  refused for this reason — it discards this mode's paint by definition.
- On meshes of millions of facets the geometry takes seconds to minutes. It runs off the GUI
  thread, so other tools keep answering meanwhile, but the bridge's `ORCAMCP_TIMEOUT`
  (default 120 s) may need raising for the paint call itself.
- Painted supports need `enable_support: true`; painted fuzzy skin needs `fuzzy_skin` set to
  something other than `disabled_fuzzy` (the default). The response says so in
  `info_messages` when they are not.
- Filament slots above 32 cannot be painted — a facet state stops at
  `EnforcerBlockerType::ExtruderMax`. Use `set_object_filament` for those.
- `state` repaints by what is already painted, not by where: every facet now in
  `match_filament` (or `match_state`) takes `filament` (or `state`), and nothing else changes.
  It works on the leaf triangles a gizmo split, so a split facet keeps exactly its parts that were
  in the matched state. It is `remap_paint` with a one-entry mapping, and answers in
  `remap_paint`'s shape (`mapping`, `facets_before`, `facets_after`, per-volume `before` / `after`),
  plus `selection: "state"`.

**Example — find a feature by eye, then fill it:**
```json
render_plate_view {"plate_index": 0, "views": [{"camera_position": [300, -200, 150], "target": [155, 155, 30]}]}
→ {"images": [{"file_path": "...", "camera": {...}}]}
// read the image, pick a pixel on the feature you want painted
pick_facet    {"object_id": 0, "pixel": [212, 134], "camera": {...}}
→ {"volume_id": 0, "facet": 1180231, "point": [129.4, 141.9, 68.2], "normal": [...], ...}
paint_object  {"object_id": 0, "selection": "connected",
               "seed": {"point": [129.4, 141.9, 68.2]}, "filament": 16}
```
A seed given directly in plate mm works the same way without a render:
```json
pick_facet    {"object_id": 0, "point": [129.5, 144, 68]}
→ {"volume_id": 0, "facet": 1180231, "point": [129.4, 141.9, 68.2], ...}
paint_object  {"object_id": 0, "selection": "connected", "seed": {"point": [129.4, 141.9, 68.2]}, "filament": 16}
```
The same seed with `planar` paints every face of the seeded part parallel to the seed facet's
within `plane_distance_mm` of its plane — all the tops at that height, however many shells the
part holds:
```json
paint_object  {"object_id": 0, "selection": "planar", "seed": {"point": [129.4, 141.9, 68.2]},
               "plane_distance_mm": 0.2, "filament": 16}
```

**Example — 14 even bands along Y across mixed slots 5-18:**
```json
{"object_id": 0, "selection": "bands", "axis": "y",
 "filaments": [5,6,7,8,9,10,11,12,13,14,15,16,17,18]}
```

**Example — everything painted with filament 1 becomes filament 3:**
```json
{"object_id": 0, "selection": "state", "match_filament": 1, "filament": 3}
```

**Example — support enforcers under a Z height:**
```json
{"object_id": 0, "mode": "support", "selection": "bands", "axis": "z",
 "bands": [{"from": 0, "to": 12, "state": "enforcer"}]}
```

**Response includes:** `mode`, `selection`, `closed_toolbar_tool` (when a paint panel was open and
was closed first), `coordinate_frame` (always `"plate"`),
`bounding_box` (the plate-frame box of exactly the volumes this call addressed, for
`instance_id` — the same field name and shape `get_object_paint` reports; band from this,
not from `get_object_info`'s), `instance_id`, `replace`, `annotation_changed`,
`original_facets_total` (summed over the volumes this call addressed), `facets_selected`
(facets the selection covered, including ones set to state `0` — not "how much is painted"),
`facets_unassigned`, `info_messages`, `active_warnings`, and `volumes` — one entry per volume
this call addressed, in the shape all three painting tools that report `volumes` agree on:
`volume_id`, `name`, `original_facets` (that volume's own triangle count), a plate-frame
`bounding_box`, and `modes` (an object keyed by mode name, each value the same
`{state, label, filament, facet_count, coverage_percent}` list `get_object_paint` reports).
Here `modes` carries only the one mode this call painted — painting `color` proves nothing
about `support`, `seam` or `fuzzy_skin`, so the other three are left out rather than
fabricated — but `modes.<mode>` reads the same way every other painting tool's does. For
`selection: bands` only: `axis`, `axis_range`, and per-band `from`, `to`, `state`, `label`,
`filament`, `facet_count`. `selection: connected` / `planar` only: `seed` — the resolved
`{volume_id, facet, point, snap_distance_mm}` the fill actually started from, with `angle` for
`connected` and `plane_distance_mm` and `connected_only` for `planar`, so a point seed's snap and
the part it landed on are both visible without a second call.
`info_messages` also flags when a `bands` call left facets outside every band, the usual
symptom of banding from too wide a range.

---

### remap_paint
Renumber an object's painted filaments in one step. Every facet painted with an old filament
takes the new one, all at once: `{"1": 2, "2": 3, "3": 4}` moves 1 to 2, 2 to 3 and 3 to 4 —
never 1 on to 3. That frees slot 1, for a support filament say, on a model whose colours an
exporter numbered 1 to 3.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `mapping` | object | Yes | Old filament → new filament, e.g. `{"1": 2, "2": 3, "3": 4}` |
| `volume_id` | integer | No | Part index (0-based); omit or `-1` for every model part |
| `mode` | string | No | `color` (the default) or `texture`. For support, seam or fuzzy-skin states use `paint_object`'s `selection: state` |
| `texture_layer` | integer | with `mode: texture` | The slot (0-7) of the texture layer whose mask is renumbered; the layer must exist. Texture states are `0` unpainted and `1` painted; `{"0": 1, "1": 0}` inverts the layer. A mapping that only sends `1` to `0` is refused (it leaves split facets in the mask): `clear_object_paint` erases a layer's paint. Reordering layers is `set_texture_displacement`, action `move`. An open paint panel is closed first (`closed_toolbar_tool`), only when the mask changes |

- Filaments the mapping does not list keep their facets; two mapped to one merge.
- `0` means unpainted: as a key it paints the bare facets, as a value it unpaints.
- A new filament must be an existing slot (`get_filaments`) and at most 32. An old one may be any
  state a facet holds, so a stale one left by an import can be moved off.
- One undo step for every part, even when several change. A call that changes nothing makes no
  undo entry (`annotation_changed: false`).
- Unpainted facets print with the part's own filament, which `remap_paint` leaves as it is. When
  the mapping moves that filament, `notes` names the call that moves them too.

**Example:**
```json
{"object_id": 0, "mapping": {"1": 2, "2": 3, "3": 4}}
```

**Returns:**
```json
{
  "status": "success",
  "object_id": 0,
  "object_name": "figurine",
  "mode": "color",
  "mapping": {"1": 2, "2": 3, "3": 4},
  "annotation_changed": true,
  "facets_before": {"0": 120, "1": 5400, "2": 3100, "3": 880},
  "facets_after": {"0": 120, "2": 5400, "3": 3100, "4": 880},
  "volumes": [{"volume_id": 0, "name": "figurine", "before": [...], "after": [...]}],
  "notes": ["volume 0: 120 unpainted facets still print with filament 1, the part's own; call set_object_filament {object_id: 0, filament: 2} to move them too"]
}
```
`before` and `after` are `get_object_paint`'s per-state list: `state`, `label`, `filament`,
`facet_count`, `coverage_percent`. Facet counts count leaf triangles, so a facet a gizmo split
counts once per piece.

---

### get_object_paint
Read back what is painted, plus the object's brim ears.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `volume_id` | integer | No | Part index (0-based); omit or `-1` for every part |
| `instance_id` | integer | No | Whose transform reports plate coordinates for paint (default 0). Brim ears always report through instance 0 regardless — see below |
| `mode` | string | No | Report one mode (`color`, `support`, `seam`, `fuzzy_skin`, `texture`, `painted_modifier`); omit for the four paint modes and the texture layers. `painted_modifier` reports the object's painted modifiers (one with `volume_id`): each with `host_volume_id`, `depth_mm`, `painted_facets`, `coverage_percent` of its host's surface and `settings`; an object with none answers `volumes: []` and a `next_steps` to `add_volume` |
| `texture_layer` | integer | No | With `mode: texture`: one layer slot (0-7); omit for every layer of the object's stack |

**Response includes:** the object's plate-frame `bounding_box` and `original_facets_total`,
then `volumes` — one entry per volume, in the shape all three painting tools that report
`volumes` agree on: `volume_id`, `name`, `original_facets` (that volume's own triangle
count), a plate-frame `bounding_box`, and `modes`, an object keyed by mode name (all four,
or just the requested one), each value a list of
`{state, label, filament, facet_count, coverage_percent}` (state `0`, unpainted, is
included). `coverage_percent` is area-weighted, not facet-count-weighted,
because a facet an earlier gizmo stroke subdivided would otherwise count the same as a whole
face. Brim ears are reported through instance 0 regardless of the requested `instance_id` —
`Brim.cpp` resolves stored points through instance 0 only, so any other frame would silently
misplace the ear — and the response says so explicitly with `brim_ears_instance_id: 0`.

Texture displacement masks are reported per volume under `texture`: `{layers: [{layer, painted_facets, coverage_percent, stale}]}` (`stale` only when true: the mask points at facets the mesh no longer has). With `mode: texture` that is all `modes` leaves empty; without `mode`, `texture` lists the layers of the object's stack beside the four modes. The object's `get_texture_displacement` reports the same paint with the layers' settings.

---

### clear_object_paint
Reset an annotation, the equivalent of the gizmo's "Remove all".

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `volume_id` | integer | No | Part index (0-based); omit or `-1` for every part |
| `mode` | string | No | Which annotation; omit to clear the four paint modes (texture masks and painted modifiers' areas stay). `painted_modifier` clears the painted area of the painted modifiers (one with `volume_id`): the volumes, their depth and settings stay; one undo step "Clear Object Paint (painted_modifier)". In any mode, a paint panel open on the object is closed first when something will be cleared, or its next stroke would write the old paint back |
| `texture_layer` | integer | No | With `mode: texture`: clear this slot's mask (0-7); omit to clear all eight. The layers stay. A texture panel open on the object is closed first, so strokes it has not written back are cleared too; that close is the panel's own undo step, taken even when nothing is left to clear |

There is no `instance_id`: paint lives on the volume and every instance shares it, so
clearing itself is instance-independent. The response's `bounding_box` still needs *some*
instance to read plate coordinates through, so — with no `instance_id` to pick one — it is
always instance 0's, the same convention `set_brim_ears` uses. What this tool gives you over
`paint_object` is clearing **all four** annotations in one call, and not having to name a
selection. (Painting every facet with state `none` ends in the same stored data —
`TriangleSelector::serialize` stores a triangle only when it is split or not `NONE`, so an
all-`none` paint serialises to nothing at all.)

A call that clears nothing takes no undo snapshot and leaves the project's dirty state
alone, so an undo after it steps back past this call, not onto it.

**Response includes:** `volumes` — one entry per volume this call addressed, in the shape
all three painting tools that report `volumes` agree on: `volume_id`, `name`,
`original_facets`, a plate-frame `bounding_box` (instance 0's, see above), and `modes` (an
object keyed by mode name, for the mode(s) this call cleared, each value the same
`{state, label, filament, facet_count, coverage_percent}` list `get_object_paint` reports —
read *after* the clear, so it shows the result rather than requiring a second
`get_object_paint` call to confirm it); `cleared` (one entry per mode: `mode`,
`volumes_cleared`, `cleared_volume_ids` — a subset reference back into `volumes` by id, not
a second listing of the volumes themselves; a texture entry also has `texture_layer`); `texture` per volume after a texture clear, as `get_object_paint` reports it; `annotation_changed`; `closed_toolbar_tool` (a texture clear closes an open paint panel first, only when a mask changes); `info_messages` (only
when nothing was cleared); `active_warnings`.

---

### set_brim_ears
Place the small brim tabs at chosen points. Brim ears are **not** facet paint — they are
`BrimPoints` on the `ModelObject`, which is why they are a separate tool.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based). No `volume_id`: ears are object-level, and the object need not have a model part |
| `points` | array | Yes | `[{x, y, radius?}]` in plate mm. An empty array removes every ear, when `append` is left `false`. A point may also carry `z`, which is ignored, so the `brim_ears` a response lists can be sent back as they are |
| `radius` | number | No | Default ear radius for points without one (default 5.0 mm, range 0.1-100) |
| `append` | boolean | No | `false` (default) replaces the object's ears; `true` adds to them |
| `instance_id` | integer | No | Must be `0` (the default) — `set_brim_ears` rejects any other value |

Only `x` and `y` matter: an ear always sits on the underside of the object. Ears produce
brim only when `brim_type` is `painted`; the response says so in `info_messages` when it
is not.

No tool removes or moves a single ear. To edit them, take the `brim_ears` this tool or
`get_object_paint` returned, change the list, and send it back as `points` with `append` left
`false`; their `z` is accepted and ignored.

Brim ears are object-level data, not per-instance: `Brim.cpp` resolves stored ears through
instance 0 only when slicing, so writing through any other instance's frame would store a
point that prints somewhere else than this call's own response would suggest. Rather than
accept that with a caveat, `instance_id != 0` is rejected outright.

Positions are plate millimetres, the same frame `get_object_info` reports its `bounding_box`
in — but for the numbers, use *this* response's own `bounding_box` (or `get_object_paint`'s),
not `get_object_info`'s: that one spans every instance of the object, and matches this tool's
only when the object has one instance. This one is always instance 0's, the same instance brim
ears themselves resolve through.

**Response includes:** `object_id`, `coordinate_frame` (`"plate"`), `instance_id` (always
`0`), `bounding_box` (the object's model-part footprint through instance 0, same field name
and shape `paint_object` and `get_object_paint` use), `brim_ear_count`, `brim_ears`
(`{x, y, z, radius}` per ear, in plate mm), `info_messages`, `active_warnings`.

---

### get_object_components
Find loose parts, stray shells and mesh fragments: the connected shells of each **model part**'s mesh — the pieces `paint_object
{selection: "component"}` can paint individually. A generated or assembled model often has a
feature (a bag, a wheel) as its own shell.

Parts only. Modifiers, negative volumes and support blockers are not listed, so this is not a census
of the object's volumes and its `volume_id`s are not contiguous when the object has any of those.
`get_object_info`'s `volumes` lists every volume with its type and filament.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `volume_id` | integer | No | Part index (0-based); omit or `-1` for every part |
| `instance_id` | integer | No | Whose transform defines plate coordinates (default 0) |

**Response includes:** `coordinate_frame` (`"plate"`), `instance_id`, and `volumes` — one
entry per volume, each `{volume_id, name, original_facets, bounding_box, component_count,
components}`, where `bounding_box` is that volume's own plate-frame box and each component is
`{component, facet_count, area_mm2, bounding_box}`, most facets first. Component ids are stable
for a given mesh (discovery order by lowest facet index), so
`paint_object {selection: "component", component: <id>, volume_id}` reliably paints exactly
that shell. On a mesh of millions of facets this takes seconds; it runs off the GUI thread,
so other tools keep answering meanwhile.

---

### pick_facet
Turn a point, a ray, or a pixel of a render into the facet it lands on.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `volume_id` | integer | No | Restrict to one part; omit or `-1` to search every part |
| `instance_id` | integer | No | Whose transform defines plate coordinates (default 0) |
| `point` | array | one of three | `[x, y, z]` plate mm; the nearest surface point is picked |
| `ray` | object | one of three | `{origin: [x,y,z], direction: [x,y,z]}` plate mm; first hit along the ray |
| `pixel` | array | one of three | `[u, v]` in a render's pixels, `(0,0)` top-left; needs `camera` |
| `camera` | object | with `pixel` | The `camera` object a `render_plate_view` view returned, unchanged |
| `include_component` | boolean | No | Also report the shell id (default `false`; costs a pass over the mesh) |

Give exactly one of `point`, `ray`, or `pixel` (+ `camera`).

**Response includes:** `volume_id`, `volume_name`, `facet`, `point` (plate mm, on the
surface), `normal` (unit vector, plate frame), `distance_mm` (from the query point or ray
origin), `query` (which of `point`/`ray`/`pixel` was used), `coordinate_frame` (`"plate"`),
`instance_id`; `texture_layers` (the slots of the texture displacement layers whose mask paints part or all of the picked facet, from the facet's own leaf states; stale and all-unpainted masks are left out; empty when none); with `include_component`: `component` (the shell id) and `component_count`.

The loop this closes: `render_plate_view` → read the image → `pick_facet {pixel, camera}` →
`paint_object {selection: "connected", seed: {point}}`.

---

## Texture Displacement Tools

A texture displacement **layer** is one image (a height map, or a colour image whose luminance is the height) with
the settings that place it on a surface: depth, tile size, rotation, projection, blend. An object holds up to eight,
combined in **slot** order (slot 0..7, assigned once; the lowest is the base layer, always Add). The stack belongs
to the object: it is kept on its first model part. Where a layer applies is its **mask**: paint, one mask per layer
per model part (`paint_object` with `mode: texture`). **Nothing reaches the print until the layers are baked into
the mesh**, so a layer and its paint are a plan until then. A texture is chosen by its **id** from
`get_texture_library`.

### get_texture_library
The textures a layer can use, as the panel's picker lists them: built-in, imported into this data folder's
`textures/displacement` folder, and those of installed texture packs. Changes nothing.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `source` | string | No | `builtin`, `user` or `pack`: list only that source (`counts` always covers the whole library) |

**Response:** `textures` (each `id`, `name`, `source`, `pack` for a pack texture, `file`, `path`, `color`), `counts`
(`builtin`, `user`, `pack`), `shown`, `user_folder`.

An id is `builtin/Bark.png`, `user/My bricks.png`, `pack/<pack name>/<file name>`; two textures with one id are told
apart with ` #2`. A name alone works where only one texture has it. `color` is `true` for a texture with colours a
layer can print with filaments (6 of the 44 built-in textures), `false` for grayscale, `null` when the file is not a
PNG that is read directly (a jpg in the user folder).

### delete_user_texture
Delete a texture from the user's library. Only a texture that was imported (`source: user`) can go; a built-in or
pack texture is refused. Layers using it keep their image (they hold it themselves and a saved project stores it);
the answer lists them in `still_used_by`. A file delete, not an undo step.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `texture` | string | Yes | The texture's id from `get_texture_library` |

**Response:** `deleted` (`texture`, `name`, `path`), `still_used_by` (`[{object_id, layer}]`), `note` when it is
not empty.

### get_texture_displacement
Read an object's texture displacement layers, in slot order, as `set_texture_displacement` takes them. Changes
nothing.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based); the layers belong to the object |
| `volume_id` | integer | No | Show the paint of this model part only (a volume index from `get_object_info`); a part that is not a model part is refused |

**Response:** `layers` (each: `layer` the slot, `position` in slot order, `base` for the lowest, `image`
`{texture (the id, null for an image only the project holds), name, source, path}`, `color_capable`, every setting
`set_texture_displacement` takes, `view_axes` for a view projection, `unwrap` for an unwrap projection, `paint` per model
part `{volume_id, name, painted, stale, painted_facets, coverage_percent}`, `painted`, `inactive_settings`, `warnings`),
`free_layers` (an object holds 8), `stack_options` (the bake's settings, as `bake_texture_displacement` takes them), `recommended_resolution_mm` (half the texture's finest common feature on the part, at least 0.05 mm, null when it has none; outside `stack_options`, which is accepted back as arguments) and `resolution_warning` when the resolution in force (the stack's, or the automatic one) would alias it,
`needs_bake` (some layer is painted on some part, so a bake would change the mesh), `stack_volume_id` (the model
part that owns the layers), `ignored_stacks` (layers kept on other parts, which nothing applies), `parts` (the model
parts whose paint `paint_object` addresses), `plate_index` (the plate of the object's first instance, -1 on none) and `next_steps` (paint the first layer that is painted nowhere; render `texture_preview` while paint is unbaked).
`volume_id` limits `paint` only: `needs_bake` and the next step read every part. A mask that no longer fits its mesh
is `stale` and counts as unpainted.

```json
{"object_id": 0}
{"object_id": 0, "volume_id": 1}
```

### set_texture_displacement
Add, edit, move or remove one layer of an object's stack, as the texture displacement panel does. Each layer applies
where `paint_object` (`mode: texture`, `texture_layer`) paints it, and nothing reaches the print until the layers are
baked into the mesh. One undo step per call that changes something; a call that changes nothing answers
`changed: false` and takes none. Refused while an arrange, orient or bake runs, or the app's own mesh repair. When the
call changes something, an open paint or texture panel is closed first, right before the undo step
(`closed_toolbar_tool`).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based); the layers belong to the object |
| `action` | string | Yes | `add` (first free slot), `edit` (the layer in slot `layer`), `remove` (the layer and its paint), `move` (to `to_position`) |
| `layer` | integer 0..7 | edit, remove, move | The layer's slot. `add` takes none |
| `to_position` | integer | move | 0-based position in slot order. A move swaps slots, so the layer may end in another slot: `layer` in the answer |
| `texture` | string | No | A texture id from `get_texture_library`. `add` without a texture or `file_path` takes the library's first |
| `file_path` | string | No | An image (png, jpg, bmp) to import into the library; an identical image already there is reused. `imported_texture.reused` says which |
| `depth_mm` | number 0.01..10 | No | Displacement along the surface normal |
| `tile_size_mm` | number 0.2..200 | No | Size of one tile |
| `rotation_deg` | number 0..360 | No | |
| `midlevel` | number 0..10 | No | The height that does not move the surface |
| `smoothing` | number 0..1 | No | Blur of the height map |
| `edge_fade_amount` | number 0.02..1 | No | How far `edge_fade` reaches in |
| `offset` | [u, v] | No | Placement in texture repeats |
| `invert`, `edge_fade`, `tile`, `color` | boolean | No | `color` needs a texture with colours |
| `tile_method` | string | No | `repeat`, `mirrored_repeat` |
| `projection` | string | No | `triplanar`, `cylindrical`, `spherical`, `unwrap`, `view`, `model_uv` (only a part with a UV channel) |
| `blend` | string | No | `add`, `override`, `subtract`, `multiply`, `divide` |
| `view_direction` | string | No | With `projection: view`: a named view, or `current` (the 3D view's camera now). Choosing `view` without one captures `current` |
| `view_axes` | object | No | With `projection: view`: `{right, up}` in plate axes, as a layer reports them. Not with `view_direction` |
| `projection_frame` | object / false | No | Project once through a rectangle: `{view or right+up, center (default: the object's centre), width_mm, height_mm}`, tiling off; also paints the layer where the frame sees the surface (`facets_painted`, in the same undo step). `false` clears it. Not with `view_direction`, `view_axes` or a projection other than `view` |
| `adjust_image` | object | No | `{brightness, contrast, sharpness, blur, hue_deg}`: saves an adjusted copy into the library and uses it |
| `color_mix`, `color_mix_count`, `color_denoise` | boolean / integer | No | Stack-wide colour options |

**Refused before anything changes:** a value outside the panel's range, an unknown texture or action, a missing
file, a layer slot with no layer, `add` with all 8 slots used, `color` on a grayscale texture, `model_uv` without a UV
channel, `view_direction` / `view_axes` with another projection, `adjust_image` on a layer with no image.

**Stored but not active** (listed in the layer's `inactive_settings`): tile size under `model_uv`, blend on the base
layer, edge fade amount with fade off, tile method with tile off, colour options with no layer colouring, placement
under a projection frame.

**Response:** `changed`, `action`, `object_id`, `layer` (the layer's whole state: image, settings, `view_axes`,
`paint` per part, `painted`, `inactive_settings`, `warnings`; for `remove`, `removed_layer` instead), `stack_options`,
`imported_texture` (`texture`, `name`, `path`, `reused`) when a file or an adjusted copy went to the library (with `adjust_image` only the adjusted copy is kept; an image over 8192 px a side is refused),
`facets_painted` when a frame was set,
`needs_bake` (some layer is painted), `plate_index`, `next_steps` (paint a layer that is painted nowhere; render `texture_preview` while paint is unbaked).

```json
{"object_id": 0, "action": "add", "texture": "builtin/Knurl.png", "depth_mm": 0.4}
{"object_id": 0, "action": "add", "file_path": "/Users/me/bricks.png", "color": true}
{"object_id": 0, "action": "edit", "layer": 0, "projection": "view", "view_direction": "top"}
{"object_id": 0, "action": "edit", "layer": 0, "projection_frame": {"view": "front", "width_mm": 40, "height_mm": 30}}
{"object_id": 0, "action": "move", "layer": 0, "to_position": 1}
{"object_id": 0, "action": "edit", "layer": 0, "adjust_image": {"contrast": 0.3}}
{"object_id": 0, "action": "remove", "layer": 1}
```

### get_texture_unwrap
Read the unwrap of a texture layer whose projection is `unwrap`, as the texture panel's UV pane shows it: the layer's
painted patch on the object's first model part (the part that owns the layers) cut into charts (islands) along the
seams and the seam angle (once the layer has any seam, only the seams cut), each flattened to its true size in mm. Changes nothing. Refused for a layer that is not an
unwrap, a mask that no longer fits its mesh, or a layer painted nowhere on that part.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `object_id` | integer | Yes | Object index (0-based) |
| `layer` | integer 0..7 | Yes | The layer's slot |
| `include_vertices` | boolean | No | Also list every unwrapped vertex, up to 20000 (`truncated` says so) |

**Response:** `chart_count`, `vertex_count`, `triangle_count`, `seam_angle_deg`, `auto_connect_islands`, `seams`
(`[[vertex, vertex]]`, mesh vertices of the owner part), `islands` (each `chart`, `area_mm2`, `centroid`,
`bounding_box {min, max}` in the unwrap's mm, `offset`, `rotation_deg`, `scale`, `group` (charts of one group move
together), `neighbours` (charts sharing a mesh edge)), `uv_edits` (`[{vertex, uv}]`, unwrapped vertices; edits stored by
mesh vertex are `mesh_vertex_uv_edits`), `vertices` (`vertex`, `source_vertex`, `chart`, `uv`), `unwrap_id`, `islands_truncated` (at most 5000 islands are listed), `note`. Chart and vertex
numbers hold only until the paint, the mesh or the seams change; `unwrap_id` names this unwrap, and `set_texture_unwrap` given it refuses numbers of another. The panel always packs
islands with no gap, so there is no padding setting.

### set_texture_unwrap
Edit the unwrap of an `unwrap` layer as the UV pane does, in its order: settings, seams, a new unwrap when seams or
the angle changed, layout, island placement, join, unjoin, average scale, vertex edits. Chart and vertex numbers
name the unwrap as `get_texture_unwrap` reports it before the call, so **a call that changes seams or the seam angle
takes no island or vertex edit**: send those in a second call. One undo step, named as the pane names the edit when
the call makes one kind of edit (`Mark texture seam`, `Mark texture seam path`, `Cut texture island`, `Join texture
island`, `Unjoin texture island`, `Average island scale`, `Clear texture seams`, `Clear texture UV edits`, `Move
texture island`, `Edit texture UV`), else `Texture displacement editing`; none for a call that changes nothing
(`changed: false`). An open paint or texture panel is closed first, only when the call changes something. Refused
while an arrange, orient or bake runs or the app's own mesh repair.

**Parameters** (all but `object_id` and `layer` optional):
| Parameter | Type | Description |
|-----------|------|-------------|
| `object_id`, `layer` | integer | The object and the unwrap layer's slot |
| `unwrap_id` | string | The id `get_texture_unwrap` gave: `join`, `unjoin`, `islands`, `cut_islands` and `uv_edits` are refused when the unwrap is another (read it again). Without it they are taken as they are |
| `seam_angle_deg` | number 5..90 | Edges sharper than this cut islands apart, as long as the layer has no seam: with any seam, only seams cut (the panel's rule) |
| `auto_connect_islands` | boolean | Lay islands out as a connected net; turning it on does so now |
| `add_seams`, `remove_seams` | `[[v, v]]` | Mesh edges (vertices of the owner part's mesh); a pair that is no mesh edge is refused for `add_seams` |
| `seam_paths` | `[{from: [x,y,z], to: [x,y,z]}]` | Shortest path over mesh edges between the vertices nearest the two plate-mm points (`seam_paths_snapped` says which) |
| `clear_seams` | boolean | Remove every seam first |
| `cut_islands` | `[chart]` | Cut each chart in two across its longest axis |
| `relayout` | boolean | Lay the islands out as a connected net again (hand placements go) |
| `islands` | `[{chart, offset?, rotation_deg?, scale?}]` | Set a chart's own placement (unwrap mm; scale 0.001..1000). Only the fields given change; a placement that moves only `offset` carries the chart's join group (charts the call does not name), as dragging an island in the pane does. An entry of `get_texture_unwrap`'s `islands` is accepted as it is |
| `join` | `[{chart, to?}]` | Unfold a chart against a neighbour it shares an edge with (default: the nearest) and group the two |
| `unjoin` | `[chart]` | Back to the chart's own packed place, out of its group |
| `average_scale` | boolean | Every island takes the mean scale |
| `clear_uv_edits` | boolean | Drop every vertex edit (runs before `uv_edits`) |
| `uv_edits` | `[{vertex, uv: [u, v]}]` | Move an unwrapped vertex to a place in the unwrap's mm, before its island's placement |

When the seams or the angle changed, the unwrap is made anew: charts are renumbered (`charts_renumbered`) and the
islands are laid out as a net if the layer connects islands, as the pane's Unwrap does; joins and vertex edits made
before still name the old numbers (`notes`).

**Response:** `changed`, `charts_renumbered`, the unwrap as `get_texture_unwrap` gives it, `seam_paths_snapped`,
`notes`, `closed_toolbar_tool`.

```json
{"object_id": 0, "layer": 1, "seam_paths": [{"from": [0, 0, 0], "to": [10, 10, 10]}]}
{"object_id": 0, "layer": 1, "cut_islands": [0]}
{"object_id": 0, "layer": 1, "join": [{"chart": 2, "to": 0}]}
{"object_id": 0, "layer": 1, "islands": [{"chart": 2, "offset": [12, 0], "rotation_deg": 90}]}
```

### bake_texture_displacement
Turn an object's painted texture layers into real geometry, as the texture panel's Bake does, on every painted model
part. Each part's mesh is rebuilt with the relief (classic pipeline: remeshed and refined first, then displaced); its
other paint (supports, seams, colour, fuzzy skin) is carried across; a colouring layer's colours are written as colour
paint, adding mixed filament slots when its mixes need them; the baked layers' paint is cleared and the layers kept;
the object is dropped onto the bed. One undo step. The mixed filament slots a colour bake adds are not undone with it
(slot changes are no undo step): `undo_warning` says so, and `delete_mixed_filament` removes one.

The classic pipeline runs as the panel's Standard Bake does: the preparation is planned and applied first (opening the one undo step), then the bake is read from the model as the preparation left it, planned and applied into that step. A bake that then fails or moves nothing leaves the preparation applied (`preparation_applied: true`; undo reverts it). A plan that ends past the call's wait is never applied.

It follows `repair_mesh`: the model is read on the main thread, the bake runs on copies on the HTTP thread, and the
result is applied on the main thread only if the object is still as it was read (otherwise: "changed in the app during
the bake, so nothing was changed: call again"). It runs in the call's wait (a little under the bridge's
`ORCAMCP_TIMEOUT`); past it nothing changes and the answer is an error with `timed_out: true`. An open toolbar tool
(the texture panel included) is closed right before the change, only when the bake will change something; paint it
held is then read again (the bake is planned once more when closing changed what it read) and `closed_toolbar_tool`
names it. Refused while a slice, export, upload, arrange or orient runs, the app's own bake or repair runs, the object
has no layer with an image, or nothing is painted. A bake that moves no vertex changes nothing and says so.

| Argument | Type | Description |
|----------|------|-------------|
| `object_id` | integer | Object index (required) |
| `pipeline` | `default` / `classic` | (`resolution_mm` and `budget_k` under classic, `classic_budget_k` under default, are reported in `inactive_settings`, not used.) `default` refines, displaces and simplifies in one run; `classic` remeshes (1 mm) and refines first (`classic_budget_k`), then moves the existing vertices. Left out: the stack's |
| `resolution_mm` | number / null | Default pipeline: refinement edge length, 0.02..2 mm; `0` or `null` is automatic. Left out: the stack's |
| `budget_k` | integer / null | Default pipeline: triangle budget in thousands, 0..4000 (0 skips simplification); `-1` or `null` is automatic. Left out: the stack's |
| `classic_budget_k` | integer | Classic pipeline: the subdivision budget, 10..2000 (default 750). Not stored |
| `displace_border` | boolean | Let the relief run to the painted area's edge. Left out: true (the Standard bake) |
| `smooth` | `{enabled, strength, passes, ignore_outer_ring}` | Relax the result: `strength` 1..100 percent, `passes` 1..10. Left out: off (the Standard bake) |
| `color_mix`, `color_mix_count`, `color_denoise` | boolean, 1..32, 0..6 | The stack-wide colour options, as `get_texture_displacement` reports them |
| `include_preview` | boolean | Add a turntable preview of the result |

The options the bake used are stored into the stack, as the panel's controls store them. `get_texture_displacement`'s
`stack_options` are accepted back as the arguments as they are.

**Response:** `changed`, `object_id`, `pipeline`, `options` (the stack's now), `parts` (`volume_id`, `name`,
`facets_before`, `facets_after`, `baked`, `colored`), `unmoved_parts` (volume ids the bake did not move: their paint is
kept), `mixed_filaments` (`slot` 1-based, `created`), `filaments_added`, `budget_limited` (`needed`, `kept` triangles
when the budget cut detail, else null), `needs_bake` (paint is left), `undo_warning`, the object's placement,
`closed_toolbar_tool`, `active_warnings`, the preview, and `next_steps` (`slice_all`; `get_filaments` after new
mixed slots; when `budget_limited`, `prepare_texture_mesh` (adaptive subdivide to the resolution used) and
`bake_texture_displacement` again with a larger `budget_k`), `inactive_settings`, `bake_warnings` (when
`budget_limited`: kept/needed triangles, thinned detail and bands where long input triangles were split; and, when the
resolution used is coarser than half the texture's finest common feature on the part (run lengths between crossings of the
height map's mean level, in mm through the layer's tile size, or a model UV's area ratio; at least 0.05 mm), that the texture will alias, with `recommended_resolution_mm`).

```json
{"object_id": 0}
{"object_id": 0, "resolution_mm": 0.15, "budget_k": 1500, "include_preview": true}
{"object_id": 0, "pipeline": "classic", "classic_budget_k": 500}
```

### prepare_texture_mesh
Get an object's mesh ready for texture displacement, as the texture panel's Pro mode tools do. Same threading,
refusals and closing of an open tool as `bake_texture_displacement`; one undo step named as the panel names it
(Remesh model / Adaptive subdivide / Subdivide model for texture displacement, Smooth texture displacement); a
call with nothing to change answers `changed: false` with the panel's words.

| `operation` | What it does | Arguments |
|-------------|--------------|-----------|
| `remesh` | Rebuilds every model part with triangles near `target_edge_mm` (CGAL isotropic remesh); the painted area is carried onto the new triangles (`texture_paint: kept`); refused paint loss answers the panel's words and changes nothing | `target_edge_mm` 0.1..20 (default: the first part's mean edge), `keep_sharp_edges` (true), `sharp_angle_deg` 5..90 (40) |
| `subdivide` | `adaptive` (default): refines the painted area only (`texture_paint: kept`); refused when nothing is painted. `adaptive: false`: splits every triangle of every part in four, `steps` times, and drops the texture paint (`texture_paint: dropped`); above 1 million triangles after the split it is refused (the paint is remapped on the main thread) | adaptive: `max_edge_mm` 0.001..20 (default: half the first part's mean edge), `follow_texture` (false), `detail_mm` 0.001..1 (0.05) and `min_edge_mm` 0.001..20 (0.1) (with follow_texture), `edge_detail_mm` 0..5 (0.4), `color_detail_mm` 0..5 (0.3; used when a layer colours), `budget_k` 10..2000 (750). uniform: `steps` 1..5 (required) |
| `smooth` | Relaxes the first part's painted vertices with the stack's smoothing; the given values are stored in the stack. Runs on the main thread (linear work), so a part of more than 1 million triangles is refused; an open panel is closed first (its own undo step), once | `strength` 1..100 percent, `passes` 1..10, `ignore_outer_ring` (the stack's) |

An argument of another operation is refused. **Response:** `changed`, `object_id`, `operation`, `parts` (`volume_id`,
`name`, `facets_before`, `facets_after`), `texture_paint`, the object's placement, `needs_bake`, `message` (nothing to
change), `closed_toolbar_tool`, `next_steps` (`bake_texture_displacement` while paint is unbaked).

```json
{"object_id": 0, "operation": "remesh", "target_edge_mm": 0.8}
{"object_id": 0, "operation": "subdivide", "max_edge_mm": 0.4, "budget_k": 500}
{"object_id": 0, "operation": "subdivide", "adaptive": false, "steps": 2}
{"object_id": 0, "operation": "smooth", "strength": 30, "passes": 2}
```

---

## Printer Tools

### get_printers
List available printers.

**Parameters:** None

**Returns:**
```json
{
  "current_print_host": {"name": "C5P", "type": "printer_preset_host", "print_host": "10.0.0.100",
                         "host_type": "flashforge", "is_current": true, "last_status_age_s": 4},
  "local_printers": [...],
  "cloud_printers": [...],
  "physical_printers": [...],
  "total_count": 3
}
```
`local_printers[].is_online` is the device list's own flag, set to true when a device is added; it is
**not** a live check. For a Flashforge print host, `current_print_host.last_status_age_s` is how many
seconds ago the printer last answered a status read from anywhere in the app (the Device tab's poll
included), `null` when it has not answered since the app started. Use `get_printer_status` to read it
live.

---

### select_printer
Select a Bambu device by device ID, or a printer preset with a print host by name.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `dev_id` | string | One of the two | Bambu device ID from `get_printers` |
| `physical_printer` | string | One of the two | Printer preset with a print host, as listed by `get_printers` |

A switch of printer preset also returns `colors_source` and `filaments`, as `select_preset
{type: printer}` does.

---

### add_physical_printer
Create or update a physical printer preset with its print host settings.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `name` | string | Yes | Preset name to save under, e.g. `"C5P"` |
| `host` | string | Yes | Printer IP or hostname |
| `host_type` | string | Yes | Print host type (`flashforge`, `octoprint`, …) |
| `serial_number` | string | No | Flashforge serial number; omit to keep the stored one |
| `api_key` | string | No | API key, or the Flashforge LAN check code; omit to keep the stored one |
| `obico_url` | string | No | Flashforge only: self-hosted Obico server base URL, e.g. `http://10.0.0.2:3334`. Give with `obico_token`; `""` for both clears the link |
| `obico_token` | string | No | Flashforge only: the printer's Obico auth token. Never returned by any tool |
| `printer_preset` | string | No | Printer preset to base it on (default: the edited one) |

---

### get_printer_status
Live status from the configured print host. Full detail for Flashforge hosts.

**Parameters:** None

**Returns (Flashforge):**
```json
{
  "status": "success",
  "host_type": "flashforge",
  "print_host": "10.0.0.10",
  "online": true,
  "obico": {"configured": true, "url": "http://10.0.0.2:3334"},
  "printer": {"state": "ready", "camera_stream_url": "http://10.0.0.10:8080/?action=stream", "...": "..."},
  "last_print_started_here": {
    "file_name": "vase.gcode.3mf", "age_s": 2400,
    "leveling": true, "flow_calibration": true, "time_lapse": false,
    "fed_from": [{"tool_id": 0, "slot_id": 2, "material": "PLA", "color": "#FF0000"}],
    "obico_agent": {"took_slice_table": true, "detail": "handed to the Obico agent at http://10.0.0.2:8081: HTTP 200 ..."}
  }
}
```
`obico.configured` says whether the preset names an Obico server; the token is never included.

`last_print_started_here` is the last print this OrcaMCP instance started on the printer, from any
of its paths (the Print button's send dialog, the Device tab's send, `send_to_printer`,
`print_printer_file`), with the options it asked
for and the slots it fed from (`fed_from`: the project tool, the station slot, and that slot's
material and colour when it was sent; empty without the material station). It is recorded only
once the printer accepted the start, never for an upload with `start_print: false`. It is null
when this instance has started none since it launched, and it never includes a print started on
the printer's screen, from another computer or from another OrcaMCP instance. An agent uses it to
decide whether a new print needs calibrating again (see `send_to_printer`'s print options).
`obico_agent` says whether the flashforge-obico agent the preset's Obico names took the print's
slice table, which it reads the printer's progress by (`took_slice_table`, and in `detail` its answer
or why not); null without an Obico or a slice table. A failure is also logged as a warning.

`printer.controls` names what `printer_control`'s `set_*` actions change, as the printer reports them:
`print_speed_percent` (null while no job runs), `z_offset_mm`, `chamber_fan_percent`,
`cooling_fan_percent`, `cooling_left_fan_percent` (only on a printer with that fan), `recirculation`
and `exhaust` (the filtration fans, on or off); null for what the printer does not report.

`printer.telemetry_valid` says whether the printer's job and control numbers are readings. A
Flashforge on firmware 1.9.9 reports every one of them from other memory for half a second after a
print starts (states `downloading` and `unzipping`): once a fan at 5177344 % and a 65660 % speed,
once every integer in range (layer 11, speed 10 %, fans 11 and 9 %), and both times the floats as
integer bits (a 1.5e-44 progress). So when any is impossible (a fan outside 0-100 %, progress outside
0-1, a speed over 1000 %, a Z offset past 10 mm, a job over 30 days or 100,000 layers, a nonzero
number under 1e-12, which is integer bits read as a float), `telemetry_valid` is false, `implausible_telemetry` names each one as
the printer sent it, and none of them is given: `progress`, `duration_s`, `remaining_s`,
`firmware_estimated_s` and the numbers in `controls` are null, `raw` keeps what the printer sent, and
`next_steps` says to read again in a few seconds. Temperatures, door, light and the material station
are unaffected. `printer_control`'s `set_*` actions refuse to send such a report's settings back.

```json
"printer": {
  "state": "unzipping", "print_file": "",
  "telemetry_valid": false,
  "implausible_telemetry": ["printProgress 1.1117833352328347e-38", "printDuration 268369921", "targetPrintLayer 8065023",
                            "printSpeedAdjust 65660", "zAxisCompensation 2.7561578975419097e-40",
                            "chamberFanSpeed 5177344", "coolingFanSpeed 5111810"],
  "progress": null, "duration_s": null, "remaining_s": null, "firmware_estimated_s": null,
  "layer": null, "layers": null, "work_done": null, "progress_source": "printer",
  "controls": {"print_speed_percent": null, "z_offset_mm": null, "chamber_fan_percent": null,
               "cooling_fan_percent": null, "recirculation": false, "exhaust": false},
  "...": "..."
}
```

`printer.progress` is how far a Flashforge has read through the G-code file, by bytes, not time, and its
own layer count can run ahead of the layer printing (38 while 36 printed, firmware 1.9.9). For a print
this instance sliced and sent, `printer.progress_source` is `"slice"`: `layer`, `layers`, `work_done` (the
slicer's time done, 0-1) and `remaining_s` (elapsed time over `work_done`) are read off the sent slice,
which says where each layer starts in the file and how much of the slicer's time comes before it. For
any other print they are the printer's (`"printer"`): `layer` / `layers` its `printLayer` /
`targetPrintLayer`, `work_done` its `progress`. Its `printLayer` equals `targetPrintLayer` for the first
ten seconds or so of printing on firmware 1.9.9 (545 of 545 at 0.1 % progress): read it against
`progress`.

`printer.raw` is the printer's own status object cut down to the fields the Device page reads (fan
states, print speed, Z offset, fan speeds, the material station's progress, ...), the same allowlist the
page gets. The rest never leaves the app: the printer's cloud register codes, its MAC address, and any
field a later firmware adds. No printer tool answers with a credential: `get_printers` says only
`has_credentials`, and `discover_printers`' `serial_number` is the one identifier a tool returns, since
`add_physical_printer` needs it.

**When the printer cannot be reached:** a connection that was never made is tried once more after
500 ms (not on the GUI thread, which must not sleep). If that fails too, the error names the host
and port and the next step, and `cached` carries the material station from the printer's last
answer, if it answered since the app started. `cached` appears only when the printer could not be
talked to at all (no connection, a timeout, an unresolvable name, a connection dropped before any
answer); a refusal such as a wrong check code, an HTTP error or an unreadable answer is returned as
that error alone:
```json
{
  "status": "error",
  "message": "Could not connect to the printer at 10.0.0.100:8898: the connection failed after 2 ms, before reaching the printer; tried 2 times. That usually means the printer is not on the network right now: ...",
  "cached": {"source": "cached", "age_s": 312, "material_station": {"present": true, "slots": [...]}},
  "last_print_started_here": null
}
```
`last_print_started_here` is there too, since it never needed the printer.
A failure that happens at once, before reaching the printer, usually means the printer is off the
network. On macOS, a newly built or installed app can also be blocked by System Settings > Privacy &
Security > Local Network. Every failure is logged at warning level with the URL, curl code, HTTP
status and elapsed time (the first of a streak, every 100th, and the recovery), never the request
body.

---

### printer_control
Control the Flashforge printer as its Device page does: pause, resume or cancel the current job, turn
its light on or off, set its target temperatures, switch its filtration fans, set its chamber and
part-cooling fans, the running job's print speed, or its Z offset. It acts on real hardware.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `action` | string | Yes | `pause`, `resume`, `cancel`, `light_on`, `light_off`, `set_temperature`, `set_filtration`, `set_fans`, `set_print_speed` or `set_z_offset` |
| `bed`, `chamber` | number | No | `set_temperature` only: that heater's target, degrees C (bed 0-150, chamber 0-100) |
| `nozzles` | array | No | `set_temperature` only: `[{tool, temp}]`, tool 0-3, 0-350 C. Tools not listed are left unchanged |
| `recirculation`, `exhaust` | boolean | No | `set_filtration` only: the internal (recirculation) and external (exhaust) filtration fans on or off |
| `chamber_fan`, `cooling_fan`, `cooling_left_fan` | number | No | `set_fans` only: fan speed, 0-100 %. The left cooling fan only on a printer that reports one |
| `speed` | integer | No | `set_print_speed` only, required there: 50, 100, 125 or 166 %, the printer's own steps |
| `z_offset` | number | No | `set_z_offset` only, required there: mm, positive raises the nozzle, -1 to 1 in 0.025 mm steps |

Every action is shaped into the Device page's own command and built by the page's code
(`build_console_operation`), so the tool and the page send the same commands with the same limits.
The printer's `/control` request gets, for example:

| Call | Command sent |
|------|--------------|
| `set_print_speed {speed: 125}` | `printerCtl_cmd {zAxisCompensation, speed: 125, chamberFan, coolingFan}` |
| `set_z_offset {z_offset: -0.05}` | `printerCtl_cmd {zAxisCompensation: -0.05, speed, chamberFan, coolingFan}` |
| `set_fans {chamber_fan: 50}` | `printerCtl_cmd {zAxisCompensation, speed, chamberFan: 50, coolingFan}` |
| `set_filtration {recirculation: true}` | `circulateCtl_cmd {internal: "open", external}` |

`printerCtl_cmd` and `circulateCtl_cmd` carry every field they own, so a `set_*` action first reads
the printer's status and sends the fields it does not change as the printer reports them (a speed of 0,
what an idle printer reports, goes back as 100 %); `coolingLeftFan` only to a printer that reports that
fan. The answer says what was sent and what the printer reported before:

```json
{
  "status": "success",
  "action": "set_z_offset",
  "sent": {"cmd": "printerCtl_cmd", "args": {"zAxisCompensation": -0.05, "speed": 100, "chamberFan": 30, "coolingFan": 70}},
  "before": {"print_speed_percent": null, "z_offset_mm": 0.0, "chamber_fan_percent": 30, "cooling_fan_percent": 70,
             "recirculation": false, "exhaust": true},
  "next_steps": [{"tool": "get_printer_status", "why": "the printer applies a command within a few seconds; ..."}]
}
```

`get_printer_status`'s `printer.controls` has the same fields, so it reads back what the printer now
reports. The printer takes a moment to apply a command.

Refused, with nothing sent to the printer:
- a value the page never sends: a speed that is not one of the four, a Z offset past 1 mm or off the
  0.025 mm steps, a fan speed outside 0-100, a temperature past its range. (The steps are printer_control's
  rule for the offset an agent names: the page nudges the printer's own offset by 0.025 mm, whatever it
  is, and its buttons work from an offset off the steps.);
- a status that lacks a field the command sends back as the printer reports it -- the Z offset, print
  speed or part-cooling fan for `printerCtl_cmd` (the chamber fan too on the Pro), the other filtration
  fan for `circulateCtl_cmd` -- which would go out as 0 or `close` (a reply without a detail object parses
  as an empty status). The Device page still sends it as it always has;
- a status whose job and control numbers are not readings (`get_printer_status`'s `telemetry_valid`
  false, as for a moment after a print starts), whose values the command would send back: the refusal
  names them, and `next_steps` says to read `get_printer_status` again in a few seconds. The Device page
  turns its filtration, speed and Z buttons off then;
- a print speed while nothing prints (the page's speed buttons are off then: the printer applies a speed
  only to a running job);
- filtration on a printer that reports no filtration fans, a chamber fan on one that reports none, a
  left cooling fan on one without it;
- a call that sets nothing (`set_temperature` with none of `bed`, `chamber` or a nozzle, or with an empty
  `nozzles`; `set_filtration` or `set_fans` with nothing given), and an argument of another action
  (`speed` with `set_fans`, `bed` with `pause`): before, it was ignored and the call reported done.

### match_project_to_printer
Make the project's filament slots say what the Flashforge material station holds: for each loaded
slot, pick a filament preset of the reported material and set the slot's colour to the reported
colour. Empty slots are left alone.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `slots` | integer[] | No | 1-based material-station slots to match; omit for every loaded slot |
| `dry_run` | boolean | No | Report the plan without changing anything (default false) |
| `allow_cached` | boolean | No | Apply a plan made from the printer's last known status when it cannot be read live (default false) |

**Returns:** `{"status": "success"|"partial"|"not_applied", "dry_run": ..., "changed_count": N,
"slots": [...], "filaments": [...], "source": "live"|"cached"}`. A loaded station slot the project has
no filament slot for has `in_project: false`; where the printer takes more slots, `next_steps` names
`add_filament_slot`.

When the printer cannot be reached but answered earlier in this session, the plan is made from
that last status and the response says so: `"source": "cached"`, `age_s`, `live_error` and a `note`.
It changes the project only with `allow_cached: true`. Without it, a call that asked to apply comes
back with `"status": "not_applied"`, `"applied": false` and the plan as a dry run, and the note says
how to opt in. An error from the plan itself (no material station, an unknown slot) keeps its
`status: error` and message, labelled `source: cached`, with no plan note. With no earlier answer,
the call returns the live error. So does a printer that answered with a refusal (wrong check code,
HTTP error, unreadable answer): only an unreachable printer falls back to its last status.

---

### send_to_printer
Upload the selected plate's sliced G-code to the configured print host **and start printing it**:
`start_print` defaults to true, so a bare call begins a print on real hardware. Never call it to
look at a dialog or to test a refusal.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `direct` | boolean | No | `true` (default): upload with no dialog. `false`: open OrcaSlicer's send dialog (Bambu's `SelectMachineDialog`, or the print-host dialog) and leave the send to the user |
| `start_print` | boolean | No | Start printing once the upload finishes (default `true`). Direct sends only |
| `leveling_before_print` | boolean | No | Level the bed first. Omitted: on a Creator 5 or 5 Pro, on when the plate's estimated time is 4 h or more; off on other models |
| `flow_calibration` | boolean | No | Calibrate the flow first. Omitted: as `leveling_before_print` |
| `time_lapse` | boolean | No | Ask the printer to record a time-lapse (default `false`) |
| `use_material_station`, `material_mappings` | | No | `use_material_station` defaults to on when the printer reports a station, unless the printer profile uses manual filament change (an `info_messages` line says so, when the station was left off); a non-empty `material_mappings` without `use_material_station` implies `true`. Direct sends to a Flashforge host with local-API credentials only (`true`, or a mapping, is refused anywhere else); see Material mapping below |
| `allow_material_mismatch` | boolean | No | Send even when a mapped slot holds another material family than the filament it feeds (default `false`); see Material mismatch below. As `use_material_station`, a Flashforge with local-API credentials only |
| `file_name` | string | No | Name to store the upload under. Direct sends only. May name a folder on the printer's storage, `"Models/PETG/Cube.gcode"`, on a host that uploads into folders (OctoPrint, PrusaLink, PrusaConnect, Moonraker, Creality Print, AstroBox, FlashAir, Obico): relative, `/` between folders, no `..`. Refused on any other host, which would drop the folder; the answer's `file_name` and `folder` say where it went |
| `all_plates` | boolean | No | Dialog sends only (`direct: false`): send every plate |

Refused, as the GUI's Print and Send buttons are off, when a plate it would send failed the check
its slice ran on its G-code (`get_slicing_status`'s `plates[].gcode_check`): "The send did not
start: plate_index 0 failed the app's check of its sliced G-code, ...: a toolpath is above the
printer's printable height. ...". A direct send also needs the plate sliced ("Plate is not sliced;
run slice_all first"), and judges the check again just before it uploads.

**Print options (Flashforge).** The printer's own start screen offers flow calibration, bed
leveling and a time-lapse, and a direct send to a Flashforge with local-API credentials (serial
number and check code) asks for the same three. Leveling and flow calibration each add minutes
before the print starts, so the agent decides: true before a long print or after a filament,
nozzle or bed change, false for a short print or a repeat soon after the last one on the same
filaments. Left out, each runs when the plate's estimated time (`get_print_estimate`'s normal
mode) is 4 h or more, on a Creator 5 or 5 Pro: the machines whose start screen was checked, known
by the product id the printer reports (`get_printer_status`'s `printer.pid`, 40 and 41). Other
local-API Flashforges (Adventurer 5M, AD5X, ...) have not been checked, so there both stay off
unless asked for (`not_offered_by_model`); an explicit `true` still goes to them. Time-lapse stays
off unless asked for, on every model.

An explicit `true` is refused, and nothing is sent, wherever it would be ignored: with
`direct: false` (the send dialog asks for its own), with `start_print: false` (nothing starts, so
the printer never reads them: pass them to `print_printer_file` when you start the uploaded file),
on another print host, or on a Flashforge without its serial number and check code (its TCP
console carries no options). The same holds for `use_material_station: true` and a non-empty
`material_mappings`, except with `start_print: false`, where the upload carries them. An explicit
`false`, or an empty list, is always accepted. A value that is not a boolean is refused too
("flow_calibration must be a boolean"), with `direct: false` as well.
```json
{"status": "error", "message": "Nothing was sent. flow_calibration: true, material_mappings would be ignored: only a Flashforge print host takes them, and the selected host is 'moonraker'. Leave them out."}
```

**Returns (Flashforge):**
```json
{
  "status": "queued",
  "host_type": "flashforge",
  "file_name": "vase.gcode.3mf",
  "folder": "",
  "start_print": true,
  "material_mappings": [{"tool_id": 0, "slot_id": 1, "color_delta_e": 2.1}],
  "print_options": {
    "leveling": {"on": true, "decided_by": "print_time_gate"},
    "flow_calibration": {"on": false, "decided_by": "caller"},
    "time_lapse": {"on": false, "decided_by": "default"},
    "estimated_print_s": 52200,
    "gate_s": 14400,
    "printer_model": "Creator 5 Pro"
  },
  "note": "Upload progress is shown in OrcaSlicer; poll get_printer_status."
}
```
`decided_by` is `caller` (passed explicitly), `print_time_gate` (left out; on from `gate_s`),
`print_time_unknown` (left out with no estimate, so off), `not_offered_by_model` (left out on a
model other than the Creator 5 / 5 Pro, named in `printer_model`, so off), `upload_only` (left out
of an upload with `start_print: false`, so off) or `default` (time-lapse left out, so off).
`print_options` is there only for a Flashforge with local-API credentials. With `start_print:
false` all three are sent off, whatever the plate's length: nothing starts, so none is asked for.

**Material mismatch (Flashforge).** The printer does not check that a slot holds the material a file
was sliced for: on firmware 2.0.0 a file sliced for PETG, mapped onto a slot of PLA, printed at
255 °C with no prompt (2026-10-22). So a send whose mapping puts a filament on a slot of another
material family (as the automatic mapping matches them: PLA+ is PLA, silk is its own) sends nothing:
```json
{"status": "error", "message": "Nothing was sent: tool 2 (PETG) from slot 2, which holds PLA. The printer does not check, ...", "material_mismatches": [{"tool_id": 2, "material": "PETG", "slot_id": 2, "slot_material": "PLA"}], "slots": [...]}
```
Load the right filament, map another slot, or pass `allow_material_mismatch: true` when it is meant.

**A printer that cannot take the job.** Refused before anything is sent while the printer runs a job,
or while its last print waits to be confirmed on its screen (`completed` or `cancelled`): until
someone clears the bed and confirms it, the printer answers an upload with "Printer is busy".

---

### print_printer_file
Start printing a file already stored on the Flashforge printer (see `list_printer_files`). It
starts a real print.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `file_name` | string | Yes | The file, as `list_printer_files` names it |
| `leveling_before_print` | boolean | No | Level the bed first. Omitted: on a Creator 5 or 5 Pro, on when the file's estimated time is 4 h or more; off on other models |
| `flow_calibration` | boolean | No | Calibrate the flow first. Omitted: as `leveling_before_print` |
| `time_lapse` | boolean | No | Ask the printer to record a time-lapse (default `false`) |
| `material_mappings` | array | No | Explicit `{tool_id, slot_id}` pairs |
| `auto_map` | boolean | No | Match the file's filaments to loaded slots when no mapping is given (default `true`) |
| `allow_material_mismatch` | boolean | No | Start even when a mapped slot holds another material than the file's (default `false`), as in `send_to_printer` |

Decide leveling and flow calibration as for `send_to_printer`, on the same models. The printer's
status says which machine it is; the file's estimated time comes from the printer's file list
(`printingTime`), read after the material mapping is settled and only when one of the two is left
out on a Creator 5 or 5 Pro. When the printer does not report a usable time (older firmware, 0,
not a number) or the list cannot be read, the omitted ones stay off (`print_time_unknown`) and the
print still starts. Returns `file_name`, `material_mappings` and `print_options`, shaped as in
`send_to_printer`, and `filaments_from`: the tools are mapped by the file's own filaments, as the
printer's file list gives them (`file`: the materials and tool ids it was sliced with), and only by
the current project's when the printer lists none for it (`project`). The material check and the
busy refusal are `send_to_printer`'s.

**A file of several plates prints its first plate only.** Firmware 2.0.0 has no way to name a plate
over its network: a two-plate `.gcode.3mf` started here printed plate 1 without asking, and the file
list describes plate 1 alone (2026-10-22). Send such a project plate by plate.

`time_lapse` on a stored file is not yet confirmed on the printer: `printGcode`'s documented body
has no time-lapse key, so the request carries `timeLapseVideo` only when `time_lapse` is true, and a
call without it sends exactly the keys it always sent. Whether the firmware records a time-lapse
from it is checked on a Creator 5 Pro before this is relied on.

---

### Material mapping (Flashforge material station)

`send_to_printer` and `print_printer_file` both return a `material_mappings` array saying which
material-station slot feeds which project tool. Pass `material_mappings` explicitly (a list of
`{tool_id, slot_id}`) to choose the slots yourself; leave it out and the slots are chosen
automatically.

Auto-mapping picks, among the loaded slots whose material family matches the project filament's, the
slot whose colour is closest to it (CIE76 / delta E, the same metric `suggest_color_mix` uses). Ties
break on the lower slot id, and a slot is never assigned to two tools. When neither colour can be
read the first free slot of the family is used, as before.

**Response:**
```json
{
  "status": "queued",
  "material_mappings": [
    {"tool_id": 0, "slot_id": 4, "color_delta_e": 0.0},
    {"tool_id": 1, "slot_id": 2, "color_delta_e": 18.7}
  ]
}
```

| Field | Type | Description |
|-------|------|-------------|
| `tool_id` | integer | 0-based project filament/tool |
| `slot_id` | integer | 1-based material-station slot the printer will feed it from |
| `color_delta_e` | number \| null | Perceptual distance between the project filament's colour and the slot's. `0` is an exact match, ~2.3 is a just-noticeable difference, and anything above ~10 is a visibly different colour — worth warning the user about before printing. `null` when either colour is missing or is not a `#RRGGBB` value. |

`color_delta_e` is reported for explicitly requested mappings too, so a hand-picked slot can be
checked the same way. A reported list can be passed back as `material_mappings` as it is, for
example to `print_printer_file` after an upload with `start_print: false`: `color_delta_e` is
accepted there and ignored.

---

## History Tools

### undo
Undo the last operation: each scene-changing tool takes an undo snapshot before it changes anything,
the per-object settings tools included (`set_object_config`, `reset_object_config`,
`set_object_layer_range`, `delete_object_layer_range`, `apply_adaptive_layer_height`,
`clear_adaptive_layer_height`, `rename_object`), under the names the GUI's own edits use. A call is
one undo step however many objects it changes, and a call that changes nothing takes no snapshot, so
it leaves the redo stack as it was. It rebuilds the plate list, so a slice in progress is cancelled first, and a
Slice All run with it: the response then carries `slice_cancelled: true` and an `info_messages` line
saying so; call `slice_all` again. If the undo fails, the error response says so too when it had
already stopped a slice. A snapshot load that fails partway (out of memory, a missing history entry)
may leave the project inconsistent: the error says "Undo/redo failed partway; the project may be
inconsistent. Save a copy (save_project with a new output_path) and restart OrcaMCP.", no preview is
made, and every later tool except `save_project`, `export_3mf`, `quit_app` and `get_server_info`
returns that same error until the app is restarted.

**Parameters:** None

---

### redo
Redo the last undone operation. A slice in progress is cancelled as for `undo`, and reported the same
way.

**Parameters:** None

---

## Active Warnings

Many tools return an `active_warnings` section in their response, providing visibility into OrcaSlicer's notification system. This helps AI agents understand when issues exist that need attention.

**Endpoints with active_warnings:**
- Scene: `get_scene_info`
- Slicing: `slice_all`, `get_slicing_status`, `get_print_estimate`
- Model ops: `load_model`, `arrange_objects`, `auto_orient`
- Transforms: `move_object`, `drop_to_bed`, `rotate_object`, `scale_object`, `transform_objects`, `mirror_object`, `clone_object`, `flatten_object`, `cut_object`, `delete_object`
- History: `undo`, `redo`

**Response format:**
```json
{
  "status": "success",
  "active_warnings": {
    "count": 1,
    "warnings": [
      {
        "level": "serious_warning",
        "message": "Conflicts of G-code paths have been found at layer 231, Z = 18.60mm. Please separate the conflicted objects farther (cute-rumistl.stl <-> cute-rumistl.stl).",
        "type": "GcodeOverlap"
      }
    ]
  }
}
```

**Warning levels:**
| Level | Description |
|-------|-------------|
| `warning` | General warning, non-critical |
| `serious_warning` | Important issue that may affect print quality |
| `error` | Critical error that prevents printing |

**Common warning types:**
| Type | Description |
|------|-------------|
| `GcodeOverlap` | Objects' toolpaths conflict - separate them |
| `NeedSupportOn` | Object may need supports enabled |
| `BedFilamentIncompatible` | Filament incompatible with bed type |
| `SlicingError` | Slicing failed |
| `SlicingSeriousWarning` | Serious slicing issue |
| `ValidateError` | Validation failed |
| `PlaterWarning` | General plater warning |
| `NoPrinter` | A `serious_warning`, first in every response's list while the selected printer is the app's built-in default: nothing can be sliced until a printer is installed (`install_presets`) and selected (`select_preset`); `message` says how. Gone once a real printer is selected |
| `MeshErrors` | The object list shows its warning icon for an object: open edges or recorded repairs. Only `get_scene_info` (every flagged object) and `load_model` (the flagged objects it added) report it, because it stays until the mesh is repaired. `message` gives the list's reason and what an agent can do (`repair_mesh {object_id: N}` for open edges; slicing closes each layer's outline across gaps up to 2 mm); the entry also carries `object_id` and `object_name`. `get_mesh_health` has the numbers |

**Note:** The `count` field is always present (even when 0) to help agents confirm issues have been resolved.

---

## Next Steps

A response whose result implies a follow-up says which tool to call next, and why, in `next_steps`:

```json
"next_steps": [
  {"tool": "get_object_components", "arguments": {"object_id": 0},
   "why": "part \"bracket\" of object 0 (\"bracket\") has 2 shells: a loose part or stray fragment may be one of them"}
]
```

`tool` is always a real tool and `arguments`, left out when the tool needs none, is a call that tool
accepts as it stands. There is at most one step per tool: `arguments` names the first object it
applies to, and `why` names them all ("objects 0, 3 and 7 ... call it for each"). A response with
nothing to suggest has no `next_steps`.

| Response | Step | When |
|----------|------|------|
| `load_model` (the objects it added), `get_scene_info` (every object), `reload_from_disk` / `replace_volume_with_file` (the objects they changed) | `get_mesh_health` | an object shows the object list's mesh warning icon (open edges, or repairs a 3MF recorded) |
| `get_mesh_health` | `repair_mesh` for that object | the object has open edges. Not for a closed mesh whose icon shows repairs recorded at load: a repair leaves it as it is |
| `repair_mesh` (`plate_index` / `all_plates`) | `repair_mesh` with the first timed-out `object_id` | the wait ran out before some objects were repaired |
| | `get_object_components` | a model part of the object is more than one shell: a loose part or a stray fragment, which leaves no warning icon when it is closed |
| `slice_all` | `wait_for_slice` | `slicing_started`, or `not_started` with `busy_slicing` (wait, then `slice_all` again) |
| | `get_slicing_status` | `busy_job`: an arrange, orient or bed fill holds the app, which `wait_for_slice` does not wait for; `slice_all` again once `ui_job` is null |
| | `get_print_estimate` with the `plate_index` of a sliced plate (the selected one when it has a result) | `already_sliced` |
| `slice_all`, `export_gcode` | `get_presets` with `installed: false, type: printer` | `no_printer` (for `export_gcode`, its error) with no printer installed: its answer lists the makers (`vendors_not_installed`), and called again with `vendor` and `name_contains` the user's printer's presets, which `install_presets` installs |
| | `select_preset` with `type: printer` and an installed printer | the built-in default printer is selected while one is installed |
| `order_objects` | `get_scene_info` | the order changed (`changed: true`): read the plates' new object ids and order |
| `set_preferences` | `get_preferences` | `not_a_preference`: a key the Preferences dialog does not show |
| `export_gcode` | `wait_for_slice` | `export_started`: the file is still being written, past the call's own wait |
| `cancel_slice` | `wait_for_slice` | the cancelled slice is still stopping: its completion is not taken in yet |
| `restore_unsaved_items` | `get_scene_info` | its answer is still being carried out past the call's wait |
| `add_layer_gcode`, `delete_layer_gcode` | `slice_all` | the call changed the plate's layer G-code, so it lost its slice |
| `show_view` | `wait_for_slice` | switching to the Preview tab started a slice of the selected plate |
| `render_plate_view`, on each view whose `uniform_image` is true (beside its `hint`) | `get_scene_info` | nothing printable on that plate was drawn |
| | `render_plate_view` with `{plate_index, save_to_file: true}` | the plate's objects were drawn but the camera looked elsewhere: no views gives a contact sheet fitted to the plate |
| `paint_object` with `mode: support` | `set_object_config` for that object: `enable_support` `"1"` and `support_type` `normal(manual)` (or `tree(manual)` when its type is a tree one), for support only where painted | the object has painted enforcers and `enable_support` is off for it, so they do nothing (`info_messages` says so too). Not for blockers alone or erased paint: turning support on is the opposite of what a blocker asks; and not with an `(auto)` type, which would also support every other overhang |
| `set_texture_displacement` (add, edit, move) | `paint_object` with `mode: texture`, that `texture_layer`, `selection: all`, `state: painted` | the layer is painted on no part of the object, so it applies nowhere |
| `paint_object` with `mode: texture` | `paint_object` with `mode: texture`, that `texture_layer`, `selection: all`, `state: painted` | the layer is painted on no part of the object, so it applies nowhere |
| `set_texture_displacement` (add, edit, move, remove), `paint_object` with `mode: texture`, `get_texture_displacement` | `render_plate_view` with `{plate_index, views: [{preset: iso, fit: {object_id}}], texture_preview: true, save_to_file: true}` | some layer is painted and unbaked (`needs_bake`) and the object stands on a plate: see the texture before baking it, changing nothing |
| `bake_texture_displacement`, `prepare_texture_mesh` | `slice_all` | the mesh changed, so the plate (every plate, when the bake added mixed filament slots) lost its slice |
| `bake_texture_displacement` | `render_plate_view` with `{plate_index, views: [{preset: iso, fit: {object_id}}], color_by: relief, light: {from: left, elevation_deg: 15}, save_to_file: true}` | a part was baked and the object stands on a plate: see how deep the relief is, measured from the surface the bake kept |
| | `get_filaments` | a colour bake added mixed filament slots |
| | `bake_texture_displacement` | layers are still painted after the call (`needs_bake`) |
| `repair_mesh`, `split_object`, `merge_parts`, `cut_object`, `set_volume_type`, `assemble_objects`, `delete_object` (`volume_id`), `reload_from_disk`, `replace_volume_with_file` | `set_texture_displacement` (`action: add`) | `texture_changes.layers_lost`: the edit dropped texture layers |
| | `get_object_paint` with `mode: texture` | `texture_changes.paint_lost`: texture paint is gone and has to be painted again |
| | `get_texture_displacement` | texture data that no longer fits is kept (`stacks_unused`, `uv_lost`, `unwrap_edits_stale`, `paint_unused`, `paint_reassigned`) |
| `split_object` `to: "parts"` | `get_object_components` for that object | the volume became two or more parts: their sizes, to find a fragment (`delete_object` with `volume_id` deletes one) |
| `split_object` `to: "objects"`, `merge_parts` | `get_mesh_health`, `get_object_components` | as for `load_model`: a new object with the mesh warning icon, or a part of several shells |
| `add_volume` | `move_object` with `object_id` and `volume_id` | a primitive: it stands beside the object |
| `add_volume`, `set_volume_type` | `set_object_config` with `object_id` and `volume_id` | the volume is a modifier, which changes only the settings it is given |
| `add_volume` (`type: painted_modifier`), `paint_object` (`mode: painted_modifier`) | `paint_object` with `mode: painted_modifier` and its `volume_id`, and no faces: the agent adds the selection that covers the faces meant (the `why` lists them); sent as it is, the call is refused with the question "Which faces should the painted modifier cover?" | the painted modifier is painted nowhere, so it applies nowhere |
| `add_volume` (`type: painted_modifier`), `paint_object` (`mode: painted_modifier`) | `set_object_config` with `object_id` and the painted modifier's `volume_id` | it has no settings of its own, so it changes nothing where it is painted |
| `get_object_paint` (`mode: painted_modifier`) | `add_volume` with `type: painted_modifier` and `host_volume_id` | the object has no painted modifier |
| `set_volume_type` | `delete_object` with `object_id` and the first `volume_id` (`why` names every one) | the volume was a part with painted modifiers on it, which now print nothing |
| `assemble_objects` | `get_object_info` of the assembly | always: its volumes, with their boxes |
| `set_instance_count` | `arrange_objects` with `all_plates: true` | an added instance stands on no plate: a plate's arrange takes only the instances it holds |
| | `arrange_objects` with the `plate_index` of the new instances | an added instance overlaps another instance on its plate, or stands partly off it: Add instance puts each a small step from the last |
| `fill_bed_with_instances` | `arrange_objects` with `all_plates: true`, and `set_instance_count` (the last instances) or `delete_object` with the highest `instance_id` | the fill added instances its plate's arrange could not fit, which stand on no plate (`instances_on_no_plate`) |
| `set_plate_settings` | `arrange_objects` with that `plate_index` | the plate now prints by object |
| | `reset_object_config` with the first object and the vase settings it carries (`why` names every object) | the plate's spiral vase was on and is off, and objects on it still carry the vase's object settings |
| `add_filament_slot`, `delete_filament_slot` | `get_scene_info` | the change renumbered slots or moved objects (`undo_warning`): `filaments_used` shows each object's slots now, and after any undo |
| `install_presets` | `select_preset` with `type: printer` and the first printer it installed | it installed printers: an install selects none |
| `match_project_to_printer` (live) | `add_filament_slot` | the printer holds filament in a station slot the project has no filament slot for, and the printer takes more slots |
| `printer_control` with a `set_*` action | `get_printer_status` | always: the printer takes a moment to apply a command, and `printer.controls` reads back what it now reports |
| `get_printer_status`, and `printer_control`'s refusal of a `set_*` action | `get_printer_status` | the printer's job and control numbers were not readings (`telemetry_valid` false): a report a few seconds later is read again |
| The bridge's own answers (`list_instances`, `start_orca`, and a tool call it did not forward) | `select_instance` with the `pid` of the first instance that tells who it is (never an older OrcaMCP, which cannot), and `list_instances` | several instances run and this session has not chosen one, or the one it used is gone |
| | `start_orca` (with `new_instance: true` when others run) | no instance runs, or the one this session used is gone |
| | `get_scene_info` | the instance this session used restarted, and the session now uses the restarted one: its scene is new |

---

## Error Handling

A tool that ran and could not do what it was asked answers normally, with `"status": "error"` and a
`message` in its result. A call that never reached the tool is a JSON-RPC error instead.

**Arguments the tool's schema does not allow** are refused before the tool runs, with -32602. The
message names the tool, what is wrong, and every argument (or, inside a nested object, every key)
it takes, required ones first:

```json
{"jsonrpc": "2.0", "id": 7, "error": {"code": -32602,
 "message": "scale_object has no argument \"scale\". Its arguments: object_id, include_preview, preview_resolution, preview_views, uniform, x, y, z."}}
```

| The call | The message |
|----------|-------------|
| An argument the tool does not take | `scale_object has no argument "scale". Its arguments: ...` |
| A required argument left out | `get_object_info is missing its required argument "object_id". Its arguments: object_id.` |
| A misspelled required argument (both at once) | `scale_object has no argument "objectid" and is missing its required argument "object_id". Its arguments: ...` |
| A tool that takes no arguments | `get_slicing_status has no argument "plate". It takes no arguments.` |
| A key a nested object does not take | `set_object_config: settings[0] has no key "unit". Its keys: key, value.` |
| A nested object's required key left out | `apply_config: settings[0] is missing its required key "type". Its keys: type, key, value.` |
| `arguments` that is not an object | `get_server_info's arguments must be a JSON object of named arguments; got array.` |

Absent and `null` `arguments` both mean no arguments. Nested objects are checked where their schema
says `additionalProperties: false`: `set_object_config`'s items, `set_object_layer_range`'s
`settings` items, `transform_objects`' entries and their `position`/`rotation`/`scale`,
`apply_config`'s `settings` items, `set_brim_ears`' `points`, `printer_control`'s `nozzles`,
`send_to_printer`'s and `print_printer_file`'s `material_mappings`, `paint_object`'s `box` and
`sphere`, and `pick_facet`'s `ray`. What a tool returns in the shape one of these takes is accepted
back: `brim_ears` as `set_brim_ears`' `points` (their `z` is ignored), a send's reported
`material_mappings` (their `color_delta_e` is ignored), and an object's `position`,
`rotation_degrees` and `scale` as `transform_objects`' `position`, `rotation` and `scale`. Other
nested objects take any key: a render's `views` and a paint call's `bands` may be passed back with
the extra fields the response carried.
Types, ranges and enum values are not checked here; the tool reports those itself. The bridge's own
tools (`start_orca`, `wait_for_slice`, `list_instances`, `select_instance`) are held to their schemas
the same way.

JSON-RPC error codes:
| Code | Meaning |
|------|---------|
| -32700 | The request is not valid JSON |
| -32600 | Not a JSON-RPC 2.0 request, or not a POST |
| -32601 | Unknown JSON-RPC method (not a tool: an unknown tool is -32602) |
| -32602 | Invalid params: an unknown or bridge-only tool, or arguments the tool's schema refuses (above) |
| -32603 | Internal error: the tool failed unexpectedly; the message names it |
| -32001 | OrcaMCP is still starting up; retry in a few seconds |
| -32002 | OrcaMCP is quitting, so the call was not run; `start_orca` starts it again |
| -32003 | Refused: the request came from a web page (`Origin`) or named another host (`Host`) |
| -32004 | The call named another OrcaMCP instance (`params._meta["orcamcp/instance"]`), so this one did not run it. The bridge answers it for you: see `select_instance` |

---

## Bridge Tools

These tools are handled by the MCP bridge script (`orcamcp-bridge.py`), not the OrcaSlicer server. `start_orca` and `list_instances` work even when OrcaSlicer is not running; `wait_for_slice` needs it running, but waits in the bridge so the app stays free to answer other calls. `list_instances` and `select_instance` choose which of several running OrcaMCP windows the session drives.

### start_orca
Start OrcaMCP and wait until it is ready; this session's calls then go to it. It launches the
installed app (`/Applications/OrcaMCP.app`, `~/Applications/OrcaMCP.app`; on Windows
`orca-mcp.exe` in the folder the installer recorded in the registry (`Software\OrcaMCP\OrcaMCP`, whichever
folder was chosen), then `%ProgramFiles%\OrcaMCP\orca-mcp.exe`, `%ProgramFiles(x86)%\OrcaMCP\orca-mcp.exe`,
`%LOCALAPPDATA%\Programs\OrcaMCP\orca-mcp.exe`; on Linux `orca-mcp` in `/usr/bin`, `/usr/local/bin`,
`~/.local/bin`, `/opt/OrcaMCP/bin`), or `ORCAMCP_APP_PATH` when that is set: one program, which may be a
wrapper script that execs the app (`systemd-run --scope`, `nice`, the AppImage's `AppRun`). Never a build in a source
folder: it would run on the user's real data folder.

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `new_instance` | boolean | No | Launch another OrcaMCP window even when one runs (default `false`). The session then uses the new one |

| Situation | What it does | `status` |
|-----------|--------------|----------|
| The instance this session uses runs, or exactly one runs and none is chosen yet | Launches nothing; uses it | `already_running` |
| Several run and none is chosen | Launches nothing; lists them in `other_instances`, with `next_steps` to `select_instance` (an error) | `several_running` |
| None runs, or the one this session used is gone, or nothing answers on `ORCAMCP_PORT` when that is set, or `new_instance: true` | Launches the app (on macOS `open -n`, always a new process), waits up to 30 s for the new instance carrying the token it gave the launch (`ORCAMCP_LAUNCH_ID`), whatever wrapper launched it; an OrcaMCP older than 2.5.0.8 records no token, and a new one running that program is taken. Never another program's window, another session's launch or a window the user opened that came up meanwhile; an installed OrcaMCP older than 2.5.0.6, which cannot say what it runs, is taken when it newly answers on 13618. Uses it | `started` |
| The app cannot be found, does not answer in 30 s, or exits with a failure before it answers (said at once, with its exit status) | An error. Its `message` says whether the launched process still runs (by pid: still loading, or a dialog waiting at startup) or exited, and where its log is (the log folder of the default data folder); `next_steps` names `list_instances` when it may still come up | `not_started` |

**Returns:** the instance it launched or found, named as `list_instances` names it (pid, port,
program as `executable`, data folder as `data_dir`, open project), and the others running:
```json
{
  "status": "already_running",
  "message": "OrcaMCP is already running: pid 4242 on port 13618, project \"bracket\", program /Applications/OrcaMCP.app/Contents/MacOS/OrcaSlicer, data folder /Users/me/Library/Application Support/OrcaMCP. This session uses it.",
  "instance": {"pid": 4242, "port": 13618, "version": "2.5.0.6-dev", "executable": "/Applications/OrcaMCP.app/Contents/MacOS/OrcaSlicer", "data_dir": "/Users/me/Library/Application Support/OrcaMCP", "started_at": "2026-09-28T09:15:03.123Z", "project": {"name": "bracket", "path": "/Users/me/prints/bracket.3mf", "unsaved": false}, "state": "live", "selected": true}
}
```
It is launched as an agent's launch (`ORCAMCP_SKIP_CLOUD_LOGIN=1`, `ORCAMCP_LAUNCH_ID`, and on Linux
`SSL_CERT_FILE` when unset; see "Configuration"): the app shows no startup dialog, the setup wizard included, so on a
new data folder it starts with no printer installed until `install_presets` installs one.

### list_instances
Every running OrcaMCP window (instance), and which one this session's calls go to. Several can run
at once, each with its MCP server on its own port, the first free one from 13618 to 13627; each
publishes an entry in `~/.orcamcp/instances`, which the bridge reads. An entry whose port does not
answer with its instance id is stale (a crashed instance's): it is left out and counted.

**Parameters:** None

**Returns:**
```json
{
  "status": "success",
  "instances": [
    {"pid": 4242, "port": 13618, "version": "2.5.0.6-dev", "executable": "/Applications/OrcaMCP.app/Contents/MacOS/OrcaSlicer",
     "data_dir": "/Users/me/Library/Application Support/OrcaMCP", "started_at": "2026-09-28T09:15:03.123Z",
     "project": {"name": "bracket", "path": "/Users/me/prints/bracket.3mf", "unsaved": true},
     "state": "live", "selected": true},
    {"pid": 5150, "port": 13619, "version": "2.5.0.6-dev", "executable": "/Applications/OrcaMCP.app/Contents/MacOS/OrcaSlicer",
     "data_dir": "/Users/me/Library/Application Support/OrcaMCP", "started_at": "2026-09-28T10:02:41.007Z",
     "project": {"name": "Untitled", "path": "", "unsaved": false},
     "state": "busy", "selected": false, "shares_data_dir_with": [4242]}
  ],
  "using": {"pid": 4242, "port": 13618, "...": "...", "state": "live", "selected": true},
  "stale_entries_ignored": 1
}
```

| Field | Meaning |
|-------|---------|
| `project` | What the window title shows: its name (`Untitled` for a new project), its file (empty until it is saved or opened from one), and whether it has unsaved changes. Refreshed after every tool call and once a second |
| `state` | `live`: it answered. `busy`: its one request thread is in a call, so it could not answer now; its process runs |
| `selected` | This session's calls go to it |
| `shares_data_dir_with` | Other instances on the same data folder: the settings and presets either one saves can overwrite the other's |
| `legacy` | An OrcaMCP older than 2.5.0.6 on 13618: it tells neither its pid nor its project, and does not refuse a call meant for another instance. It has `port`, `version`, `state`, `selected` and a `note` |
| `using` | The instance this session uses, `null` when none is chosen; `state: "gone"` when it quit or crashed |
| `stale_entries_ignored` | Registry entries left by instances that are gone |
| `next_steps` | `start_orca` when none runs; `select_instance` when several run and none is chosen, or the chosen one is gone |

### select_instance
Send this session's calls to one running instance, chosen by exactly one of `pid`, `port` or
`project`. It is confirmed by its identity (its `GET /mcp` answers with the instance id of its entry).
From then on every call names it (`params._meta["orcamcp/instance"]`), and any other instance refuses
the call unrun (-32004).

**Parameters:**
| Parameter | Type | Required | Description |
|-----------|------|----------|-------------|
| `pid` | integer | One of the three | The instance's process id |
| `port` | integer | One of the three | The port its MCP server listens on (an older OrcaMCP can only be chosen by port) |
| `project` | string | One of the three | Its open project's name, any case, or full path. Refused when several instances match |

None, or more than one, of them is JSON-RPC -32602.

**Returns:**
```json
{
  "status": "success",
  "instance": {"pid": 5150, "port": 13619, "...": "...", "selected": true},
  "previous": {"pid": 4242, "port": 13618, "...": "..."},
  "tool_list_changed": false
}
```
`tool_list_changed` is true when the chosen instance is another build that lists other tools: the
client is sent `notifications/tools/list_changed`, and reloads the list from it. Instances of the same
build keep the list. No match, or several, is an error listing the running instances; nothing changes.

### How a session chooses its instance

| Situation | A tool call |
|-----------|-------------|
| One instance runs | Goes to it, as with a single OrcaMCP |
| `ORCAMCP_PORT` is set and an instance runs on it | Goes to that one, and only ever to that one |
| `ORCAMCP_PORT` is set and nothing answers on it | Is not run: "No OrcaMCP answers on port N". No other instance is used in its place |
| Several run, and none is chosen | Is not run: the answer lists them, with `next_steps` to `select_instance` |
| The chosen one quit or crashed, or something else answers on its port (another instance, or an OrcaMCP older than 2.5.0.6: the bridge asks the port who answers before every call) | Is not run: the answer names it and lists the others, with `next_steps` to `select_instance` and `start_orca`. None is taken in its place |
| The chosen one restarted: the same program on the same data folder, started after the bridge last heard from it with no other instance of that program on that folder running, and the only one that qualifies | Is not run: the session now uses the restarted one, and the answer says so, with `next_steps` to `get_scene_info`. A second window opened while the first ran is never taken for its restart |
| None runs | "OrcaMCP is not running": `start_orca` |

These answers are tool errors whose text is JSON: `status: "error"`, `message`, `instances`, and
`next_steps`.

### wait_for_slice
Wait until the running slice is over, instead of polling `get_slicing_status`. Call it right after
`slice_all`: the bridge polls `get_slicing_status` every 1.5 s and returns when nothing is slicing
any more, or at the timeout.

**Parameters:**
| Name | Type | Required | Description |
|------|------|----------|-------------|
| `timeout_s` | number | No | Longest wait in seconds, at least 1. Default and ceiling: the cap |

**The cap** is 15 s below `ORCAMCP_TIMEOUT` (105 s at the default 120 s), or a quarter below it
when that is less (30 s at 40 s, 7.5 s at 10 s). While it waits the bridge answers nothing else (its
stdio loop is single-threaded: no ping, no cancel), so the wait always stays under the longest time a
user has said one call may take. A longer `timeout_s` is cut to the cap and the response says
`timeout_capped: true`. Below an `ORCAMCP_TIMEOUT` of 2 s there is no room to wait, and the call is
refused. A slice that outlasts the cap needs another call. A poll gets at least 1 s to be answered, and
the last one starts 1 s before the deadline, so a slice that ends just before it is still seen and the
wait still ends by it.

**Example:**
```json
{"name": "wait_for_slice", "arguments": {"timeout_s": 60}}
```

**Returns:**
```json
{
  "status": "success",
  "outcome": "done",
  "timed_out": false,
  "waited_s": 12.4,
  "polls": 9,
  "timeout_s": 60,
  "timeout_cap_s": 105,
  "slicing_status": {"is_slicing": false, "state": "done", "plates": [{"plate_index": 0, "index": 0, "slice_result_valid": true, "percent": 100}], "slice_run": {"outcome": "done", "...": "..."}}
}
```

| `outcome` | Meaning |
|-----------|---------|
| `done` | Every plate the last `slice_all` asked for has a slice result, empty plates aside: those have nothing to slice and are skipped (`slice_run.skipped`). Without a `slice_all` this session: the selected plate has one |
| `ended_early` | Slice All stopped before its last plate; `message` is the app's reason |
| `cancelled` | Someone cancelled the run: `cancel_slice`, or the Cancel on the app's slicing notification; `message` says where, and names the plates left without a result |
| `incomplete` | The run is over and some of its plates still there have no result (a plate-list change during the run cancels Slice All), or none of them had anything to slice; `message` names them. A plate deleted after the run does not count |
| `not_slicing` | Nothing was slicing and the selected plate has no result: `slice_all` was never called, could not start, or its plates are gone (a new project) |
| `timed_out` | Still slicing at the timeout (`timed_out: true`); call it again |
| `app_gone` | The app quit or crashed during the wait: it answered that it is quitting, or refused every connection for a second or more after it had been there. The slice did not finish; `start_orca`, then `slice_all` again |

`slicing_status` is `get_slicing_status`'s last answer (`null` if the app answered no poll in
time). A poll the app is too busy to answer, whose connection closes under the reply, whose reply is
cut short (once the app has answered cleanly), or a refusal shorter than a second, does not end the
wait. When the last polls before the deadline were refused, one more poll a second after the first
refusal (inside the headroom below `ORCAMCP_TIMEOUT`) decides: still refused is `app_gone`, an answer
is judged as usual; if it cannot fit, `timed_out` says the app stopped answering, never that it is
still slicing. An app that is not running when the wait starts, or that fails the status call, ends
it with an error.

### Tool list freshness

The bridge answers the first `tools/list` from `scripts/orcamcp_tools.json` when OrcaSlicer is not
yet running, which is normal, since the MCP client starts first. The file is generated from the
app's tool registry, and a unit test fails whenever the two disagree, so a build and the file it
ships with always list the same names, descriptions and schemas. The bridge's own tools
(`start_orca`, `wait_for_slice`, `list_instances`, `select_instance`) come from the same file whether
the app runs or not, so an agent sees the same list before and after the app starts, and whichever
instance it uses.

The server instructions an MCP client shows before any tool is loaded -- `get_server_info` for
every tool, one line per job naming its key tools, `next_steps`, and the calls that overwrite,
discard or start something -- come from the same file (`instructions`). The bridge always answers
`initialize` itself, so they are the same with the app running or not. Claude Code shows the first
2048 characters of them; unit tests keep them within that and under 1,600 (room for later tools), in
ASCII, naming only real tools.

A running app of a different build than the bridge's file can still list other tools. For that
case the bridge advertises `tools.listChanged` and sends `notifications/tools/list_changed` the
first time a live OrcaSlicer answers after the file's list was served, and again when
`select_instance` (or `start_orca`, or following a restart) switches to an instance whose build lists
other tools. A client that honours it re-fetches without a restart.

After adding or changing a tool, regenerate the file (no running app needed):

```bash
cmake --build build/arm64 --config RelWithDebInfo --target slic3rutils_tests
ORCAMCP_UPDATE_TOOLS_GOLDEN=1 build/arm64/tests/slic3rutils/RelWithDebInfo/slic3rutils_tests.app/Contents/MacOS/slic3rutils_tests "[orcamcp][tools]"
```
