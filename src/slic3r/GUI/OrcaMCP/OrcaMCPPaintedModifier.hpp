// src/slic3r/GUI/OrcaMCP/OrcaMCPPaintedModifier.hpp
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include "OrcaMCPPaintModel.hpp"

// The decisions of the painted-modifier forms of the paint and part tools apart from the app, so they
// are tested without it (tests/slic3rutils/test_painted_modifier_paint.cpp). A painted modifier
// (ModelVolumeType::PAINTED_MODIFIER, upstream) is a volume that shares the mesh and placement of the
// model part it is painted on and applies its own settings to that painted region; its paint is the
// volume's own FacetsAnnotation (painted_modifier_facets), so the PaintMode::PaintedModifier writes go
// through the same machinery as the other modes. Which volume a call addresses, which host it paints
// over, what a depth value may be, and what a refusal says are all here; the tools (OrcaMCPPaintTools.cpp,
// OrcaMCPPartTools.cpp) run the object list's and the gizmo's own actions.

namespace Slic3r {
class ModelObject;
class ModelVolume;
enum class ModelVolumeType : int;
namespace GUI { namespace OrcaMCP {

// Every painted modifier's volume_id (its index into object.volumes), ascending.
std::vector<int> painted_modifier_ids(const ModelObject& object);

// The volume_id of the model part a painted modifier is painted on, -1 when it has none (the part was
// deleted, or set_volume_type turned it into something that is not a part).
int host_volume_id(const ModelObject& object, const ModelVolume& painted_modifier);

// Make the object's painted modifiers follow the mesh and placement of their hosts, as the app does
// before every slice and save (ModelObject::sync_painted_modifiers): a host whose mesh changed (a
// repair, a reload, a bake) leaves its modifiers on the old facets, and a paint or a read there would
// address facets the host no longer has. Nothing happens when the object has none. Returns whether
// anything moved. Main thread; takes no undo step, as the app's own sync does.
bool ensure_painted_modifiers_synced(ModelObject& object);

// Why a `mode: painted_modifier` call cannot address `volume_id`, or nothing: it must name one of the
// object's painted modifiers, left out only when there is nothing to name (then the refusal is the
// call that creates one; with modifiers present, it is the volume_id to add). A modifier whose host is
// no longer a part is refused with the gizmo's own words for it, and the delete that removes it.
std::optional<std::string> painted_modifier_target_refusal(int object_id, const ModelObject& object, std::optional<int> volume_id);

// The `depth_mm` of a call, when it gives one: a number from 0 to 1000 inclusive (the gizmo's Depth
// field, BBLDragFloat ... 0.f, 1000.f); 0 reaches across the part to its nearest unpainted surface.
// Anything else is refused, never clamped; `out` holds the depth when the refusal is nothing.
std::optional<std::string> read_depth_mm(const nlohmann::json& params, std::optional<float>& out);

// add_volume's `type: painted_modifier` arguments: which part to paint a modifier over (the first
// model part, what the object list's Add Painted Modifier takes when nothing is given), and the depth.
struct PaintedModifierRequest
{
    int                 host_volume_id;
    std::optional<float> depth_mm;
};

// Read them, or the refusal: the host must be a model part (upstream's rule), `depth_mm` its range, and
// the type takes no `shape`, `size` or `file_path` -- it shares the host's mesh.
std::variant<PaintedModifierRequest, std::string> read_painted_modifier_request(int object_id, const ModelObject& object,
                                                                                const nlohmann::json& params);

// Why `host_volume_id` or `depth_mm` cannot be given with another add_volume `type`: they belong to
// type painted_modifier alone. Nothing for that type, and for any other with neither argument.
std::optional<std::string> painted_modifier_argument_refusal(const std::string& type_name, const nlohmann::json& params);

// What a painted modifier adds to its get_object_info volume row: {host_volume_id (null when the host
// is gone), depth_mm, painted (its facets are not empty), settings (the keys of its own config)}.
// An empty object for any other volume. Cheap: no selector is built.
nlohmann::json painted_modifier_row_fields(const ModelObject& object, std::size_t volume_idx);

// How much of the volume's host surface its paint claims: {painted_facets, coverage_percent} of state
// painted. Builds a selector over the mesh, so it is asked for only where a response reports coverage.
nlohmann::json painted_modifier_coverage_json(const ModelVolume& painted_modifier);
// The same from paint already read (a write's own `painted`, computed off the main thread).
nlohmann::json painted_modifier_coverage_json(const std::vector<PaintedStateInfo>& painted);

// The painted modifiers on volume `volume_id` that a change of its type to `to` would leave without a
// part to paint on: them, when `to` is not MODEL_PART (call this before the change); none otherwise.
std::vector<int> painted_modifiers_orphaned_by_type_change(const ModelObject& object, int volume_id, ModelVolumeType to);

// The first model part's volume_id, the part the object list's Add Painted Modifier menu paints when no part is
// chosen; -1 when the object has none.
int first_model_part_id(const ModelObject& object);

// The channel a read or clear call's target follows: mode painted_modifier addresses painted modifiers, every
// other mode (or none, or one that does not parse: the caller's own parse refuses it) the model parts.
PaintChannel target_channel_of(const nlohmann::json& params);

// ---- paint_object's painted_modifier arguments ----

// Why a paint_object call without a selection cannot run, or nothing: every mode needs one, but mode
// painted_modifier with depth_mm alone changes the depth and paints nothing (the gizmo's Depth field).
std::optional<std::string> missing_selection_refusal(const PaintChannel& channel, bool has_selection, bool has_depth);

// Why paint_object's depth_mm cannot be taken, or nothing: it belongs to mode painted_modifier, within the
// gizmo's range (read_depth_mm).
std::optional<std::string> depth_argument_refusal(const PaintChannel& channel, const nlohmann::json& params);

// Why a paint_object call without a selection cannot carry a selection's arguments (box, sphere, bands, seed, view,
// component, state, ...): a depth-only call would change the depth and paint nothing, reading as a paint that worked.
// Nothing when none is given.
std::optional<std::string> stray_selection_argument_refusal(const nlohmann::json& params);

// Why a paint_object call cannot carry a seed fill's arguments its selection does not read: angle belongs to selection
// "connected" (the smart fill's edge angle), plane_distance_mm and connected_only to "planar" (the planar fill's plane
// offset and connected faces, which the gizmo shows in planar mode only). Named rather than ignored: each changes what
// a seed fills, so an agent that believes one took effect paints the wrong region. Nothing when none is out of place.
std::optional<std::string> seed_fill_argument_refusal(const std::string& selection, const nlohmann::json& params);

// Why selection state cannot unpaint a painted modifier's painted facets (from 1 to 0): what is left is split facets
// with nothing painted, which reads as painted; clear_object_paint resets it. Nothing for any other mode or mapping.
std::optional<std::string> painted_modifier_unpaint_refusal(const PaintChannel& channel, int from, int to);

// The volume a connected fill's facet seed starts on: pick_facet names the part a ray hit, which for a painted
// modifier is its host -- the same mesh and the same facet numbers -- so in mode painted_modifier a seed on the
// host of `painted_modifier_id` is that modifier's. Any other seed is left as given.
int seed_volume_for_mode(const ModelObject& object, const PaintChannel& channel, int painted_modifier_id, int seed_volume_id);

}} // namespace GUI::OrcaMCP
} // namespace Slic3r
