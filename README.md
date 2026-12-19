<div align="center">

<picture>
  <img alt="OrcaMCP logo" src="resources/images/OrcaMCP.png" width="15%" height="15%">
</picture>

# OrcaMCP

**OrcaSlicer, with an MCP server inside**

*An AI agent that can see your build plate and work it down to a single triangle*

[![Build](https://github.com/okets/OrcaMCP/actions/workflows/build_all.yml/badge.svg)](https://github.com/okets/OrcaMCP/actions/workflows/build_all.yml)
[![Latest release](https://img.shields.io/github/v/release/okets/OrcaMCP?include_prereleases)](https://github.com/okets/OrcaMCP/releases)
[![License: AGPL-3.0](https://img.shields.io/badge/License-AGPL--3.0-blue.svg)](LICENSE.txt)
[![MCP Protocol](https://img.shields.io/badge/MCP-2025--06--18-purple)](https://modelcontextprotocol.io/)

</div>

## What this is

OrcaMCP is OrcaSlicer with a [Model Context Protocol](https://modelcontextprotocol.io/) server
built into the application. Point Claude Code, or any MCP client, at it and the agent gets 121
tools that do what you do with the mouse: load and cut models, paint them, change any setting,
slice, look at the result, and send it to the printer. It runs on your machine and talks to your
printers over your own network. Nothing goes to a cloud.

It is free software. There are no credits, no subscription and no account. It is designed to
work with the agent you already use; you bring that, and OrcaMCP gives it the slicer.

Two things separate this from wrapping a command-line slicer.

**The agent can see.** It renders the plate from any camera it likes, reads the image, and can ask
which triangle sits under a given pixel. Then it paints that feature, renders again, and checks
its own work. Every tool response also carries the slicer's live warnings, so a prime tower off
the bed or a G-code conflict reaches the agent the moment it appears, not after a failed print.

**The tools are fine-grained.** Paint per triangle, in color, support, seam and fuzzy-skin modes.
Override settings per object and per layer range. Place brim ears at points. Move the prime
tower. Create mixed-filament slots and set flush volumes. If the GUI has a gizmo for it, there is
a tool for it, and the tool writes the same data the gizmo does.

<div align="center">
<img alt="Two renders of the same plate; in the second the small bracket is red and the prime tower is larger" src="docs/images/render-pick-paint.jpg" width="80%">

*Same camera, two renders. Between them the agent asked `pick_facet` what lay under a pixel of the
gold bracket, got back that part's mesh and facet, and painted the connected shell with filament
slot 3. The prime tower grew on its own because a third filament joined the plate. Rendered by
`render_plate_view` on a Creator 5 Pro profile. Nothing here was touched by hand.*
</div>

## Who it is for

**You have just unboxed a printer.** You have a part, a spool, and a slicer with four hundred
settings. Tell the agent what the part is for and what it is made of. It picks layer height,
walls, infill and supports, says why, slices, and shows you the plate before anything prints.
When a print fails anyway, the reason was usually in a warning you closed without reading. Here
every warning is in the tool response, so the agent reads it for you.

**You print in color.** Four spools loaded, a model with a dozen features, and a paint gizmo that
takes an afternoon. Say which feature should be which color. The agent finds the shells, points
at them in a render, and paints them. Ask what else you could make from those four spools and it
enumerates the reachable mixes, creates the ones you pick as new slots, and recalculates the
flush volumes. When a color is not reachable from what is loaded, it says so instead of
inventing a ratio.

**You design parts that have to hold.** A bracket needs three walls and dense infill in its first
ten millimetres and can be fast above that. Per-object settings, per-layer-range settings and
adaptive layer heights are all one request away, and the agent can read the estimate back to you
before you commit to the slower version.

**Your model is bigger than the bed.** Cut it at a height, keep both halves, lay each one flat,
orient for the fewest supports, arrange, and look at the result. That is one sentence to the
agent and a render back.

**You run the same job every week.** Twelve steps you know by heart, and the mistakes happen on
the boring ones. The whole flow is scriptable against the real slicer, from a chat or from a
script, with undo.

**You print models other people made.** They arrive as an STL with no orientation, or a 3MF
from a slicer you do not run, and the first attempt fails at the overhang you did not notice.
Ask the agent to open it, lay it on its best face, check it fits your bed, and set it up for your
printer and the material you actually have loaded. It shows you the plate before you commit, and
the slicer's warnings reach it before the print starts.

## Things people ask it

Every one of these maps onto tools the server has today. Plain requests first, then the ones
that used to mean an afternoon in menus.

**Getting a model onto the plate**

- "What's on the plate right now?"
- "Load ~/Downloads/bracket.step and show me it from the front and from above."
- "Lay it on its biggest flat face, then orient it for the fewest supports."
- "It's 300 mm tall and my bed is 256. Cut it at the waist and put both halves on the plate."
- "Make three copies and arrange everything."
- "Mirror it so I get a left-hand version too."
- "Scale it to exactly 80 mm wide."
- "Subtract the screw holes from the bracket and union it with the base."

**Painting**

- "Paint the roof terracotta, the walls cream and the chimney dark gray."
- "Paint the part at the top left of this render red."
- "Supports only under the arch, nowhere else."
- "Put the seam on the back edge where nobody will see it."
- "Fuzzy skin on the grip, smooth everywhere else."
- "Which parts of this model are painted, and with what?"

**Texture**

- "Give the handle a knurled texture, only where I hold it, and bake it."
- "Put the brick pattern on the front face only, two layers deep, then slice it."
- "Which of my objects have texture layers that are painted but not baked yet?"

**Color and multi-material**

- "What colors can I mix from the four spools that are loaded?"
- "Give me the closest thing to #B7410E from these spools and add it as a slot."
- "Add the eight best mixes as new slots."
- "Match the project's filaments to what is actually in the material station."
- "Raise the flush volume from red to white, it's still pink."
- "Move the prime tower to the front left corner, out of the way."

**Settings**

- "It's a load-bearing PETG bracket. Set it up properly and tell me what you chose."
- "Three walls, 40% gyroid, and make the first 10 mm solid."
- "0.12 mm layers between 20 and 35 mm, where the text is. 0.28 everywhere else."
- "Adaptive layer height on the curved top."
- "Supports for the figure only, not the base."
- "Switch to the 0.6 mm nozzle profile."
- "Clone my PETG profile as 'PETG fast', raise the speeds 20%, and save it."
- "Brim ears on the four corners, 8 mm."
- "Turn on the colour-blind friendly colour set in Preferences."

**Slicing and checking**

- "Slice it. How long, how much filament, how many tool changes?"
- "Which of my four plates prints fastest?"
- "Is anything wrong with this plate?"
- "Why is the prime tower outside the printable area?"
- "Show me the sliced preview colored by speed."
- "Save this as ~/Prints/bracket-v3.3mf."
- "Export the G-code to my desktop."

**Printers**

- "Find the FlashForge on my network and add it."
- "Is the printer idle? What are the bed and chamber temperatures?"
- "Preheat nozzle two to 240 and turn the chamber light on."
- "Send it to the C5P."
- "List the files on the printer and print the last one again."

**When it goes wrong**

- "Undo that."
- "That looked wrong. Go back two steps and show me the plate."
- "Start a new project and load the last 3MF I saved."

## Built for agents

- **No dialog ever blocks a call.** Confirmations that would open a modal are answered with the
  safe choice and returned in the response as messages. File pickers are never opened; tools that
  need a path ask for one.
- **Warnings travel with the data.** Most responses carry the slicer's active warnings with a count,
  so an agent can confirm a problem is gone, not just that it stopped looking.
- **Vision is a first-class tool.** Renders from any camera, at any resolution, saved to a file or
  returned as base64 for clients without disk access. A render's camera can be handed back to
  `pick_facet` to turn a pixel into a facet.
  Close-ups with a raking light, a section through a part, a texture previewed before it is baked,
  its relief coloured by depth after, and a view compared with an earlier picture show what an edit did.
- **Read-back for everything it writes.** Paint coverage per part and per mode, per-object
  overrides, layer ranges, plate occupancy including brim and prime tower, live printer state.
- **Undo and redo** are tools too.
- **Any MCP client.** The usual transport is stdio to a small Python bridge (standard library only), HTTP
  from the bridge to the app. Claude Code picks it up from the repository's `.mcp.json`; anything else that speaks MCP
  works the same way. The app's own endpoint also speaks MCP's Streamable HTTP, so a client with that transport,
  such as Claude Code's `type: "http"` or the MCP TypeScript SDK, can connect to a running OrcaMCP without the bridge.
- **Local.** The app, the bridge and the printer connection all live on your network.

## Quick start

1. **Get the app.** Download a [release](https://github.com/okets/OrcaMCP/releases) or
   [build from source](docs/setup/building.md).

2. **Connect your AI app.** In OrcaMCP, open Preferences, MCP Clients, and press Connect beside
   Claude Desktop, Claude Code, Codex (the desktop app, the CLI and the IDE extension share its
   config), Cursor, Windsurf, Cline or GitHub Copilot, then restart that app. No Python to install:
   the entry runs the bridge with the Python OrcaMCP ships, and OrcaMCP keeps the entry current when
   it is updated or moved. On the Linux AppImage the entry uses your system's `python3` (3.9 or newer).

   Working in this repository with Claude Code, the included `.mcp.json` runs the repository's bridge
   with your own `python3` instead.

   Or connect to a running OrcaMCP over HTTP, without the bridge:

   ```bash
   claude mcp add --transport http orca-slicer http://127.0.0.1:13618/mcp
   ```

   That reaches the one window on that port, and only while it runs, with the app's 117 tools. The
   bridge adds four of its own (`start_orca`, `wait_for_slice`, `list_instances`, `select_instance`)
   and answers while the app is down, so it stays the recommended way. See
   [Configuration](docs/setup/configuration.md).

3. **Ask it to start the slicer.** The bridge's `start_orca` tool launches the app, so "start
   Orca" is a valid first message. To check by hand:

   ```bash
   curl -s http://localhost:13618/mcp | jq .
   ```

4. **Talk to it.**

   ```
   "What's on the plate?"
   "Load ~/Downloads/bracket.step and show me it from the front."
   "Three walls, 30% infill, tree supports. Slice it and tell me how long."
   ```

## Printer support

Sending a job goes through OrcaSlicer's own print-host support, so every host OrcaSlicer can send
to works here: OctoPrint, Klipper and Moonraker, Bambu, Prusa, FlashForge and the rest. Live
status and printer control are available where the host exposes them.

### FlashForge Creator 5 and Creator 5 Pro

The Creator 5 Pro is my main printer, so these two machines are fully supported and will stay
maintained: this is the slicer I print with every day. The aim is a better experience than the
stock software. You get a device console built around what the printer actually exposes, with all
four nozzles, the material station in its real colors, live job progress and the camera; four-tool
workflows with color mixing; material mapping that reads what is loaded; and current OrcaSlicer
underneath rather than a vendor fork that trails it. Everything runs over the printer's own local
API, with no cloud account and no closed network plugin. Details, limits and setup are in
[FlashForge Creator 5 and Creator 5 Pro](docs/printers/flashforge-creator-5.md).

## Tools

121 tools, by category: 117 in the app, and 4 the bridge answers itself. Parameters and examples
for each are in the [tools reference](docs/tools/reference.md).

| Category | Tools |
|----------|-------|
| **Scene** | `export_3mf`, `export_stl`, `get_scene_info`, `load_project`, `new_project`, `restore_unsaved_items`, `save_project` |
| **Models** | `add_primitive_object`, `add_volume`, `arrange_objects`, `assemble_objects`, `auto_orient`, `get_mesh_health`, `get_object_components`, `get_object_info`, `invalidate_cut_info`, `load_model`, `merge_parts`, `mesh_boolean`, `reload_from_disk`, `rename_object`, `repair_mesh`, `replace_volume_with_file`, `set_object_printable`, `set_volume_type`, `split_object` |
| **Transforms** | `clone_object`, `cut_object`, `delete_object`, `drop_to_bed`, `fill_bed_with_instances`, `flatten_object`, `mirror_object`, `move_object`, `rotate_object`, `scale_object`, `set_instance_count`, `transform_objects` |
| **Plates** | `add_plate`, `delete_plate`, `order_objects`, `select_plate`, `set_plate_settings`, `set_prime_tower_position` |
| **Config** | `apply_config`, `clone_preset`, `delete_preset`, `get_config_values`, `get_edited_presets`, `get_preferences`, `get_presets`, `get_valid_config_keys`, `install_presets`, `reset_preset`, `save_preset`, `select_preset`, `set_preferences` |
| **Per-object** | `get_object_config`, `reset_object_config`, `set_object_config` |
| **Layer ranges** | `delete_object_layer_range`, `get_object_layer_ranges`, `set_object_layer_range` |
| **Filaments and color** | `add_filament_slot`, `auto_calc_flush_volumes`, `delete_filament_slot`, `delete_mixed_filament`, `get_color_palette`, `get_filaments`, `get_flush_volumes`, `get_toolchanger_config`, `set_filament_color`, `set_flush_volumes`, `set_mixed_filament`, `set_object_filament`, `suggest_color_mix` |
| **Painting** | `clear_object_paint`, `get_object_paint`, `paint_object`, `pick_facet`, `remap_paint`, `set_brim_ears` |
| **Texture displacement** | `bake_texture_displacement`, `delete_user_texture`, `get_texture_displacement`, `get_texture_library`, `get_texture_unwrap`, `prepare_texture_mesh`, `set_texture_displacement`, `set_texture_unwrap` |
| **Slicing** | `add_layer_gcode`, `cancel_slice`, `delete_layer_gcode`, `export_gcode`, `get_print_estimate`, `get_slicing_status`, `slice_all` |
| **Adaptive layers** | `apply_adaptive_layer_height`, `clear_adaptive_layer_height` |
| **Vision** | `get_preview_base64`, `render_plate_view`, `set_gcode_view_type`, `show_view` |
| **Printers** | `add_physical_printer`, `discover_printers`, `get_printer_status`, `get_printers`, `list_printer_files`, `match_project_to_printer`, `print_printer_file`, `printer_control`, `select_printer`, `send_to_printer` |
| **History** | `redo`, `undo` |
| **Info** | `get_server_info`, `quit_app` |
| **Bridge only** | `list_instances`, `select_instance`, `start_orca`, `wait_for_slice` |

## Architecture

```
┌─────────────────┐     stdio     ┌──────────────────┐     HTTP      ┌─────────────┐
│   MCP client    │ ◄───────────► │ orcamcp-bridge   │ ◄───────────► │  OrcaMCP    │
│ (Claude Code…)  │               │    (Python)      │               │ 13618-13627 │
└─────────────────┘               └──────────────────┘               └─────────────┘
         ▲                                                                  ▲
         └─────────────────── Streamable HTTP, no bridge ───────────────────┘
```

The server is embedded in the application because rendering and most model operations must run
on the GUI thread. The bridge exists because a GUI application cannot own stdio; a client that
speaks Streamable HTTP can skip it and talk to the app's `/mcp` endpoint directly. See the
[architecture overview](docs/architecture/overview.md) and the
[threading model](docs/architecture/threading-model.md).

## Documentation

| Document | Description |
|----------|-------------|
| [Tools reference](docs/tools/reference.md) | Every tool, with parameters and examples |
| [Workflows](docs/tools/workflows.md) | Common multi-tool patterns |
| [Printers](docs/printers/) | FlashForge Creator 5 support and the LAN API |
| [Architecture](docs/architecture/) | System design, threading model, transport layer |
| [ADRs](docs/adr/) | Architecture decision records |
| [Setup](docs/setup/) | Building, configuration, troubleshooting |
| [Contributing](docs/contributing/) | Adding tools, code style |
| [CLAUDE.md](CLAUDE.md) | Quick reference for coding agents working on this repository |

## Building from source

```bash
git clone https://github.com/okets/OrcaMCP.git
cd OrcaMCP
./build_release_macos.sh -s -x    # macOS
./build_release.sh                # Linux
```

See the [building guide](docs/setup/building.md) for Windows and for the dependency build.

## Configuration

| Variable | Default | Description |
|----------|---------|-------------|
| `ORCAMCP_HOST` | `127.0.0.1` | OrcaSlicer HTTP host; the app listens on 127.0.0.1 only |
| `ORCAMCP_PORT` | unset | The port whose OrcaMCP a session uses, and no other. Several can run at once, each on its own port from 13618; agents list and choose them with `list_instances` and `select_instance` |
| `ORCAMCP_TIMEOUT` | `120` | Request timeout in seconds |
| `ORCAMCP_DEBUG` | unset | Debug logging to stderr |

See the [configuration guide](docs/setup/configuration.md) for more.

## Project origin

OrcaMCP is a fork of [OrcaSlicer](https://github.com/SoftFever/OrcaSlicer) that tracks upstream
and adds the embedded MCP server, the FlashForge Creator 5 support, and the color-mixing tools.

## License

GNU Affero General Public License v3.0, the same license as OrcaSlicer. See
[LICENSE.txt](LICENSE.txt).

## Acknowledgments

- [OrcaSlicer](https://github.com/SoftFever/OrcaSlicer), the slicer this project is built on
- [Anthropic](https://anthropic.com), for the Model Context Protocol specification
- [PrusaSlicer](https://github.com/prusa3d/PrusaSlicer) and
  [BambuStudio](https://github.com/bambulab/BambuStudio), the upstream slicer projects

## Contributing

Contributions are welcome. See [adding new tools](docs/contributing/adding-tools.md) and
[code style](docs/contributing/code-style.md).

## Support

- [GitHub Issues](https://github.com/okets/OrcaMCP/issues)
- [docs/](docs/)
