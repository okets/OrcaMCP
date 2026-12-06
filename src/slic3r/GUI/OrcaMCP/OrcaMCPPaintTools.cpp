// src/slic3r/GUI/OrcaMCP/OrcaMCPPaintTools.cpp
#include "OrcaMCPServer.hpp"
#include "OrcaMCPCommon.hpp"
#include "OrcaMCPPaintModel.hpp"
#include "OrcaMCPPaintedModifier.hpp"
#include "OrcaMCPPaintSelect.hpp"
#include "OrcaMCPFilamentModel.hpp"
#include "OrcaMCPNextSteps.hpp"
#include "OrcaMCPJsonRpcError.hpp"
#include "OrcaMCPPartEdits.hpp"
#include "OrcaMCPPartTools.hpp"
#include "OrcaMCPTextureBakeTools.hpp"
#include "OrcaMCPTextureDisplacement.hpp"
#include "OrcaMCPUserView.hpp"

#include "slic3r/Utils/FixModelByCgal.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/Utils/ThreadCancel.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/Gizmos/GLGizmosManager.hpp"
#include "slic3r/GUI/Camera.hpp"
#include "slic3r/GUI/TextureDisplacementObject.hpp"
#include "slic3r/GUI/PartPlate.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "libslic3r/BrimEarsPoint.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

using namespace Slic3r::GUI;
using namespace Slic3r::GUI::OrcaMCP;

namespace {

// Every number and every integer id in this file is read through one of these two, so a caller
// gets the same kind of message wherever it mistypes a scalar. The alternative -- a bare
// get<double>() or a typed json::value -- throws nlohmann's type_error.302 ("type must be number,
// but is string"), which the dispatcher catches and forwards verbatim: safe, but it names neither
// the field nor what would have been accepted, and this batch exists to give agents actionable
// errors. parse_double_param/parse_integer_param also accept the stringified spelling a client
// with a cached older schema sends ("110", "2"), which is the same leniency parse_boolean_param
// already applied to `replace` and `append` in this file.
bool parse_number_field(const nlohmann::json& value, const std::string& what, double& out, std::string& error)
{
    if (parse_double_param(value, out))
        return true;
    // One message for every rejection parse_double_param makes -- not a number at all, a
    // non-finite one, or a hex spelling -- because "finite number" describes what is wanted in
    // all three cases and the field name is what the caller actually needs here.
    error = what + " must be a finite number";
    return false;
}

// Optional integer parameter: absent leaves `fallback`. Kept integral -- parse_integer_param
// refuses 1.5 -- because every caller of this reads an index, and rounding an index is how a
// caller ends up painting a different object than it asked for.
bool parse_integer_field(const nlohmann::json& params, const char* key, int fallback, int& out, std::string& error)
{
    out = fallback;
    if (!params.contains(key))
        return true;
    if (!parse_integer_param(params[key], out)) {
        error = std::string(key) + " must be a whole number";
        return false;
    }
    return true;
}

// What a tool needs resolved out of its parameters. Defaulted to the paint tools' needs, which
// three of the four have; the one exception states itself at its call site.
struct PaintTargetNeeds
{
    // Read volume_id, collect the object's model parts, and fail an object that has none. Only a
    // tool that writes or reads facet paint needs that -- set_brim_ears addresses the object as a
    // whole (brim_points live on the ModelObject), so requiring it a surface to paint would refuse
    // an object it could serve perfectly well, over a parameter its schema does not even declare.
    bool volumes = true;
    // Read instance_id: which instance's transform the caller's coordinates are read through. A
    // tool whose request and response carry no coordinates at all has no frame to choose, and
    // validating the parameter anyway lets it reject a call it could have served.
    bool instance = true;
    // Mode painted_modifier without volume_id: every painted modifier of the object (none is a target with no
    // volumes, not an error) -- what a read or a clear addresses. A paint names one. Last: call sites brace-initialise
    // the fields above by position.
    bool every_painted_modifier = false;
};

// Main thread only. Reads object_id (required), and -- each only when the caller says it needs it
// -- instance_id (optional, default 0) and volume_id (optional, -1 = every model part).
//
// A tool that writes paint validates through here first and only then takes its undo snapshot
// (the set_object_printable / set_object_filament shape), and follows the write with
// refresh_after_paint below, which carries the GUI bookkeeping every such write owes.
// mode painted_modifier: exactly the painted modifier volume_id names, painted over its own mesh and frame, which
// are its host's once synced (the app syncs before every slice and save; a host repaired or reloaded since would
// otherwise leave the paint on facets the host no longer has).
bool resolve_painted_modifier_target(const nlohmann::json& params, PaintTarget& out, std::string& error, bool every_when_unnamed)
{
    ensure_painted_modifiers_synced(*out.object);
    std::optional<int> volume_id;
    if (params.contains("volume_id")) {
        int id = -1;
        if (!parse_integer_field(params, "volume_id", -1, id, error))
            return false;
        if (id != -1) // -1 means every part, which names no painted modifier
            volume_id = id;
    }
    if (!volume_id && every_when_unnamed) {
        for (const int id : painted_modifier_ids(*out.object)) {
            out.volumes.push_back(out.object->volumes[std::size_t(id)]);
            out.volume_ids.push_back(id);
        }
        return true;
    }
    if (const auto refusal = painted_modifier_target_refusal(out.object_id, *out.object, volume_id)) {
        error = *refusal;
        return false;
    }
    out.volumes.push_back(out.object->volumes[std::size_t(*volume_id)]);
    out.volume_ids.push_back(*volume_id);
    return true;
}

bool resolve_paint_target(const nlohmann::json&  params,
                          PaintTarget&           out,
                          std::string&           error,
                          const PaintTargetNeeds needs   = {},
                          const PaintChannel&    channel = PaintMode::Color)
{
    // The app's own Repair lets calls through its dialog while it works out the repair, and gives the
    // painting it captured to the repaired parts; paint written meanwhile is remapped in place, but a
    // repair_mesh refuses then too, and so does a paint write.
    if (Slic3r::cgal_repair_dialog_running()) {
        error = "The app is running its own mesh repair, so no paint was written: call again once it has finished";
        return false;
    }
    int object_id = -1;
    out.object    = resolve_object_id(params, wxGetApp().plater()->model(), object_id, error);
    if (out.object == nullptr)
        return false;
    out.object_id = object_id;

    if (needs.instance) {
        int instance_id = 0;
        if (!parse_integer_field(params, "instance_id", 0, instance_id, error))
            return false;
        if (instance_id < 0 || instance_id >= int(out.object->instances.size())) {
            error = "Invalid instance_id " + std::to_string(instance_id) + ": the object has " +
                    std::to_string(out.object->instances.size()) + " instances";
            return false;
        }
        out.instance_idx = std::size_t(instance_id);
    }

    if (!needs.volumes)
        return true;
    if (channel.mode == PaintMode::PaintedModifier)
        return resolve_painted_modifier_target(params, out, error, needs.every_painted_modifier);

    int volume_id = -1;
    if (!parse_integer_field(params, "volume_id", -1, volume_id, error))
        return false;
    if (volume_id < -1) {
        error = "Invalid volume_id " + std::to_string(volume_id) +
                ": use a 0-based part index, or omit it (or pass -1) for every part of the object";
        return false;
    }
    if (volume_id >= 0) {
        if (volume_id >= int(out.object->volumes.size())) {
            error = "Invalid volume_id " + std::to_string(volume_id) + ": the object has " +
                    std::to_string(out.object->volumes.size()) + " volumes";
            return false;
        }
        Slic3r::ModelVolume* mv = out.object->volumes[std::size_t(volume_id)];
        // Only a model part has a printed surface. A modifier, a support blocker or a negative
        // volume carries the same annotation members but nothing reads them, so painting one
        // would report success and change nothing the caller can see.
        if (!mv->is_model_part()) {
            error = "volume_id " + std::to_string(volume_id) +
                    " is not a model part, so it has no surface to paint";
            return false;
        }
        out.volumes.push_back(mv);
        out.volume_ids.push_back(volume_id);
    } else {
        for (int i = 0; i < int(out.object->volumes.size()); ++i)
            if (out.object->volumes[std::size_t(i)]->is_model_part()) {
                out.volumes.push_back(out.object->volumes[std::size_t(i)]);
                out.volume_ids.push_back(i);
            }
        if (out.volumes.empty()) {
            error = "Object " + std::to_string(object_id) + " has no model parts to paint";
            return false;
        }
    }
    return true;
}

// The slot (0..7) texture_layer names: a whole number in the panel's range.
bool read_texture_slot(const nlohmann::json& value, int& slot, std::string& error)
{
    if (!parse_integer_param(value, slot) || slot < 0 || slot >= int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS)) {
        error = "texture_layer must be a whole number from 0 to " + std::to_string(int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1);
        return false;
    }
    return true;
}

const char* const UNKNOWN_MODE_MESSAGE = "Unknown mode; expected color, support, seam, fuzzy_skin, texture or painted_modifier";

// The annotation a paint_object call addresses: `mode` (default color) and, for texture, `texture_layer`.
// texture_layer is the slot (0..7) of a layer of the object's texture displacement stack, and belongs to mode texture only.
bool parse_paint_channel(const nlohmann::json& params, PaintChannel& out, std::string& error)
{
    PaintMode mode = PaintMode::Color;
    if (params.contains("mode") &&
        !(params["mode"].is_string() && parse_paint_mode(params["mode"].get<std::string>(), mode))) {
        error = UNKNOWN_MODE_MESSAGE;
        return false;
    }
    if (mode != PaintMode::Texture) {
        if (params.contains("texture_layer")) {
            error = "texture_layer belongs to mode texture: it names the layer whose paint this call writes";
            return false;
        }
        out = PaintChannel(mode);
        return true;
    }
    if (!params.contains("texture_layer")) {
        error = "mode texture needs texture_layer: the slot (0-" + std::to_string(int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1) +
                ") of one of the object's texture displacement layers";
        return false;
    }
    int slot = -1;
    if (!read_texture_slot(params["texture_layer"], slot, error))
        return false;
    out = PaintChannel::texture(slot);
    return true;
}

// Why a texture paint cannot be written now: a bake or another job running on the UI worker would reset the mask it
// captured, and the slot must hold a layer, or the mask would apply to nothing. Nothing for the other modes.
std::optional<std::string> texture_paint_refusal(const PaintChannel& channel, const Slic3r::ModelObject& object, int object_id, const std::string& tool)
{
    if (channel.mode != PaintMode::Texture)
        return std::nullopt;
    if (const auto refusal = edit_job_refusal(!wxGetApp().plater()->get_ui_job_worker().is_idle(), tool))
        return refusal;
    const Slic3r::ModelVolume* owner = texture_stack_owner(object);
    const auto has_layer = [&](const Slic3r::TextureDisplacementLayer& layer) { return layer.slot == channel.texture_layer; };
    if (owner == nullptr || std::none_of(owner->texture_displacement_layers.begin(), owner->texture_displacement_layers.end(), has_layer))
        return "Object " + std::to_string(object_id) + " has no texture displacement layer in slot " +
               std::to_string(channel.texture_layer) + ", so there is nothing for its paint to apply: add a layer first (set_texture_displacement, action add)";
    return std::nullopt;
}

// The GUI bookkeeping a texture paint write owes, what GLGizmoTextureDisplacement::update_model_object does: the
// object list's info items and the background process. Not the plate notification: the slicer never reads
// texture paint, so no plate loses its slice.
void refresh_after_texture_paint(const PaintTarget& target)
{
    wxGetApp().obj_list()->update_info_items(std::size_t(target.object_id));
    GLCanvas3D* canvas = wxGetApp().plater()->get_view3D_canvas3D();
    if (canvas && canvas->is_initialized())
        canvas->post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));
    wxGetApp().plater()->update();
}

// What a successful write adds to its answer for the channel: for texture the layer, whether the object now has
// paint a bake would apply, and the next step when the layer is painted nowhere.
void add_texture_answer(nlohmann::json& result, const PaintTarget& target, const PaintChannel& channel)
{
    if (channel.mode != PaintMode::Texture)
        return;
    result["texture_layer"] = channel.texture_layer;
    result["needs_bake"]    = needs_bake_fast(*target.object, texture_stack_owner(*target.object));
    add_next_steps(result, texture_paint_next_steps(target.object_id, channel.texture_layer,
                                                    slot_painted_fast(*target.object, channel.texture_layer), result["needs_bake"].get<bool>()));
    const int plate_index = object_plate_index(*wxGetApp().plater(), target.object_id);
    result["plate_index"] = plate_index;
    append_next_steps(result, texture_preview_next_steps(plate_index, target.object_id, result["needs_bake"].get<bool>()));
}

// The plate-frame bounding box of exactly the volumes a call paints, so a band range defaulted
// from it covers what is actually being painted rather than the whole object.
Slic3r::BoundingBoxf3 target_plate_bbox(const PaintTarget& target)
{
    Slic3r::BoundingBoxf3 bbox;
    for (Slic3r::ModelVolume* mv : target.volumes)
        bbox.merge(mv->mesh().transformed_bounding_box(
            volume_to_plate(*target.object, *mv, target.instance_idx)));
    return bbox;
}

// The union of boxes already computed per volume. Same result as target_plate_bbox over the same
// volumes, without a second pass over their vertices -- which is the point: paint_object computes
// the per-volume boxes on its worker thread and must not redo the work on the GUI thread.
Slic3r::BoundingBoxf3 merged_bbox(const std::vector<Slic3r::BoundingBoxf3>& boxes)
{
    Slic3r::BoundingBoxf3 bbox;
    for (const Slic3r::BoundingBoxf3& box : boxes)
        bbox.merge(box);
    return bbox;
}

// The plate-frame bounding box of every model part on an object, at one instance's transform.
// set_brim_ears needs this rather than target_plate_bbox above because it resolves no volumes
// of its own (PaintTargetNeeds::volumes is false for it -- brim ears are object-level, not tied
// to a model part): the box it reports has to come from the object directly.
Slic3r::BoundingBoxf3 object_plate_bbox(const Slic3r::ModelObject& object, std::size_t instance_idx)
{
    Slic3r::BoundingBoxf3 bbox;
    for (Slic3r::ModelVolume* mv : object.volumes)
        if (mv->is_model_part())
            bbox.merge(mv->mesh().transformed_bounding_box(volume_to_plate(object, *mv, instance_idx)));
    return bbox;
}

// One mode's paint on one volume, as the response reports it. Takes the report rather than the
// volume so that paint_object -- which computes it on a worker thread from the data it is about to
// write -- and the tools that read it back off the Model share one formatter.
nlohmann::json painted_json(PaintMode mode, const std::vector<PaintedStateInfo>& painted)
{
    nlohmann::json states = nlohmann::json::array();
    for (const PaintedStateInfo& info : painted) {
        nlohmann::json entry = {{"state", info.state},
                                {"label", paint_state_label(mode, info.state)},
                                {"facet_count", info.facet_count},
                                {"coverage_percent", info.area_ratio * 100.0}};
        entry["filament"] = mode == PaintMode::Color && info.state > 0
                                ? nlohmann::json(info.state)
                                : nlohmann::json(nullptr);
        states.push_back(entry);
    }
    return states;
}

nlohmann::json painted_json(const Slic3r::ModelVolume& mv, PaintMode mode)
{
    return painted_json(mode, read_volume_paint(mv, mode));
}

// The GUI bookkeeping a paint write owes. It lives here, once, because every tool that writes
// paint owes exactly the same and a copy per tool is how the four modes drift apart.
// GLGizmoMmuSegmentation::update_model_object does the same three things after its
// FacetsAnnotation::set (GLGizmoMmuSegmentation.cpp, update_model_object). Without them the
// annotation is correct in the data and invisible in the app: the object list keeps the info
// items it built before the paint existed, and the plate keeps a slice result computed without
// it, so the preview never shows the paint and nothing reslices. (The gizmo's fourth call,
// update_used_filaments, refreshes a cache internal to the gizmo and has no MCP equivalent.)
//
// Every instance is notified, not just the one whose frame the coordinates were read in. Paint
// lives on the ModelVolume, so it applies to every instance of the object, and instances can sit
// on different plates; notifying one would leave the other plates holding a slice result that no
// longer matches the model.
//
// ONLY SAFE AFTER A WRITE THAT LEAVES THE MESH GEOMETRY UNCHANGED, which paint does. If an
// instance's convex-hull bounding box moves, notify_instance_update re-homes it onto another plate
// and that branch can reach show_spiral_mode_settings_dialog (PartPlate.cpp, the spiral_mode check
// in the add_instance branch), a MessageDialog. These tools run without a suppression guard, and a
// modal opened inside run_on_main_thread blocks the GUI thread forever, so the MCP call never
// returns. Paint never moves a vertex, so the re-homing branch is unreachable from here.
void refresh_after_paint(const PaintTarget& target)
{
    Plater* plater = wxGetApp().plater();
    wxGetApp().obj_list()->update_info_items(std::size_t(target.object_id));
    plater->get_partplate_list().notify_object_instances_update(target.object_id);
    // Rescheduling the background process is what eventually makes the paint visible in the
    // preview. Guarded the way Plater.cpp guards its own canvas notifications: get_view3D_canvas3D
    // returns null only when the Plater pimpl is gone, and a canvas that exists but has not run its
    // first render has no event handler worth posting to yet.
    GLCanvas3D* canvas = plater->get_view3D_canvas3D();
    if (canvas && canvas->is_initialized())
        canvas->post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));
    plater->update();
}

// What a painted-modifier paint call adds to its answer: the modifier, its host, its depth, how much of the host's
// surface it claims (from `painted`, the paint as written, read off the main thread where the call has it), and the
// steps that make a modifier painted nowhere, or with no settings of its own, change something. Nothing for the
// other modes. Called after any other next steps, which it replaces (none apply to this mode).
void add_painted_modifier_answer(nlohmann::json& result, const PaintTarget& target, const PaintChannel& channel,
                                 const std::vector<PaintedStateInfo>& painted)
{
    if (channel.mode != PaintMode::PaintedModifier || target.volumes.empty())
        return;
    const Slic3r::ModelVolume& painted_modifier = *target.volumes.front();
    const int                  volume_id        = target.volume_ids.front();
    const nlohmann::json       coverage         = painted_modifier_coverage_json(painted);
    result["volume_id"]      = volume_id;
    result["host_volume_id"] = host_volume_id(*target.object, painted_modifier);
    result["depth_mm"]       = painted_modifier.painted_modifier_depth;
    result.update(coverage);
    add_next_steps(result, painted_modifier_paint_next_steps(target.object_id, volume_id, coverage["painted_facets"].get<int>() > 0,
                                                             !painted_modifier.config.empty()));
}

// A read or clear of mode painted_modifier on an object with none: nothing to report, and the call that adds one.
void add_no_painted_modifier_answer(nlohmann::json& result, const PaintTarget& target, const PaintSelection& selection)
{
    const bool asked = selection.named_mode && selection.modes == std::vector<PaintMode>{PaintMode::PaintedModifier};
    if (!asked || !target.volumes.empty())
        return;
    const int host = first_model_part_id(*target.object);
    if (host >= 0)
        add_next_steps(result, add_painted_modifier_next_steps(target.object_id, host));
}

// paint_object with mode painted_modifier and depth_mm but no selection: the gizmo's Depth field. One main-thread
// hop; an undo step, named as the gizmo names it, only when the depth changes.
nlohmann::json set_painted_modifier_depth(const nlohmann::json& params, const PaintChannel& channel)
{
    Plater*     plater = wxGetApp().plater();
    PaintTarget target;
    std::string error;
    if (!resolve_paint_target(params, target, error, {}, channel))
        return error_response(error);
    std::optional<float> depth;
    if (const auto refusal = read_depth_mm(params, depth); refusal || !depth)
        return error_response(refusal ? *refusal : "depth_mm is required here");
    Slic3r::ModelVolume* painted_modifier = target.volumes.front();
    const bool           changed          = *depth != painted_modifier->painted_modifier_depth;
    std::string          closed_tool;
    if (changed) {
        // An open paint panel is closed as the user closes it, right before the change and only for one.
        if (const auto failed = close_toolbar_tool_for_change(*plater, target.object_id, target.object->volumes.size(), closed_tool))
            return *failed;
        plater->take_snapshot(_u8L("Change painted modifier depth"));
        painted_modifier->painted_modifier_depth = *depth;
        refresh_after_paint(target);
    }
    nlohmann::json result = {{"status", "success"},
                             {"object_id", target.object_id},
                             {"object_name", target.object->name},
                             {"mode", paint_mode_name(channel.mode)},
                             {"depth_changed", changed},
                             {"annotation_changed", false},
                             {"active_warnings", get_active_warnings_json(plater)}};
    add_painted_modifier_answer(result, target, channel, read_volume_paint(*painted_modifier, PaintMode::PaintedModifier));
    if (painted_modifier->painted_modifier_facets.empty())
        result["info_messages"] = {"The depth changes nothing until the modifier is painted: paint_object with a selection paints it"};
    return with_closed_tool(std::move(result), closed_tool);
}

// paint_object without a selection: refused for every mode but a painted modifier's depth alone.
nlohmann::json paint_without_selection(const nlohmann::json& params)
{
    return run_on_main_thread([&params]() -> nlohmann::json {
        PaintChannel channel = PaintMode::Color;
        std::string  error;
        if (!parse_paint_channel(params, channel, error))
            return error_response(error);
        if (const auto refusal = depth_argument_refusal(channel, params))
            return error_response(*refusal);
        if (const auto refusal = missing_selection_refusal(channel, false, params.contains("depth_mm")))
            return error_response(*refusal);
        if (const auto refusal = stray_selection_argument_refusal(params))
            return error_response(*refusal);
        return set_painted_modifier_depth(params, channel);
    });
}

// How many filament slots the project has: the bound every colour write is checked against. GUI
// thread only -- it reads the preset bundle -- so every caller is inside a run_on_main_thread hop.
int filament_slot_count() { return int(wxGetApp().preset_bundle->filament_presets.size()); }

// A filament slot a caller asked to paint with. 0 means "unpainted" -- back to whatever filament
// the volume itself is assigned -- which is the colour-mode equivalent of state NONE.
bool validate_color_slot(int slot, std::string& error)
{
    error = color_slot_error(slot, filament_slot_count());
    return error.empty();
}

// The seed-filling selections: the fill starts at one facet of one part -- the caller's facet, or
// the one its plate point snapped onto. `connected` floods by edge angle, `planar` by the seed
// facet's plane; both share the seed's reading, scoping and reporting.
bool uses_seed(const std::string& selection) { return selection == "connected" || selection == "planar"; }

// One parsed paint_object call.
struct PaintRequest
{
    PaintMode              mode      = PaintMode::Color;
    // "bands" | "box" | "sphere" | "all" | "connected" | "planar" | "component"
    std::string            selection;
    PaintAxis              axis      = PaintAxis::Z;
    std::vector<PaintBand> bands;                     // resolved, even split already expanded
    double                 range_from = 0.0;
    double                 range_to   = 0.0;
    PaintBox               box;
    PaintSphere            sphere;
    int                    state     = 0;             // box / sphere / all / visible / connected / planar / component
    bool                   replace   = true;
    // selection == "connected" / "planar". A point seed is resolved to a facet before the fill
    // runs, so the fill itself always starts from (seed_volume_id, seed_facet).
    bool                   seed_by_point  = true;
    Slic3r::Vec3d          seed_point     = Slic3r::Vec3d::Zero();   // plate mm
    int                    seed_volume_id = -1;
    int                    seed_facet     = -1;
    double                 angle_deg      = kDefaultSeedFillAngleDeg;
    // selection == "planar": the plane offset and the connected limit, at the gizmo's defaults.
    double                 plane_distance_mm = kDefaultPlanarFillDistanceMm;
    bool                   connected_only    = kDefaultPlanarConnectedOnly;
    // selection == "component"
    int                    component      = -1;
    // selection == "visible": the view, and every model part of the object (what can hide a facet)
    VisibleView                 visible_view;
    PaintPlan                   occluders;
};

// Reads the one state a non-band selection paints with: `filament` in colour mode, `state` in
// the other three.
bool parse_single_state(const nlohmann::json& params, PaintMode mode, int& out, std::string& error)
{
    if (!parse_state_param(params, mode, k_paint_with, out, error))
        return false;
    return mode != PaintMode::Color || validate_color_slot(out, error);
}

bool read_vec3(const nlohmann::json& value, Slic3r::Vec3d& out, const std::string& what, std::string& error)
{
    if (!value.is_array() || value.size() != 3) {
        error = what + " must be an array of three numbers [x, y, z] in plate millimetres";
        return false;
    }
    // Per component, so a caller that mistyped one of the three is told which: the whole-array
    // message above cannot say that, and a bare get<double>() would name nothing at all.
    for (int i = 0; i < 3; ++i)
        if (!parse_number_field(value[std::size_t(i)], what + "[" + std::to_string(i) + "]", out[i], error))
            return false;
    return true;
}

bool parse_paint_request(const nlohmann::json& params,
                         PaintMode             mode,
                         const PaintTarget&    target,
                         PaintRequest&         out,
                         std::string&          error)
{
    out.mode    = mode;
    // json::value with a bool default throws type_error.302 on "replace": "false", which is what a
    // client with a stale schema sends; parse_boolean_param accepts that spelling. Anything it
    // cannot read is reported rather than silently taken as false -- replace decides whether the
    // existing paint survives, so guessing at it is the one thing not to do here.
    out.replace = true;
    if (params.contains("replace") && !parse_boolean_param(params["replace"], out.replace)) {
        error = "replace must be true or false";
        return false;
    }

    out.selection = params.value("selection", std::string());
    if (out.selection.empty()) {
        error = "selection is required: bands, box, sphere, all, visible, connected, planar, component or state";
        return false;
    }

    if (const auto refusal = seed_fill_argument_refusal(out.selection, params)) {
        error = *refusal;
        return false;
    }

    if (out.selection == "bands") {
        std::string axis_name = params.value("axis", std::string());
        if (!parse_paint_axis(axis_name, out.axis)) {
            error = "selection 'bands' needs an axis: x, y or z (plate axes)";
            return false;
        }

        const Slic3r::BoundingBoxf3 bbox = target_plate_bbox(target);
        const int                   row  = int(out.axis);
        out.range_from = bbox.min[row];
        out.range_to   = bbox.max[row];
        if (params.contains("from") && !parse_number_field(params["from"], "from", out.range_from, error))
            return false;
        if (params.contains("to") && !parse_number_field(params["to"], "to", out.range_to, error))
            return false;

        if (params.contains("bands")) {
            const nlohmann::json& raw = params["bands"];
            if (!raw.is_array() || raw.empty()) {
                error = "bands must be a non-empty array of {from, to, filament|state}";
                return false;
            }
            for (const nlohmann::json& entry : raw) {
                PaintBand band;
                if (!entry.contains("from") || !entry.contains("to")) {
                    error = "every band needs `from` and `to` in plate millimetres";
                    return false;
                }
                if (!parse_number_field(entry["from"], "band.from", band.from, error) ||
                    !parse_number_field(entry["to"], "band.to", band.to, error))
                    return false;
                if (!(band.to > band.from)) {
                    error = "band from " + std::to_string(band.from) + " to " + std::to_string(band.to) +
                            " is empty: `to` must exceed `from`";
                    return false;
                }
                if (!parse_single_state(entry, mode, band.state, error))
                    return false;
                out.bands.push_back(band);
            }
            // An explicit set defines its own range; report the span it actually covers.
            out.range_from = out.bands.front().from;
            out.range_to   = out.bands.front().to;
            for (const PaintBand& band : out.bands) {
                out.range_from = std::min(out.range_from, band.from);
                out.range_to   = std::max(out.range_to, band.to);
            }
            return true;
        }

        if (mode != PaintMode::Color) {
            error = std::string("mode '") + paint_mode_name(mode) +
                    "' has no even-split form: pass explicit `bands` with a `state` each. An even "
                    "split alternates filaments, which only means something in colour mode";
            return false;
        }
        if (!params.contains("filaments") || !params["filaments"].is_array() || params["filaments"].empty()) {
            error = "selection 'bands' needs either `filaments` (one 1-based slot per band, split "
                    "evenly) or explicit `bands`";
            return false;
        }
        std::vector<int> slots;
        for (const nlohmann::json& slot : params["filaments"]) {
            int value = 0;
            if (!parse_integer_param(slot, value)) {
                error = "every entry of `filaments` must be a whole number: a 1-based slot, or 0 "
                        "to unpaint";
                return false;
            }
            if (!validate_color_slot(value, error))
                return false;
            slots.push_back(value);
        }
        out.bands = make_even_bands(slots, out.range_from, out.range_to);
        if (out.bands.empty()) {
            error = "cannot split " + std::to_string(out.range_from) + ".." + std::to_string(out.range_to) +
                    " into " + std::to_string(slots.size()) +
                    " bands: `to` must exceed `from`. With no from/to the object's own extent along "
                    "the axis is used, so a zero span means the object is flat on that axis";
            return false;
        }
        return true;
    }

    if (out.selection == "box") {
        if (!params.contains("box") || !params["box"].contains("min") || !params["box"].contains("max")) {
            error = "selection 'box' needs box: {min: [x,y,z], max: [x,y,z]} in plate millimetres";
            return false;
        }
        if (!read_vec3(params["box"]["min"], out.box.min, "box.min", error) ||
            !read_vec3(params["box"]["max"], out.box.max, "box.max", error))
            return false;
        if (!paint_box_is_valid(out.box)) {
            error = "box.min must not exceed box.max on any axis";
            return false;
        }
        return parse_single_state(params, mode, out.state, error);
    }

    if (out.selection == "sphere") {
        if (!params.contains("sphere") || !params["sphere"].contains("center") ||
            !params["sphere"].contains("radius")) {
            error = "selection 'sphere' needs sphere: {center: [x,y,z], radius: n} in plate millimetres";
            return false;
        }
        if (!read_vec3(params["sphere"]["center"], out.sphere.center, "sphere.center", error))
            return false;
        if (!parse_number_field(params["sphere"]["radius"], "sphere.radius", out.sphere.radius, error))
            return false;
        if (!(out.sphere.radius > 0.0)) {
            error = "sphere.radius must be greater than zero";
            return false;
        }
        return parse_single_state(params, mode, out.state, error);
    }

    if (out.selection == "all" || out.selection == "visible")
        return parse_single_state(params, mode, out.state, error);

    if (uses_seed(out.selection)) {
        if (!params.contains("seed") || !params["seed"].is_object()) {
            error = "selection '" + out.selection + "' needs seed: {point: [x,y,z]} in plate millimetres, or "
                    "seed: {volume_id, facet} from pick_facet";
            return false;
        }
        const nlohmann::json& seed = params["seed"];
        if (seed.contains("point")) {
            out.seed_by_point = true;
            if (!read_vec3(seed["point"], out.seed_point, "seed.point", error))
                return false;
        } else if (seed.contains("facet")) {
            out.seed_by_point = false;
            if (!parse_integer_param(seed["facet"], out.seed_facet) || out.seed_facet < 0) {
                error = "seed.facet must be a non-negative integer";
                return false;
            }
            // With exactly one part in scope the caller needs only the facet, so the part it
            // already named through volume_id is the seed's. Taking its real id rather than a
            // flat 0 is what makes `volume_id: 2` + `seed: {facet: n}` paint part 2 instead of
            // matching no part at all and reporting a success that painted nothing.
            out.seed_volume_id = target.volume_ids.size() == 1 ? target.volume_ids.front() : 0;
            if (seed.contains("volume_id") &&
                (!parse_integer_param(seed["volume_id"], out.seed_volume_id) || out.seed_volume_id < 0)) {
                error = "seed.volume_id must be a non-negative integer";
                return false;
            }
        } else {
            error = "seed needs either point or facet";
            return false;
        }
        if (out.selection == "connected") {
            if (params.contains("angle")) {
                if (!parse_number_field(params["angle"], "angle", out.angle_deg, error))
                    return false;
                if (out.angle_deg <= 0.0 || out.angle_deg >= 180.0) {
                    error = "angle must be between 0 and 180 degrees (exclusive); the gizmo's default is 30";
                    return false;
                }
            }
        } else { // planar
            if (params.contains("plane_distance_mm")) {
                if (!parse_number_field(params["plane_distance_mm"], "plane_distance_mm", out.plane_distance_mm, error))
                    return false;
                if (out.plane_distance_mm < kPlanarFillMinDistanceMm || out.plane_distance_mm > kPlanarFillMaxDistanceMm) {
                    error = "plane_distance_mm must be between 0 and 10 mm, the gizmo's plane-offset range; 0 = the "
                            "seed facet's own plane";
                    return false;
                }
            }
            if (params.contains("connected_only") && !parse_boolean_param(params["connected_only"], out.connected_only)) {
                error = "connected_only must be true or false";
                return false;
            }
        }
        return parse_single_state(params, mode, out.state, error);
    }

    if (out.selection == "component") {
        if (!params.contains("component") || !parse_integer_param(params["component"], out.component) ||
            out.component < 0) {
            error = "selection 'component' needs component: <id> from get_object_components";
            return false;
        }
        // Component ids are per volume; with several parts in scope the id is ambiguous.
        if (target.volumes.size() != 1) {
            error = "selection 'component' needs exactly one part in scope: pass volume_id (the "
                    "object has " + std::to_string(target.volumes.size()) + " parts)";
            return false;
        }
        return parse_single_state(params, mode, out.state, error);
    }

    error = "Unknown selection '" + out.selection +
            "': expected bands, box, sphere, all, visible, connected, planar, component or state";
    return false;
}

// The same object and instance with every model part as the volumes: what can hide a facet. Another instance of
// the object, or another object, never does, as in the texture panel.
PaintTarget all_model_parts(const PaintTarget& target)
{
    PaintTarget everything;
    everything.object       = target.object;
    everything.object_id    = target.object_id;
    everything.instance_idx = target.instance_idx;
    for (int i = 0; i < int(target.object->volumes.size()); ++i)
        if (target.object->volumes[std::size_t(i)]->is_model_part()) {
            everything.volumes.push_back(target.object->volumes[std::size_t(i)]);
            everything.volume_ids.push_back(i);
        }
    return everything;
}

// A facet seed for connected or planar: its part is one of the parts in scope and the facet is one of its facets,
// both known from the call alone, so a miss is refused before anything is done (a point seed always lands on a part).
bool seed_in_scope(const PaintRequest& request, const PaintTarget& target, std::string& error)
{
    std::string ids;
    for (std::size_t i = 0; i < target.volumes.size(); ++i) {
        ids += (ids.empty() ? "" : ", ") + std::to_string(target.volume_ids[i]);
        if (target.volume_ids[i] != request.seed_volume_id)
            continue;
        const std::size_t facets = target.volumes[i]->mesh().its.indices.size();
        if (std::size_t(request.seed_facet) < facets)
            return true;
        error = "seed.facet " + std::to_string(request.seed_facet) + " is out of range for volume " +
                std::to_string(request.seed_volume_id) + " (" + std::to_string(facets) + " facets)";
        return false;
    }
    error = "seed.volume_id " + std::to_string(request.seed_volume_id) + " is not in scope: this call addresses volume_id " + ids;
    return false;
}

// The named views selection "visible" takes, with "current": the 3D view's camera now.
const std::vector<std::string>& visible_view_names()
{
    static const std::vector<std::string> names = {"iso", "top", "bottom", "front", "back", "left", "right", "current"};
    return names;
}

// selection "visible": the view the facets are tested against, in plate axes (a named view or the vector it looks
// along, orthographic; current: the 3D view's camera, type and eye included), optionally clipped to a texture
// layer's projection frame, and every model part of the object as what can hide a facet. Main thread: it reads
// the camera and the model.
bool capture_visible_view(const nlohmann::json& params, const PaintTarget& target, PaintRequest& request, std::string& error)
{
    const std::string shape = "selection 'visible' needs view: {direction: iso, top, bottom, front, back, left, right or current} "
                              "or {vector: [x, y, z]}, the direction the view looks along in plate axes; frame_layer adds a texture layer's "
                              "projection frame";
    if (!params.contains("view") || !params["view"].is_object()) {
        error = shape;
        return false;
    }
    const nlohmann::json& view = params["view"];
    for (auto it = view.begin(); it != view.end(); ++it)
        if (it.key() != "direction" && it.key() != "vector" && it.key() != "frame_layer") {
            error = "view has no key \"" + it.key() + "\". Its keys: direction, vector, frame_layer";
            return false;
        }
    if (view.contains("direction") == view.contains("vector")) {
        error = shape;
        return false;
    }
    VisibleView& out = request.visible_view;
    if (view.contains("direction")) {
        const std::string name = view["direction"].is_string() ? view["direction"].get<std::string>() : std::string();
        if (std::find(visible_view_names().begin(), visible_view_names().end(), name) == visible_view_names().end()) {
            error = "view.direction must be one of iso, top, bottom, front, back, left, right or current";
            return false;
        }
        if (name == "current") {
            const Camera& camera = wxGetApp().plater()->get_camera();
            out.ortho            = camera.get_type() == Camera::EType::Ortho;
            out.forward          = camera.get_dir_forward();
            out.eye              = camera.get_position();
        } else {
            Camera camera;
            camera.select_view(camera_named(name)->direction);
            out.ortho   = true;
            out.forward = camera.get_dir_forward();
        }
    } else {
        if (!read_vec3(view["vector"], out.forward, "view.vector", error))
            return false;
        if (!(out.forward.norm() > 0.0)) {
            error = "view.vector must not be [0, 0, 0]: it is the direction the view looks along";
            return false;
        }
        out.ortho = true;
    }
    out.forward.normalize();

    if (view.contains("frame_layer")) {
        int slot = -1;
        if (!parse_integer_param(view["frame_layer"], slot) || slot < 0 || slot >= int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS)) {
            error = "view.frame_layer must be a whole number from 0 to " + std::to_string(int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1);
            return false;
        }
        const Slic3r::ModelVolume* owner = texture_stack_owner(*target.object);
        const Slic3r::TextureDisplacementLayer* layer = nullptr;
        if (owner != nullptr)
            for (const Slic3r::TextureDisplacementLayer& candidate : owner->texture_displacement_layers)
                if (candidate.slot == slot)
                    layer = &candidate;
        if (layer == nullptr) {
            error = "view.frame_layer " + std::to_string(slot) + ": object " + std::to_string(target.object_id) +
                    " has no texture displacement layer in that slot";
            return false;
        }
        const Slic3r::Transform3d owner_to_plate = volume_to_plate(*target.object, *owner, target.instance_idx);
        const bool framed = layer->projection_method == Slic3r::TextureProjectionMethod::ViewProjected && layer->view_project_projective;
        if (!framed || !plate_transform_is_invertible(owner_to_plate)) {
            error = "view.frame_layer " + std::to_string(slot) + ": that layer has no projection frame (a view projection through a "
                    "frame, as the texture panel's Project through a frame sets); leave frame_layer out to paint what the view sees";
            return false;
        }
        out.frame          = layer->view_project_matrix;
        out.plate_to_frame = owner_to_plate.inverse();
    }

    request.occluders = capture_paint_plan(all_model_parts(target));
    return true;
}

// The object's own override of a print setting if it has one, otherwise the global print preset's
// value -- the same precedence the slicer applies. Null when neither carries the key, which a
// caller of this is expected to treat as "nothing to warn about" rather than dereference: opt_bool
// and opt_enum both go through ConfigOption::getInt and would crash on a missing option.
const Slic3r::ConfigOption* effective_print_option(const Slic3r::DynamicPrintConfig& object_cfg,
                                                   const Slic3r::DynamicPrintConfig& global,
                                                   const char*                       key)
{
    const Slic3r::ConfigOption* option = object_cfg.option(key);
    return option ? option : global.option(key);
}

// The object's own setting `key`, else the process preset's.
const Slic3r::ConfigOption* effective_print_option(const Slic3r::ModelObject& obj, const char* key)
{
    return effective_print_option(obj.config.get(), wxGetApp().preset_bundle->prints.get_edited_preset().config, key);
}

// Whether painted support enforcers and blockers do anything on `obj`: only while enable_support is on.
bool painted_support_prints(const Slic3r::ModelObject& obj)
{
    const Slic3r::ConfigOption* option = effective_print_option(obj, "enable_support");
    return option == nullptr || option->getBool();
}

// Painted supports and painted fuzzy skin do nothing unless the corresponding setting is on.
// The gizmos say so on screen (GLGizmoFdmSupports.cpp, GLGizmoFuzzySkin.cpp); over MCP the
// equivalent is an info message, or the caller paints, slices, and sees no difference.
std::vector<std::string> paint_prerequisite_messages(const Slic3r::ModelObject& obj, PaintMode mode)
{
    std::vector<std::string> messages;
    if (mode == PaintMode::Support && !painted_support_prints(obj))
        messages.push_back("Painted support enforcers and blockers have no effect while "
                           "enable_support is false. Set it with apply_config or set_object_config.");
    if (mode == PaintMode::FuzzySkin) {
        const Slic3r::ConfigOption* option = effective_print_option(obj, "fuzzy_skin");
        if (option && option->getInt() == int(Slic3r::FuzzySkinType::Disabled_fuzzy))
            messages.push_back("Painted fuzzy skin has no effect while fuzzy_skin is 'disabled_fuzzy' "
                               "(the default). Set fuzzy_skin to 'none' to use painted regions only.");
    }
    return messages;
}

// Whether any volume of `obj` now carries painted support enforcers.
bool has_painted_enforcers(const Slic3r::ModelObject& obj)
{
    return std::any_of(obj.volumes.begin(), obj.volumes.end(), [](const Slic3r::ModelVolume* volume) {
        return volume->supported_facets.has_facets(*volume, Slic3r::EnforcerBlockerType::ENFORCER);
    });
}

// The object's support_type as the config writes it ("normal(auto)"), its own else the process preset's.
std::string effective_support_type(const Slic3r::ModelObject& obj)
{
    const Slic3r::ConfigOption* option = effective_print_option(obj, "support_type");
    return option != nullptr ? option->serialize() : std::string();
}

// The call that makes support painted on object `object_id` count, as next_steps (support_paint_next_steps).
std::vector<NextStep> paint_prerequisite_steps(const Slic3r::ModelObject& obj, int object_id, PaintMode mode)
{
    if (mode != PaintMode::Support)
        return {};
    return support_paint_next_steps(object_id, painted_support_prints(obj), has_painted_enforcers(obj), effective_support_type(obj));
}

// ---- Renumbering painted states: remap_paint, and paint_object's selection "state" -------------

// One renumbering: remap_paint's mapping, or paint_object's selection "state" (a single entry).
struct PaintRemapRequest
{
    PaintChannel channel = PaintMode::Color;
    // Read from the call alone; the first hop checks it against the project (state_mapping_error),
    // on the GUI thread, where the slot count may be read.
    PaintStateMap mapping;
    std::string    snapshot_name; // the undo entry the write makes
    nlohmann::json extra;         // what the calling tool adds to the response, e.g. its selection
    std::string    tool = "remap_paint"; // the tool the call came in as, for its refusals
};

nlohmann::json mapping_json(const PaintStateMap& mapping)
{
    nlohmann::json out = nlohmann::json::object();
    for (const auto& [from, to] : mapping)
        out[std::to_string(from)] = to;
    return out;
}

// {"state": facets} over every volume the call addressed.
nlohmann::json facet_counts_json(const std::vector<PaintRemapWrite>& writes, bool after)
{
    std::map<int, int> counts;
    for (const PaintRemapWrite& write : writes)
        for (const PaintedStateInfo& info : after ? write.after : write.before)
            counts[info.state] += info.facet_count;
    nlohmann::json out = nlohmann::json::object();
    for (const auto& [state, facets] : counts)
        out[std::to_string(state)] = facets;
    return out;
}

int unpainted_facets(const std::vector<PaintedStateInfo>& painted)
{
    for (const PaintedStateInfo& info : painted)
        if (info.state == 0)
            return info.facet_count;
    return 0;
}

// What a colour renumbering leaves on parts whose unpainted facets print with a filament it moved.
std::vector<std::string> unpainted_filament_notes(const PaintTarget&                  target,
                                                  const PaintPlan&                    plan,
                                                  const std::vector<PaintRemapWrite>& writes,
                                                  const PaintStateMap&                mapping)
{
    const std::vector<VolumeFilament> filaments = describe_volume_filaments(*target.object);
    const auto parts = std::count_if(target.object->volumes.begin(), target.object->volumes.end(),
                                     [](const Slic3r::ModelVolume* mv) { return mv->is_model_part(); });
    std::vector<std::string> notes;
    for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
        const VolumeFilament& part = filaments[std::size_t(plan.volumes[i].volume_id)];
        if (auto note = unpainted_filament_note(target.object_id, part.volume_id, part.own_filament != 0, parts == 1,
                                                part.effective_filament, unpainted_facets(writes[i].after), mapping))
            notes.push_back(*note);
    }
    return notes;
}

// The three hops paint_object runs, for a renumbering. Main thread: validate and capture the paint
// it is built on. This HTTP worker thread: the selectors, all of the cost. Main thread: confirm
// nothing moved, then write every volume as one undo step.
nlohmann::json run_paint_remap(const nlohmann::json& params, const PaintRemapRequest& request)
{
    // No coordinates, so no instance to read them through.
    const PaintTargetNeeds needs{/*volumes=*/true, /*instance=*/false};
    const PaintStateMap&   mapping = request.mapping;
    PaintPlan              plan;
    std::vector<PaintData> base;
    std::string            closed_tool;
    nlohmann::json gate = run_on_main_thread([&params, &request, &needs, &plan, &base]() -> nlohmann::json {
        PaintTarget target;
        std::string error;
        if (!resolve_paint_target(params, target, error, needs, request.channel))
            return error_response(error);
        if (const std::string refusal = state_mapping_error(request.channel.mode, request.mapping, filament_slot_count()); !refusal.empty())
            return error_response(refusal);
        if (request.channel.mode == PaintMode::Texture)
            if (const std::string refusal = texture_remap_refusal(request.mapping); !refusal.empty())
                return error_response(refusal);
        if (const auto refusal = texture_paint_refusal(request.channel, *target.object, target.object_id, request.tool))
            return error_response(*refusal);
        for (std::size_t i = 0; i < target.volumes.size(); ++i)
            if (target.volumes[i]->mesh().its.indices.empty())
                return error_response("volume_id " + std::to_string(target.volume_ids[i]) + " has an empty mesh, so it has no paint");
        plan = capture_paint_plan(target);
        base = capture_paint_base(target, request.channel);
        return {{"status", "success"}};
    });
    if (gate.value("status", "") != "success")
        return gate;

    std::vector<PaintRemapWrite> writes(plan.volumes.size());
    for (std::size_t i = 0; i < plan.volumes.size(); ++i)
        if (!build_remap_write(*plan.volumes[i].mesh, base[i], mapping, writes[i]))
            return error_response("volume_id " + std::to_string(plan.volumes[i].volume_id) +
                                  ": the renumbering does not fit its paint, so nothing was changed");

    return run_on_main_thread([&params, &request, &needs, &plan, &base, &writes, &mapping, &closed_tool]() -> nlohmann::json {
        PaintTarget target;
        std::string error;
        // Coordinate-free: a move since the first hop changes nothing it computed, so only the volumes,
        // their meshes and their paint must be the same.
        if (!resolve_paint_target(params, target, error, needs, request.channel) || !plan_meshes_unchanged(target, plan, error))
            return error_response(error);
        // Built on the paint each volume carried in the first hop: a gizmo stroke landing since would
        // be discarded by writing it, so every volume is checked before anything is written.
        bool any_change = false;
        for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
            const Slic3r::ModelVolume* mv = target.volumes[std::size_t(plan.volumes[i].index)];
            if (!paint_base_unchanged(*mv, request.channel, base[i]))
                return error_response(std::string("the ") + paint_mode_name(request.channel.mode) + " paint on volume " +
                                      std::to_string(plan.volumes[i].volume_id) +
                                      " changed while the renumbering was computed, so writing it now would discard that "
                                      "change; retry");
            any_change |= writes[i].data != base[i];
        }

        // One snapshot for every volume, so one undo puts all of them back.
        if (any_change) {
            // Closed right before the change, and only for one: closing an open paint panel takes its own undo step.
            if (const auto failed = close_toolbar_tool_for_change(*wxGetApp().plater(), target.object_id, target.object->volumes.size(), closed_tool))
                return *failed;
            wxGetApp().plater()->take_snapshot(request.snapshot_name);
        }
        bool           changed = false;
        nlohmann::json volumes = nlohmann::json::array();
        for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
            Slic3r::ModelVolume* mv = target.volumes[std::size_t(plan.volumes[i].index)];
            volumes.push_back({{"volume_id", plan.volumes[i].volume_id},
                               {"name", mv->name},
                               {"before", painted_json(request.channel.mode, writes[i].before)},
                               {"after", painted_json(request.channel.mode, writes[i].after)}});
            changed |= apply_paint_data(*mv, request.channel, std::move(writes[i].data));
        }
        if (changed)
            request.channel.mode == PaintMode::Texture ? refresh_after_texture_paint(target) : refresh_after_paint(target);

        nlohmann::json result = {{"status", "success"},
                                 {"object_id", target.object_id},
                                 {"object_name", target.object->name},
                                 {"mode", paint_mode_name(request.channel.mode)},
                                 {"mapping", mapping_json(mapping)},
                                 {"annotation_changed", changed},
                                 {"facets_before", facet_counts_json(writes, /*after=*/false)},
                                 {"facets_after", facet_counts_json(writes, /*after=*/true)},
                                 {"volumes", volumes}};
        result.update(request.extra);
        if (request.channel.mode == PaintMode::Color)
            if (const std::vector<std::string> notes = unpainted_filament_notes(target, plan, writes, mapping); !notes.empty())
                result["notes"] = notes;
        // What paint_object says for every other selection: painted supports need enable_support, ...
        if (const std::vector<std::string> messages = paint_prerequisite_messages(*target.object, request.channel.mode); !messages.empty())
            result["info_messages"] = messages;
        add_next_steps(result, paint_prerequisite_steps(*target.object, target.object_id, request.channel.mode));
        add_texture_answer(result, target, request.channel);
        add_painted_modifier_answer(result, target, request.channel,
                                    writes.empty() ? std::vector<PaintedStateInfo>{} : writes.front().after);
        return with_closed_tool(std::move(result), closed_tool);
    });
}

// paint_object with selection "state": every facet now in one state is painted with another. That is
// a one-entry renumbering, so it runs as remap_paint does -- on the leaf triangles, so a facet a
// gizmo split keeps exactly the parts that were in the matched state.
nlohmann::json paint_by_state(const nlohmann::json& params)
{
    PaintChannel channel = PaintMode::Color;
    std::string  error;
    if (!parse_paint_channel(params, channel, error))
        return error_response(error);
    const PaintMode mode = channel.mode;
    if (const auto refusal = depth_argument_refusal(channel, params))
        return error_response(*refusal);
    if (params.contains("depth_mm"))
        return error_response("selection 'state' repaints by state and changes nothing else: send depth_mm in a call of its own "
                              "(mode painted_modifier, volume_id, depth_mm, no selection)");
    if (const auto refusal = seed_fill_argument_refusal("state", params))
        return error_response(*refusal);
    bool replace = false;
    if (params.contains("replace") && (!parse_boolean_param(params["replace"], replace) || replace))
        return error_response("selection 'state' repaints only the facets in that state and keeps the rest, so replace "
                              "must be false or omitted");
    int         from = 0;
    int         to   = 0;
    if (!parse_state_param(params, mode, k_repaint_from, from, error) || !parse_state_param(params, mode, k_paint_with, to, error))
        return error_response(error);
    if (const auto refusal = painted_modifier_unpaint_refusal(channel, from, to))
        return error_response(*refusal);
    return run_paint_remap(params, {channel, {{from, to}}, _u8L("Paint Object") + " (" + paint_mode_name(mode) + ")", {{"selection", "state"}}, "paint_object"});
}

} // namespace

void OrcaMCPServer::register_paint_tools()
{
    register_tool({
        "paint_object",
        ToolCategory::Painting,
        "Paint color/support/seam/fuzzy/texture",
        "Paint an object's surface as the GUI's paint tools do: filament colours for a multi-colour "
        "print, support enforcers and blockers, the seam, or fuzzy skin -- per-triangle data, the same "
        "the paint gizmos write. To put a whole object or volume on one filament, use set_object_filament. "
        "mode selects which: color (multi-material / MMU segmentation), support, seam, "
        "fuzzy_skin or texture. texture paints where one texture displacement layer applies "
        "(texture_layer: the layer's slot; state painted or none). painted_modifier paints where a painted modifier "
        "applies its own settings on its part (volume_id: the painted modifier, from add_volume type painted_modifier; "
        "state painted or none; a connected or planar seed from pick_facet on its part is taken as its own); depth_mm sets how far "
        "it reaches into the part, with a selection or alone (no selection: only the depth changes). "
        "selection selects where: bands along a "
        "plate axis (an even split across a "
        "list of filaments, or explicit ranges), a box, a sphere, the whole volume, or visible: the facets "
        "seen from `view` (front-facing and not hidden by the object's other facets), as the texture panel's "
        "Project only on visible does, in any mode; only the target instance's own model parts can hide a facet "
        "(other instances and objects never do), and view direction current is the 3D view's camera, the default one "
        "before the canvas has been drawn. "
        "connected fills the surface region around a seed without crossing an edge sharper than "
        "`angle` -- the way to paint a feature such as a bag or a sleeve; planar paints every face "
        "parallel to the seed's facet within `plane_distance_mm` of its plane, or only those "
        "connected to it with `connected_only`, as the painting tools' planar fill; component paints "
        "one shell by id; state repaints every facet now in one state (match_filament, or match_state "
        "outside colour mode) with filament / state and leaves the rest, e.g. everything painted with "
        "filament 1 becomes filament 3 (remap_paint renumbers several at once). Very large meshes (millions of facets) take seconds to minutes; the work "
        "runs off the GUI thread, but the bridge's ORCAMCP_TIMEOUT (default 120 s) may still need "
        "raising. "
        "ALL COORDINATES ARE PLATE MILLIMETRES -- the same frame get_object_info reports its "
        "bounding_box and position in, not object-local coordinates. But for the numbers, use "
        "THIS call's own bounding_box in the response (or get_object_paint's), not "
        "get_object_info's: that one spans every instance of the object, and matches this tool's, "
        "which is instance_id's alone, only when the object has one instance. A facet "
        "belongs to the band or region containing its centroid. Paint lives on the volume, so it "
        "applies to every instance; instance_id only says whose transform reads your "
        "coordinates. Verify with get_object_paint, undo with undo, reset with clear_object_paint. Painted "
        "support enforcers do nothing while enable_support is off: next_steps then names the set_object_config "
        "call that turns it on with a (manual) support_type, for support only where painted. A paint panel "
        "open in the app is closed first, as the user would close it (closed_toolbar_tool), since it would "
        "write its own copy of the paint over this one. Texture paint changes the mask only: nothing "
        "reaches the print until the layers are baked into the mesh.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Object index (0-based)"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", -1},
                    {"description", "Part index within the object (0-based); omit, or pass -1, for every part. Mode "
                                    "painted_modifier: the painted modifier, required"}
                }},
                {"instance_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Which instance's transform reads your coordinates (default 0)"}
                }},
                {"mode", {
                    {"type", "string"},
                    {"enum", {"color", "support", "seam", "fuzzy_skin", "texture", "painted_modifier"}},
                    {"description", "Which annotation to write (default: color)"}
                }},
                {"texture_layer", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"maximum", int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1},
                    {"description", "mode=texture (required there): the slot of the texture displacement layer "
                                    "whose paint this writes; the layer must exist. Not for other modes."}
                }},
                {"selection", {
                    {"type", "string"},
                    {"enum", {"bands", "box", "sphere", "all", "visible", "connected", "planar", "component", "state"}},
                    {"description", "Where to paint"}
                }},
                {"view", {
                    {"type", "object"},
                    {"properties", {
                        {"direction", {{"type", "string"},
                                       {"enum", {"iso", "top", "bottom", "front", "back", "left", "right", "current"}},
                                       {"description", "A named view, or current: the 3D view's camera now"}}},
                        {"vector", {{"type", "array"}, {"items", {{"type", "number"}}},
                                    {"description", "[x, y, z]: the direction the view looks along, in plate axes"}}},
                        {"frame_layer", {{"type", "integer"}, {"minimum", 0}, {"maximum", int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1},
                                         {"description", "Only facets inside that texture layer's projection frame"}}}
                    }},
                    {"additionalProperties", false},
                    {"description", "selection=visible: the view the facets are seen from. Give direction or vector."}
                }},
                {"seed", {
                    {"type", "object"},
                    {"description", "selection=connected or planar: {point: [x,y,z]} in plate mm (snapped to the "
                                    "surface), or {volume_id, facet} from pick_facet"}
                }},
                {"angle", {
                    {"type", "number"},
                    {"description", "selection=connected: stop at edges sharper than this many degrees "
                                    "(default 30, the gizmo's smart-fill default)"}
                }},
                {"plane_distance_mm", {
                    {"type", "number"},
                    {"minimum", kPlanarFillMinDistanceMm},
                    {"maximum", kPlanarFillMaxDistanceMm},
                    {"description", "selection=planar: how far (plate mm) a face's vertices may sit from the seed "
                                    "facet's plane and still be painted (default 0: that plane exactly; the gizmo's "
                                    "plane-offset slider goes 0 to 10). Only faces parallel to the seed's are taken, "
                                    "except that connected_only also takes the faces between them"}
                }},
                {"connected_only", {
                    {"type", "boolean"},
                    {"description", "selection=planar: paint only the parallel faces connected to the seed, the "
                                    "faces between them and the parallel faces they enclose (default false: every "
                                    "parallel face within plane_distance_mm, as the gizmo's 'Include connected faces')"}
                }},
                {"component", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "selection=component: a shell id from get_object_components; "
                                    "needs volume_id when the object has several parts"}
                }},
                {"axis", {
                    {"type", "string"},
                    {"enum", {"x", "y", "z"}},
                    {"description", "Plate axis the bands run along (selection=bands)"}
                }},
                {"filaments", {
                    {"type", "array"},
                    {"items", {{"type", "integer"}}},
                    {"description", "One 1-based filament slot per band, split evenly along the axis "
                                    "(selection=bands, mode=color). 0 means unpainted."}
                }},
                {"bands", {
                    {"type", "array"},
                    {"items", {
                        {"type", "object"},
                        {"properties", {
                            {"from", {{"type", "number"}}},
                            {"to", {{"type", "number"}}},
                            {"filament", {{"type", "integer"}}},
                            {"state", {{"type", "string"},
                                       {"enum", {"none", "enforcer", "blocker", "fuzzy_skin", "painted"}}}}
                        }}
                    }},
                    {"description", "Explicit ranges in plate mm, each with a filament (mode=color) or "
                                    "a state. Ranges need not tile the object; facets outside them all "
                                    "are left alone."}
                }},
                {"from", {{"type", "number"}, {"description", "Start of the even split in plate mm "
                                                              "(default: the object's own extent). "
                                                              "Ignored when explicit `bands` are given, "
                                                              "which carry their own ranges."}}},
                {"to", {{"type", "number"}, {"description", "End of the even split in plate mm "
                                                            "(default: the object's own extent). "
                                                            "Ignored when explicit `bands` are given, "
                                                            "which carry their own ranges."}}},
                {"box", {
                    {"type", "object"},
                    {"properties", {
                        {"min", {{"type", "array"}, {"items", {{"type", "number"}}}}},
                        {"max", {{"type", "array"}, {"items", {{"type", "number"}}}}}
                    }},
                    {"additionalProperties", false},
                    {"description", "Axis-aligned box in plate mm (selection=box)"}
                }},
                {"sphere", {
                    {"type", "object"},
                    {"properties", {
                        {"center", {{"type", "array"}, {"items", {{"type", "number"}}}}},
                        {"radius", {{"type", "number"}}}
                    }},
                    {"additionalProperties", false},
                    {"description", "Sphere in plate mm (selection=sphere)"}
                }},
                {"filament", {
                    {"type", "integer"},
                    {"description", "1-based filament slot for selection=box/sphere/all/connected/planar/component/state "
                                    "(mode=color). "
                                    "0 means unpainted."}
                }},
                {"match_filament", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "selection=state, mode=color: repaint every facet now painted with this "
                                    "filament (0 = the unpainted facets)"}
                }},
                {"match_state", {
                    {"type", "string"},
                    {"enum", {"none", "enforcer", "blocker", "fuzzy_skin", "painted"}},
                    {"description", "selection=state, other modes: repaint every facet now in this state"}
                }},
                {"state", {
                    {"type", "string"},
                    // "fuzzy_skin" is the token get_object_paint reads back for that mode's
                    // enforcer state, so it has to be accepted here or the round-trip we built
                    // is blocked for a client that validates against this schema.
                    {"enum", {"none", "enforcer", "blocker", "fuzzy_skin", "painted"}},
                    {"description", "State for selection=box/sphere/all/visible/connected/planar/component/state when mode "
                                    "is not color. "
                                    "fuzzy_skin accepts none and enforcer (spelled either "
                                    "'enforcer' or 'fuzzy_skin'), never blocker; texture and painted_modifier accept none and painted."}
                }},
                {"depth_mm", {
                    {"type", "number"},
                    {"minimum", 0},
                    {"maximum", 1000},
                    {"description", "mode painted_modifier only: how far into the part the painted area reaches, mm; 0 = "
                                    "through the part to the nearest unpainted surface. With a selection or alone"}
                }},
                {"replace", {
                    {"type", "boolean"},
                    {"description", "true (default) discards this mode's existing paint first; "
                                    "false paints on top of it. selection=state always keeps the rest: "
                                    "omit it there, or pass false"}
                }}
            }},
            // selection is refused by the handler when missing, except a painted modifier's depth alone.
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            if (!params.contains("selection"))
                return paint_without_selection(params);
            if (params["selection"].is_string() && params["selection"].get<std::string>() == "state")
                return paint_by_state(params);
            // Three hops, because painting a multi-million-facet mesh takes minutes and the GUI
            // thread is the only one every other tool also needs. Only the validation and the
            // write actually touch the Model; the arithmetic between them does not, and doing it
            // inside run_on_main_thread made the whole MCP server unreachable for the duration.
            //
            // Hop 1 -- main thread: validate everything, take nothing, capture the plan and the
            // paint it will be built on.
            PaintPlan              plan;
            PaintRequest           request;
            PaintChannel           channel = PaintMode::Color;
            PaintMode              mode    = PaintMode::Color;
            // The toolbar tool hop 1 closed, if it did.
            std::string            closed_tool;
            // What each volume already carries for `mode`, needed only for a replace: false write.
            // The worker needs it to build that write on top of, and reading the Model there is
            // exactly what this three-hop shape exists to avoid; copying it here, where the Model
            // is already ours, costs a bitstream memcpy per volume -- so it is captured below only
            // when request.replace is false. Left empty otherwise.
            std::vector<PaintData> paint_base;
            {
                nlohmann::json gate = run_on_main_thread([&params, &plan, &request, &channel, &mode,
                                                          &paint_base]() -> nlohmann::json {
                    PaintTarget target;
                    std::string error;
                    // The channel first: it decides which volumes the call addresses (a painted modifier, or parts).
                    // is_string first: get<std::string>() on a number throws nlohmann's
                    // type_error.302, which the dispatcher forwards verbatim in place of the
                    // message below. Same leniency the scalar parameters already get in this file.
                    if (!parse_paint_channel(params, channel, error))
                        return nlohmann::json{{"status", "error"}, {"message", error}};
                    mode = channel.mode;
                    if (const auto refusal = depth_argument_refusal(channel, params))
                        return error_response(*refusal);
                    if (!resolve_paint_target(params, target, error, {}, channel))
                        return nlohmann::json{{"status", "error"}, {"message", error}};

                    if (!parse_paint_request(params, mode, target, request, error))
                        return nlohmann::json{{"status", "error"}, {"message", error}};
                    // pick_facet names the host a ray hit; a painted modifier shares its mesh and facet numbers.
                    if (uses_seed(request.selection) && !request.seed_by_point && mode == PaintMode::PaintedModifier)
                        request.seed_volume_id = seed_volume_for_mode(*target.object, channel, target.volume_ids.front(), request.seed_volume_id);
                    if (uses_seed(request.selection) && !request.seed_by_point && !seed_in_scope(request, target, error))
                        return nlohmann::json{{"status", "error"}, {"message", error}};
                    if (request.selection == "visible" && !capture_visible_view(params, target, request, error))
                        return nlohmann::json{{"status", "error"}, {"message", error}};
                    if (const auto refusal = texture_paint_refusal(channel, *target.object, target.object_id, "paint_object"))
                        return error_response(*refusal);

                    // build_paint_write refuses a mesh with no facets too, but only with a
                    // message about states not fitting it. Caught here instead, where the volume
                    // that has no facets can be named, and before anything else is computed.
                    for (std::size_t i = 0; i < target.volumes.size(); ++i)
                        if (target.volumes[i]->mesh().its.indices.empty())
                            return nlohmann::json{{"status", "error"},
                                                  {"message", "volume_id " + std::to_string(target.volume_ids[i]) +
                                                              " has an empty mesh, so it has no facets to paint"}};

                    plan       = capture_paint_plan(target);
                    // One loop over target.volumes each, so the two vectors are the same length
                    // and the same order -- which is what lets hop 2 index one by the other's i.
                    // request.replace is already known here: when it is true, hop 2 passes
                    // build_paint_write an empty_base and hop 3's paint_base_unchanged check is
                    // skipped entirely (both guarded on !request.replace below), so paint_base is
                    // never read. Capturing it anyway would copy every targeted volume's
                    // triangles_to_split and bitstream on the GUI thread for nothing -- on a
                    // multi-million-facet mesh, tens of megabytes the very hop this change exists
                    // to keep cheap. Left empty (not resized) for replace: true; every reader of
                    // paint_base[i] is reached only under !request.replace, so the shorter vector
                    // never gets indexed.
                    if (!request.replace)
                        paint_base = capture_paint_base(target, channel);
                    return nlohmann::json{{"status", "success"}};
                });
                if (gate.value("status", "") != "success")
                    return gate;
            }

            // Hop 2 -- this HTTP worker thread: the geometry, which is all of the cost. Nothing
            // here touches the Model: the meshes are shared_ptr<const> snapshots that outlive any
            // concurrent edit, and the transforms are copies.
            std::vector<FacetAssignment> assignments(plan.volumes.size());

            // A point seed has to resolve to exactly ONE volume before the loop below runs, or the
            // loop's own pick_nearest_point would succeed on every part in scope and start a fill
            // on each. Resolved here into a facet seed on the nearest part, so the loop takes the
            // facet branch exactly once.
            SurfacePick point_seed_pick;          // the pre-pass's own pick, kept for the report
            bool        point_seed_resolved = false;
            if (uses_seed(request.selection) && request.seed_by_point && plan.volumes.size() > 1) {
                const PaintPlanVolume* nearest = nullptr;
                SurfacePick            nearest_pick;
                for (const PaintPlanVolume& pv : plan.volumes) {
                    SurfacePick pick;
                    if (pick_nearest_point(*pv.mesh, pv.to_plate, request.seed_point, pick) &&
                        (nearest == nullptr || pick.distance < nearest_pick.distance)) {
                        nearest      = &pv;
                        nearest_pick = pick;
                    }
                }
                if (nearest == nullptr)
                    return nlohmann::json{{"status", "error"},
                                          {"message", "seed.point found no surface on any part"}};
                request.seed_by_point  = false;
                request.seed_volume_id = nearest->volume_id;
                request.seed_facet     = nearest_pick.facet;
                // The whole pick, not just its facet. The facet branch below would otherwise
                // rebuild the seed from that facet's centroid and report snap_distance_mm 0, so
                // the same call that reports a true snap on a one-part object would deny it on a
                // two-part one -- and snap_distance_mm exists precisely to tell "my point was on
                // the surface" from "my point was 40 mm into thin air".
                point_seed_pick     = nearest_pick;
                point_seed_resolved = true;
            }

            std::string    seed_error;     // set by the seed-fill / component branches on failure
            nlohmann::json resolved_seed;  // reported back so the caller sees what was filled from
            for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
                const PaintPlanVolume& pv          = plan.volumes[i];
                const std::size_t      facet_count = pv.mesh->its.indices.size();
                if (request.selection == "visible") {
                    // Computed for every volume at once, below, so the occluders are built once.
                    continue;
                } else if (request.selection == "all") {
                    // Every facet, no geometry: computing 4 million centroids to then ignore
                    // them was the whole-branch review's M11.
                    assignments[i] = assign_all(facet_count, request.state);
                } else if (request.selection == "component") {
                    int                    count = 0;
                    const std::vector<int> ids   = facet_component_ids(pv.mesh->its, count);
                    if (request.component >= count) {
                        seed_error = "component " + std::to_string(request.component) +
                                     " does not exist: volume " + std::to_string(pv.volume_id) + " has " +
                                     std::to_string(count) + " components";
                        break;
                    }
                    assignments[i] = assign_component(ids, request.component, request.state);
                } else if (uses_seed(request.selection)) {
                    // The seed lives on exactly one volume; every other volume is left alone.
                    SurfacePick seed;
                    bool        seeds_here = false;
                    if (request.seed_by_point) {
                        // Only reachable with a single volume in scope: the pre-pass above has
                        // already collapsed a point seed to a facet whenever there are several.
                        seeds_here = pick_nearest_point(*pv.mesh, pv.to_plate, request.seed_point, seed);
                    } else if (pv.volume_id == request.seed_volume_id) {
                        seeds_here = request.seed_facet < int(facet_count);
                        if (!seeds_here) {
                            seed_error = "seed.facet " + std::to_string(request.seed_facet) +
                                         " is out of range for volume " + std::to_string(pv.volume_id) + " (" +
                                         std::to_string(facet_count) + " facets)";
                            break;
                        }
                        if (point_seed_resolved) {
                            // The pre-pass already snapped the caller's point onto this volume;
                            // its point and distance are the honest answer, and recomputing them
                            // here could only lose them.
                            seed = point_seed_pick;
                        } else {
                            seed.facet = request.seed_facet;
                            // A facet the caller named carries no point of its own, so the fill
                            // starts from its centroid -- and snap_distance_mm stays 0, which is
                            // true: nothing was snapped.
                            const Slic3r::Vec3i32& f = pv.mesh->its.indices[std::size_t(seed.facet)];
                            seed.point_local = ((pv.mesh->its.vertices[f[0]] + pv.mesh->its.vertices[f[1]] +
                                                 pv.mesh->its.vertices[f[2]]) / 3.f).cast<double>();
                            seed.point_plate = pv.to_plate * seed.point_local;
                        }
                    }
                    if (!seeds_here) {
                        assignments[i] = FacetAssignment{std::vector<int>(facet_count, -1), {}, int(facet_count)};
                        continue;
                    }
                    // point_local is a Vec3d; both fills take the Vec3f TriangleSelector works
                    // in, so the narrowing cast is the conversion, not a loss of meaning.
                    assignments[i] = request.selection == "planar"
                        ? planar_fill_assignment(*pv.mesh, pv.to_plate, seed.point_local.cast<float>(), seed.facet,
                                                 request.plane_distance_mm, request.connected_only, request.state)
                        : assign_connected(*pv.mesh, pv.to_plate, seed.facet,
                                           seed.point_local.cast<float>(), request.angle_deg, request.state);
                    resolved_seed = {{"volume_id", pv.volume_id},
                                     {"facet", seed.facet},
                                     {"point", {seed.point_plate.x(), seed.point_plate.y(), seed.point_plate.z()}},
                                     {"snap_distance_mm", seed.distance}};
                    if (request.selection == "planar") {
                        resolved_seed["plane_distance_mm"] = request.plane_distance_mm;
                        resolved_seed["connected_only"]    = request.connected_only;
                    } else
                        resolved_seed["angle"] = request.angle_deg;
                } else {
                    const std::vector<Slic3r::Vec3d> centroids = facet_centroids(pv.mesh->its, pv.to_plate);
                    if (request.selection == "bands")
                        assignments[i] = assign_bands(centroids, request.axis, request.bands);
                    else if (request.selection == "box")
                        assignments[i] = assign_box(centroids, request.box, request.state);
                    else
                        assignments[i] = assign_sphere(centroids, request.sphere, request.state);
                }
            }
            if (!seed_error.empty())
                return nlohmann::json{{"status", "error"}, {"message", seed_error}};
            if (request.selection == "visible")
                assignments = assign_visible(plan.volumes, request.occluders.volumes, request.visible_view, request.state);
            if (Slic3r::this_thread_cancelled())
                throw McpShuttingDown();

            // A seed.volume_id naming a part that is not in scope would otherwise seed nothing,
            // and the call would report success over a selection that covered no facet -- with
            // the "check your coordinates" message, which a facet seed has none of. Named as the
            // mistake it is, with the ids that would have worked.
            // Only the facet form can miss: a point seed either resolved to a real volume_id in
            // the pre-pass above, or (single volume) has no id to get wrong.
            if (uses_seed(request.selection) && !request.seed_by_point && resolved_seed.is_null()) {
                std::string ids;
                for (const PaintPlanVolume& pv : plan.volumes)
                    ids += (ids.empty() ? "" : ", ") + std::to_string(pv.volume_id);
                return nlohmann::json{{"status", "error"},
                                      {"message", "seed.volume_id " + std::to_string(request.seed_volume_id) +
                                                  " is not in scope: this call addresses volume_id " + ids}};
            }

            // Still hop 2: turning the states into the bitstream the annotation stores, and
            // reading back what that bitstream paints. Both are per-facet work -- a
            // TriangleSelector constructor runs a serial its_face_neighbors over the whole mesh
            // before it touches a single state -- and both used to run inside hop 3, where they
            // held the GUI thread for tens of seconds per volume on the mesh this was written for.
            // Nothing here is a Model access: the write is a value, handed over in hop 3.
            const PaintData                    empty_base;
            std::vector<PaintWrite>            writes(plan.volumes.size());
            std::vector<Slic3r::BoundingBoxf3> volume_bbox(plan.volumes.size());
            for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
                const PaintPlanVolume& pv = plan.volumes[i];
                if (!build_paint_write(*pv.mesh, mode, assignments[i].states, request.replace,
                                       request.replace ? empty_base : paint_base[i], writes[i]))
                    return nlohmann::json{{"status", "error"},
                                          {"message", "volume_id " + std::to_string(pv.volume_id) +
                                                      ": the computed selection does not fit that volume's "
                                                      "mesh, so nothing was painted"}};
                // Through the plan's transform, which hop 3's plan_still_valid confirms is still
                // the volume's own -- so the box describes the frame the states were computed in,
                // and the vertex loop that produces it is one more thing the GUI thread never runs.
                volume_bbox[i] = pv.mesh->transformed_bounding_box(pv.to_plate);
            }

            // Hop 3 -- main thread: confirm the scene is unchanged, then snapshot, write, refresh.
            return run_on_main_thread([&params, &plan, &request, &channel, &mode, &closed_tool, &assignments, &writes,
                                       &volume_bbox, &paint_base, &resolved_seed]() -> nlohmann::json {
                Plater*     plater = wxGetApp().plater();
                PaintTarget target;
                std::string error;
                // Re-resolved rather than remembered: the pointers hop 1 held could have been
                // freed while hop 2 ran. plan_still_valid then proves the freshly resolved scene
                // is the one the states were computed against.
                if (!resolve_paint_target(params, target, error, {}, channel) || !plan_still_valid(target, plan, error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};
                // What hid a facet is part of the scene the states were computed from.
                if (request.selection == "visible" && !plan_still_valid(all_model_parts(target), request.occluders, error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};

                // A replace: false write was built on top of the paint the volume carried in hop 1.
                // If a gizmo stroke landed on it while hop 2 ran, applying that write would discard
                // the stroke and report success. Every volume is checked before the snapshot, so a
                // refusal leaves nothing half-written. replace: true reads no base and is exempt:
                // discarding this mode's paint is what the caller asked for.
                if (!request.replace)
                    for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
                        const Slic3r::ModelVolume* mv = target.volumes[std::size_t(plan.volumes[i].index)];
                        if (!paint_base_unchanged(*mv, channel, paint_base[i]))
                            return nlohmann::json{
                                {"status", "error"},
                                {"message", std::string("the ") + paint_mode_name(mode) + " paint on volume " +
                                            std::to_string(plan.volumes[i].volume_id) +
                                            " changed while the selection was being computed, and replace was "
                                            "false, so writing it now would discard that change; retry"}};
                    }

                // Everything is validated -- only now touch the undo stack, the way
                // set_object_filament does (OrcaMCPFilamentUtils.cpp, set_object_filament), and only
                // when a volume does not already carry exactly its write: a repaint of what is there
                // takes no undo step (it would drop the redo stack) and no plate's slice. The test is
                // the compare apply_paint_data always made, moved ahead of the snapshot; a volume it
                // finds unchanged is not compared again below.
                // Named per mode: painting colour and then supports would otherwise leave two
                // identical entries in the undo menu with nothing to tell them apart.
                std::vector<bool> write_changes(plan.volumes.size(), false);
                for (std::size_t i = 0; i < plan.volumes.size(); ++i)
                    write_changes[i] = !paint_base_unchanged(*target.volumes[std::size_t(plan.volumes[i].index)], channel,
                                                             writes[i].data);
                // A painted modifier's depth given with the selection is written under the same undo step.
                std::optional<float> depth;
                if (mode == PaintMode::PaintedModifier)
                    read_depth_mm(params, depth); // refused in hop 1 when out of range
                const bool depth_changes = depth && *depth != target.volumes.front()->painted_modifier_depth;
                if (depth_changes || std::find(write_changes.begin(), write_changes.end(), true) != write_changes.end()) {
                    // An open paint panel is closed, as the user closes it, right before the change and only for a
                    // change: closing takes its own undo step, which a refused call or a repaint of what is there
                    // must not leave behind. Nothing below can refuse, so the closed tool is told in the answer.
                    if (const auto failed = close_toolbar_tool_for_change(*plater, target.object_id, target.object->volumes.size(), closed_tool))
                        return *failed;
                    plater->take_snapshot(_u8L("Paint Object") + " (" + paint_mode_name(mode) + ")");
                }

                // Facets the selection COVERED, which is not the same as facets given a paint:
                // `filament: 0` covers a facet and unpaints it. Named for what it counts.
                int              facets_selected   = 0;
                int              original_facets_total = 0;
                int              facets_unassigned = 0;
                std::vector<int> band_counts(request.bands.size(), 0);
                bool             changed = false;

                for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
                    Slic3r::ModelVolume*   mv         = target.volumes[std::size_t(plan.volumes[i].index)];
                    const FacetAssignment& assignment = assignments[i];
                    original_facets_total += int(mv->mesh().its.indices.size());

                    facets_unassigned += assignment.unassigned;
                    for (std::size_t b = 0; b < assignment.band_counts.size() && b < band_counts.size(); ++b)
                        band_counts[b] += assignment.band_counts[b];
                    facets_selected += int(assignment.states.size()) - assignment.unassigned;

                    // A compare and a move: the serialize this used to run here happened on the
                    // worker. False means only "the annotation already held exactly this" -- every
                    // reason a write can be rejected was ruled out by build_paint_write in hop 2.
                    if (write_changes[i])
                        changed |= apply_paint_data(*mv, channel, std::move(writes[i].data));
                }

                if (depth_changes)
                    target.volumes.front()->painted_modifier_depth = *depth;
                if (changed || depth_changes)
                    mode == PaintMode::Texture ? refresh_after_texture_paint(target) : refresh_after_paint(target);

                // The same per-volume shape get_object_paint and clear_object_paint report
                // `volumes` in: volume_id, name, original_facets, bounding_box, modes. Only this
                // call's one mode is populated in `modes` -- painting color proves nothing about
                // support, seam or fuzzy_skin, so this does not fabricate a read of the other
                // three -- but an agent that learned modes.<mode> from get_object_paint reads the
                // identical accessor here.
                nlohmann::json volumes = nlohmann::json::array();
                for (std::size_t i = 0; i < plan.volumes.size(); ++i) {
                    Slic3r::ModelVolume* mv = target.volumes[std::size_t(plan.volumes[i].index)];
                    nlohmann::json by_mode = nlohmann::json::object();
                    // Read off the data this call just wrote, computed on the worker beside it --
                    // not read back through a second TriangleSelector over the whole mesh, which
                    // is what reading it off the Model here would cost.
                    by_mode[paint_mode_name(mode)] = painted_json(mode, writes[i].painted);
                    volumes.push_back({
                        {"volume_id", plan.volumes[i].volume_id},
                        {"name", mv->name},
                        // Per volume, the way get_object_paint reports it, so the name means one
                        // thing across the feature: this volume's own mesh triangle count. The
                        // top-level original_facets_total is the sum, and says so in its name.
                        {"original_facets", int(mv->mesh().its.indices.size())},
                        // Through the plan's transform, which plan_still_valid has just confirmed
                        // is still the volume's own, so the box describes the frame the states
                        // were computed in rather than a second, separately-read one.
                        {"bounding_box", bbox_json(volume_bbox[i])},
                        {"modes", by_mode}
                    });
                }

                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", target.object_id},
                    {"object_name", target.object->name},
                    {"mode", paint_mode_name(mode)},
                    {"selection", request.selection},
                    {"coordinate_frame", "plate"},
                    // The same field name and shape get_object_paint reports (its per-volume
                    // "bounding_box"): the snug AABB of this call's actually-transformed volumes,
                    // for this instance -- not get_object_info's box, which is the union over every
                    // instance and agrees with this one only for a single instance. Reported here so
                    // an agent bands from the box these tools themselves use, never from the other
                    // one.
                    // The union of the per-volume boxes hop 2 computed, which is what
                    // target_plate_bbox would recompute here over the same volumes in the same
                    // order -- another whole-mesh vertex loop the GUI thread does not need to run.
                    {"bounding_box", bbox_json(merged_bbox(volume_bbox))},
                    {"instance_id", int(target.instance_idx)},
                    {"replace", request.replace},
                    {"annotation_changed", changed},
                    // The sum over the volumes this call addressed, which is why it is not called
                    // original_facets: that name means one volume's own mesh triangle count, here
                    // and in get_object_paint, and a field that means the count on one tool and a
                    // sum on the other is a field an agent cannot read. Either way the per-state
                    // facet_count counts leaf triangles and can exceed it, so the two are not a
                    // part and a whole; coverage_percent is the ratio to read.
                    {"original_facets_total", original_facets_total},
                    {"facets_selected", facets_selected},
                    {"facets_unassigned", facets_unassigned},
                    {"volumes", volumes},
                    {"active_warnings", get_active_warnings_json(plater)}
                };

                if (request.selection == "bands") {
                    result["axis"] = paint_axis_name(request.axis);
                    result["axis_range"] = {{"from", request.range_from}, {"to", request.range_to}};
                    nlohmann::json bands = nlohmann::json::array();
                    for (std::size_t i = 0; i < request.bands.size(); ++i) {
                        nlohmann::json band = {{"from", request.bands[i].from},
                                               {"to", request.bands[i].to},
                                               {"state", request.bands[i].state},
                                               {"label", paint_state_label(mode, request.bands[i].state)},
                                               {"facet_count", band_counts[i]}};
                        band["filament"] = mode == PaintMode::Color && request.bands[i].state > 0
                                               ? nlohmann::json(request.bands[i].state)
                                               : nlohmann::json(nullptr);
                        bands.push_back(band);
                    }
                    result["bands"] = bands;
                }

                // What the fill actually started from, after a point seed was snapped to the
                // surface: an agent that passed a point can read back the facet it hit and how far
                // the point was from the mesh, and reuse the facet for a follow-up call.
                if (uses_seed(request.selection))
                    result["seed"] = resolved_seed;

                std::vector<std::string> messages = paint_prerequisite_messages(*target.object, mode);
                if (facets_unassigned > 0) {
                    // What "outside the selection" costs a facet depends entirely on `replace`:
                    // with replace the write starts from a blank selector, so an unselected facet
                    // does not keep its paint, it loses it. Saying "kept their previous state"
                    // there is the opposite of what happened, and `connected` seeds exactly one
                    // part by nature, so on a multi-part object that is the common case.
                    const std::string fate = request.replace
                                                 ? "; because replace was true, their " +
                                                       std::string(paint_mode_name(mode)) +
                                                       " paint was cleared."
                                                 : " and kept their previous state.";
                    if (request.selection == "bands")
                        // The symptom of banding from too wide a range (e.g. get_object_info's
                        // all-instance bounding_box instead of this response's own): facets outside
                        // axis_range are not painted. Previously this count was reported for every
                        // selection except bands -- the one where a mistyped from/to is most
                        // likely (M9).
                        messages.push_back(std::to_string(facets_unassigned) +
                                           " facets fell outside every band" + fate +
                                           " If that number is unexpectedly high, check axis_range "
                                           "against this response's own bounding_box.");
                    else
                        messages.push_back(std::to_string(facets_unassigned) +
                                           " facets fell outside the selection" + fate);
                }
                if (facets_selected == 0) {
                    // With replace this is not a no-op: the reset happened and the selection then
                    // wrote nothing back, so the volume came out bare. Saying only "nothing was
                    // painted" would read as "nothing happened".
                    std::string message = "Nothing was painted: no facet centroid fell inside the "
                                          "selection. Check the coordinates against this response's "
                                          "own bounding_box -- same plate frame as get_object_info, "
                                          "but a different (tighter, per-instance) computation.";
                    if (request.replace && changed)
                        message += " Because replace was true, this mode's existing paint was cleared.";
                    messages.push_back(message);
                }
                if (!messages.empty())
                    result["info_messages"] = messages;
                add_next_steps(result, paint_prerequisite_steps(*target.object, target.object_id, mode));
                add_texture_answer(result, target, channel);
                if (mode == PaintMode::PaintedModifier) {
                    result["depth_changed"] = depth_changes;
                    add_painted_modifier_answer(result, target, channel, writes.front().painted);
                }

                return with_closed_tool(std::move(result), closed_tool);
            });
        }
    });

    register_tool({
        "remap_paint",
        ToolCategory::Painting,
        "Renumber painted filaments in one step",
        "Renumber an object's painted filaments in one step: mapping {\"1\": 2, \"2\": 3, \"3\": 4} moves "
        "every facet painted with filament 1 to 2, 2 to 3 and 3 to 4 together -- never chained, so 1 does "
        "not end up at 3 -- which frees slot 1, e.g. for a support filament. Filaments the mapping does "
        "not list keep their facets. 0 means unpainted: as a key it paints the bare facets, as a value it "
        "unpaints. New filaments must be existing slots (get_filaments). One undo step. Returns facet "
        "counts per filament before and after (facets_before / facets_after, and per volume). Unpainted "
        "facets print with the part's own filament, which this leaves as it is: when the mapping moves "
        "that filament, notes names the set_object_filament call that moves them too. For one filament, "
        "paint_object with selection \"state\" does the same. mode texture renumbers one texture_layer's "
        "mask instead ({\"0\": 1, \"1\": 0} inverts it; clear_object_paint erases it); moving layers is set_texture_displacement, action move.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Object index (0-based)"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", -1},
                    {"description", "Part index within the object (0-based); omit, or pass -1, for every part"}
                }},
                {"mode", {
                    {"type", "string"},
                    {"enum", {"color", "texture"}},
                    {"description", "Which paint to renumber: color, the filament paint (default), or texture, one "
                                    "texture layer's mask (texture_layer; its states are 0 unpainted and 1 painted). "
                                    "For support, seam or fuzzy skin states use paint_object's selection state."}
                }},
                {"texture_layer", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"maximum", int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1},
                    {"description", "mode=texture (required there): the slot of the layer whose mask is renumbered; "
                                    "the layer must exist"}
                }},
                {"mapping", {
                    {"type", "object"},
                    {"additionalProperties", {{"type", "integer"}}},
                    {"description", "Old filament -> new filament, e.g. {\"1\": 2, \"2\": 3, \"3\": 4}, applied "
                                    "all at once"}
                }}
            }},
            {"required", {"object_id", "mapping"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            PaintChannel channel = PaintMode::Color;
            std::string  channel_error;
            if (!parse_paint_channel(params, channel, channel_error))
                return error_response(channel_error);
            if (channel.mode != PaintMode::Color && channel.mode != PaintMode::Texture)
                return error_response("remap_paint renumbers filaments (mode color) or a texture layer's mask (mode texture); for support, seam or "
                                      "fuzzy skin states use paint_object with selection \"state\"");
            PaintStateMap mapping;
            std::string   error;
            if (!params.contains("mapping") || !parse_state_mapping(params["mapping"], mapping, error))
                return error_response(params.contains("mapping") ? error
                                                                 : "mapping is required: old filament -> new filament, "
                                                                   "e.g. {\"1\": 2, \"2\": 3}");
            nlohmann::json extra = nlohmann::json::object();
            if (channel.mode == PaintMode::Texture)
                extra["texture_layer"] = channel.texture_layer;
            return run_paint_remap(params, {channel, mapping, _u8L("Remap Paint") + " (" + paint_mode_name(channel.mode) + ")", extra});
        }
    });

    register_tool({
        "clear_object_paint",
        ToolCategory::Painting,
        "Clear one or all paint annotations",
        "Reset a paint annotation on an object back to unpainted -- the equivalent of the paint "
        "gizmo's 'Remove all' button. mode picks which annotation; omit it to clear all four, "
        "which paint_object cannot do in one call. Texture displacement masks are not print paint: "
        "without mode they stay; mode texture clears one texture_layer's mask, or all eight slots "
        "without it (the layers themselves stay). A texture panel open on the object is closed first, "
        "so strokes it has not written back are cleared too (closed_toolbar_tool); that close is the panel's own "
        "undo step and is taken even when the clear then finds nothing to clear. Clearing is instance-independent: paint lives "
        "on the volume, so there is no instance_id here.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {{"type", "integer"}, {"description", "Object index (0-based)"}}},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", -1},
                    {"description", "Part index within the object (0-based); omit, or pass -1, for every part"}
                }},
                {"mode", {
                    {"type", "string"},
                    {"enum", {"color", "support", "seam", "fuzzy_skin", "texture", "painted_modifier"}},
                    {"description", "Which annotation to clear; omit to clear the four paint modes (texture masks and painted "
                                    "modifiers' areas stay). painted_modifier clears the area of the painted modifier volume_id "
                                    "names, or of every one of the object; the volumes, depth and settings stay"}
                }},
                {"texture_layer", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"maximum", int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1},
                    {"description", "mode=texture only: clear this layer slot's mask; omit for all eight"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([params]() -> nlohmann::json {
                Plater*     plater = wxGetApp().plater();
                PaintTarget target;
                std::string error;
                // No instance: clearing resets the annotation on the volume, which every instance
                // shares, and this response carries no coordinate. Validating instance_id here
                // rejected {object_id: 0, instance_id: 1} on a single-instance object over a value
                // that could not have changed the outcome.
                PaintTargetNeeds needs{/*volumes=*/true, /*instance=*/false};
                needs.every_painted_modifier = true;
                if (!resolve_paint_target(params, target, error, needs, target_channel_of(params)))
                    return nlohmann::json{{"status", "error"}, {"message", error}};

                PaintSelection selection;
                if (!resolve_paint_selection(params, {}, /*all_slots_default=*/true, selection, error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};
                // A texture clear is refused while a bake or another job holds the UI worker, as a texture write is.
                if (selection.texture)
                    if (const auto refusal = edit_job_refusal(!plater->get_ui_job_worker().is_idle(), "clear_object_paint"))
                        return nlohmann::json{{"status", "error"}, {"message", *refusal}};

                // Every refusal is behind us. A texture paint panel open on this object holds strokes it has not written
                // back, which a clear would lose or the panel would write over it: close it first, then ask what
                // changes. Closing is the panel's own undo step, taken even when the clear then finds nothing to clear.
                std::string closed_tool;
                if (selection.texture && texture_panel_open_on(*plater, target.object_id))
                    if (const auto failed = close_toolbar_tool_for_change(*plater, target.object_id, target.object->volumes.size(), closed_tool))
                        return *failed;

                std::vector<PaintChannel> channels(selection.modes.begin(), selection.modes.end());
                for (int slot : selection.texture_slots)
                    channels.push_back(PaintChannel::texture(slot));

                // Asked before the first write, because a snapshot has to precede the mutation it
                // protects and this is the only order in which "will anything change" can still be
                // answered. has_volume_paint is the same emptiness test clear_volume_paint makes,
                // so the two cannot disagree.
                bool will_change = false, texture_will_change = false;
                for (const PaintChannel& channel : channels)
                    for (Slic3r::ModelVolume* mv : target.volumes)
                        if (has_volume_paint(*mv, channel)) {
                            will_change = true;
                            texture_will_change |= channel.mode == PaintMode::Texture;
                        }

                // Any other open toolbar tool is closed right before the change, and only for one: a paint panel open on
                // the object keeps its own copy of the paint and would write the cleared paint back with its next stroke;
                // closing takes its own undo step, which a call that changes nothing must not leave.
                if (will_change && closed_tool.empty())
                    if (const auto failed = close_toolbar_tool_for_change(*plater, target.object_id, target.object->volumes.size(), closed_tool))
                        return *failed;

                // Snapshot before the first write, so one undo restores every mode this call
                // cleared -- but only when there is a write to protect. Plater::priv::take_snapshot
                // refreshes dirty_state from the undo stack (Plater.cpp:14316), so an unconditional
                // one put an undo entry that restores nothing into the user's history and marked
                // the project dirty for a call that changed nothing.
                // Named per mode, the same reason paint_object is: a clear-all call would otherwise
                // leave four identical "Clear Object Paint" entries in the undo menu.
                if (will_change)
                    plater->take_snapshot(_u8L("Clear Object Paint") + " (" + selection.label + ")");

                nlohmann::json cleared = nlohmann::json::array();
                bool           changed = false, texture_changed = false, paint_changed = false;
                for (const PaintChannel& channel : channels) {
                    // A subset reference into `volumes` below, not a second listing of the volumes
                    // themselves.
                    nlohmann::json cleared_volume_ids = nlohmann::json::array();
                    for (std::size_t i = 0; i < target.volumes.size(); ++i)
                        if (clear_volume_paint(*target.volumes[i], channel))
                            cleared_volume_ids.push_back(target.volume_ids[i]);
                    const bool any = !cleared_volume_ids.empty();
                    changed |= any;
                    texture_changed |= any && channel.mode == PaintMode::Texture;
                    paint_changed |= any && channel.mode != PaintMode::Texture;
                    nlohmann::json entry = {{"mode", paint_mode_name(channel.mode)},
                                            {"volumes_cleared", int(cleared_volume_ids.size())},
                                            {"cleared_volume_ids", cleared_volume_ids}};
                    if (channel.mode == PaintMode::Texture)
                        entry["texture_layer"] = channel.texture_layer;
                    cleared.push_back(std::move(entry));
                }

                // clear_volume_paint never moves a vertex, so refresh_after_paint's constraint holds
                // here exactly as it does for paint_object: reuse it rather than reimplement the GUI
                // bookkeeping it owes (object-list refresh, every instance's plate notified, reslice).
                // Skipped when nothing was written, for the same reason the snapshot is: a call that
                // changed nothing has no reason to reschedule the background process. Texture masks owe the
                // lighter refresh (the slicer never reads them).
                if (texture_changed)
                    refresh_after_texture_paint(target);
                if (paint_changed)
                    refresh_after_paint(target);

                // Same set of volumes for every mode this call touched, so it is reported once
                // rather than repeated identically in each entry of `cleared` above. Built after
                // the clearing loop so `modes` reflects the result, not the pre-clear state: an
                // agent can confirm the clear from this response alone, without a second
                // get_object_paint call. The same per-volume shape paint_object and
                // get_object_paint report `volumes` in (volume_id, name, original_facets,
                // bounding_box, modes) -- one concept, one shape across the feature.
                nlohmann::json volumes = nlohmann::json::array();
                for (std::size_t i = 0; i < target.volumes.size(); ++i) {
                    Slic3r::ModelVolume* mv = target.volumes[i];
                    nlohmann::json by_mode = nlohmann::json::object();
                    for (PaintMode mode : selection.modes)
                        by_mode[paint_mode_name(mode)] = painted_json(*mv, mode);
                    nlohmann::json volume = {
                        {"volume_id", target.volume_ids[i]},
                        {"name", mv->name},
                        {"original_facets", int(mv->mesh().its.indices.size())},
                        // No instance_id parameter on this tool, so always instance 0's -- the
                        // same convention set_brim_ears uses for the same reason.
                        {"bounding_box", bbox_json(mv->mesh().transformed_bounding_box(
                            volume_to_plate(*target.object, *mv, target.instance_idx)))},
                        {"modes", by_mode}
                    };
                    // The texture layers' paint as get_object_paint reports it, read after the clear.
                    if (selection.texture)
                        volume["texture"] = {{"layers", texture_paint_layers_cleared_json(selection.texture_slots)}};
                    // A painted modifier keeps its volume, depth and settings: say so beside its cleared area.
                    if (mv->is_painted_modifier()) {
                        volume.update(painted_modifier_row_fields(*target.object, std::size_t(target.volume_ids[i])));
                        volume.update(painted_modifier_coverage_json(*mv));
                    }
                    volumes.push_back(std::move(volume));
                }

                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", target.object_id},
                    {"object_name", target.object->name},
                    {"volumes", volumes},
                    {"cleared", cleared},
                    {"annotation_changed", changed},
                    {"active_warnings", get_active_warnings_json(plater)}
                };
                if (!changed)
                    result["info_messages"] = std::vector<std::string>{
                        "Nothing was cleared: the requested annotation(s) were already empty."};
                add_no_painted_modifier_answer(result, target, selection);
                return with_closed_tool(std::move(result), closed_tool);
            });
        }
    });

    register_tool({
        "set_brim_ears",
        ToolCategory::Painting,
        "Place brim ears at plate points",
        "Place brim ears on an object -- the small tabs the brim adds at chosen points. Brim ears "
        "are NOT facet paint: they are points on the object (ModelObject::brim_points), so they "
        "have their own tool. Positions are PLATE millimetres, the same frame get_object_info "
        "reports its bounding_box in -- but for the numbers, use THIS call's own bounding_box in "
        "the response (or get_object_paint's), not get_object_info's: that one spans every "
        "instance of the object, and matches this tool's, instance 0's, only when the object has "
        "one instance. Only x and y matter, because an ear always sits on the "
        "bottom of the object. Brim ears are stored per object, not per instance, and slicing "
        "resolves them through instance 0 only, so instance_id must be 0 (or omitted), and this "
        "response's bounding_box is always instance 0's regardless. Pass an empty points array "
        "with append left false to remove them all. They only produce brim unless brim_type is "
        "'painted'.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {{"type", "integer"}, {"description", "Object index (0-based)"}}},
                {"instance_id", {
                    {"type", "integer"},
                    {"description", "Must be 0 (or omitted): brim ears are object-level data and "
                                    "slicing resolves them through instance 0 only"}
                }},
                {"points", {
                    {"type", "array"},
                    {"items", {
                        {"type", "object"},
                        {"properties", {
                            {"x", {{"type", "number"}}},
                            {"y", {{"type", "number"}}},
                            {"z", {{"type", "number"},
                                   {"description", "Accepted and ignored: an ear always sits on the object's underside. "
                                                   "Here so the brim_ears a response lists can be sent back as they are."}}},
                            {"radius", {{"type", "number"}, {"description", "Ear radius in mm, 0.1 to 100"}}}
                        }},
                        {"required", {"x", "y"}},
                        {"additionalProperties", false}
                    }},
                    {"description", "Ear positions in plate mm. An empty array removes every ear, "
                                    "when append is left false."}
                }},
                {"radius", {
                    {"type", "number"},
                    {"description", "Default radius for points that do not carry one (default 5.0 mm)"}
                }},
                {"append", {
                    {"type", "boolean"},
                    {"description", "false (default) replaces the object's ears; true adds to them"}
                }}
            }},
            {"required", {"object_id", "points"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([params]() -> nlohmann::json {
                Plater*     plater = wxGetApp().plater();
                PaintTarget target;
                std::string error;
                // No volumes: brim ears are BrimPoints on the ModelObject, not facets on a volume,
                // so this tool neither declares volume_id in its schema nor needs the object to
                // own a model part. Resolving them anyway refused an object with no model part
                // ("Object N has no model parts to paint", from a tool that paints nothing) and
                // read an undeclared volume_id, which could reject the call outright when it named
                // a modifier.
                if (!resolve_paint_target(params, target, error, PaintTargetNeeds{/*volumes=*/false, /*instance=*/true}))
                    return nlohmann::json{{"status", "error"}, {"message", error}};

                // brim_points is object-level data. Brim.cpp:368-374 hardcodes instances[0]'s
                // transformation when it reads brim_points back for slicing, so a write through
                // any other instance's frame would store a point that slicing reinterprets
                // through instance 0 -- printed somewhere else, or dropped by the world-z>0 test
                // -- while this same call's response (built through that other instance's frame)
                // would still read back looking correct. There is no correct non-zero frame here,
                // so this is rejected outright rather than accepted with a caveat.
                if (target.instance_idx != 0)
                    return nlohmann::json{{"status", "error"},
                                          {"message", "brim ears are stored per object, not per "
                                                      "instance, and slicing resolves them through "
                                                      "instance 0, so only instance_id: 0 is "
                                                      "meaningful here"}};

                // tools/call refuses a call without points (it is required), but not one whose points
                // is not an array, which the loop below could not read.
                if (!params.contains("points") || !params["points"].is_array())
                    return nlohmann::json{{"status", "error"},
                                          {"message", "points must be an array of {x, y, radius?}"}};

                // The gizmo's own bounds (GLGizmoBrimEars.cpp:18-19). Its default radius is derived
                // from the initial layer line width; 5.0 mm is a printable stand-in for a tool that
                // has no nozzle context of its own to lean on and states its default in the schema.
                constexpr double k_radius_min = 0.1;
                constexpr double k_radius_max = 100.0;
                double default_radius = 5.0;
                if (params.contains("radius") &&
                    !parse_number_field(params["radius"], "radius", default_radius, error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};

                Slic3r::BrimPoints points;
                for (const nlohmann::json& entry : params["points"]) {
                    if (!entry.is_object() || !entry.contains("x") || !entry.contains("y"))
                        return nlohmann::json{{"status", "error"},
                                              {"message", "every point needs x and y in plate millimetres"}};
                    double x = 0.0, y = 0.0;
                    if (!parse_number_field(entry["x"], "x", x, error) ||
                        !parse_number_field(entry["y"], "y", y, error))
                        return nlohmann::json{{"status", "error"}, {"message", error}};
                    // Brim.cpp:385 scales a stored ear into an int32_t (`scale_(pos.x())`), so a
                    // coordinate past 2^31 microns overflows it during slicing -- undefined
                    // behaviour reached from a plain MCP call. parse_number_field already refuses
                    // NaN and infinity; this is the magnitude half of the same guard. The bound is
                    // below the 2147.48 mm hard limit so the arithmetic never reaches it, and it is
                    // far outside any real build plate, so it rejects only mistakes (microns passed
                    // where millimetres were meant is the usual one).
                    constexpr double k_brim_xy_max = 2000.0;
                    if (std::abs(x) > k_brim_xy_max || std::abs(y) > k_brim_xy_max)
                        return nlohmann::json{{"status", "error"},
                                              {"message", "brim ear x/y must be within +/-" +
                                                          std::to_string(k_brim_xy_max) +
                                                          " mm of the plate origin; got x=" +
                                                          std::to_string(x) + ", y=" + std::to_string(y)}};
                    double radius = default_radius;
                    if (entry.contains("radius") && !parse_number_field(entry["radius"], "radius", radius, error))
                        return nlohmann::json{{"status", "error"}, {"message", error}};
                    if (radius < k_radius_min || radius > k_radius_max)
                        return nlohmann::json{{"status", "error"},
                                              {"message", "radius " + std::to_string(radius) + " out of range " +
                                                          std::to_string(k_radius_min) + ".." +
                                                          std::to_string(k_radius_max)}};
                    // An ear always sits on the underside: brim_point_to_object pins world z to
                    // -0.0001 and converts to object-local, exactly what GLGizmoBrimEars.cpp
                    // (~395-397) does on a click, and Brim.cpp:373-374 skips any stored point
                    // whose world z is above 0.
                    const Slic3r::Vec3f local = brim_point_to_object(*target.object, x, y, target.instance_idx);
                    points.emplace_back(local, float(radius));
                }

                // append must come through parse_boolean_param, not a typed json::value default:
                // a client with a stale cached schema sends "true"/"false" as a string, and
                // json::value<bool> throws type_error.302 on that instead of reading it.
                bool append = false;
                if (params.contains("append") && !parse_boolean_param(params["append"], append))
                    return nlohmann::json{{"status", "error"}, {"message", "append must be true or false"}};

                // The ears it already has (or nothing to append) change nothing: no undo step, which
                // would drop the redo stack, and no plate loses its slice.
                const bool changed = brim_ears_change(target.object->brim_points, points, append);
                if (changed) {
                    plater->take_snapshot(_u8L("Set Brim Ears"));
                    if (!append)
                        target.object->brim_points.clear();
                    target.object->brim_points.insert(target.object->brim_points.end(), points.begin(), points.end());

                    // Direct field mutation, not a paint annotation write: nothing else marks the
                    // project dirty for this change, so it is done explicitly here, the same way
                    // GLGizmoBrimEars::update_model_object does right after the same assignment.
                    plater->set_plater_dirty(true);
                    // brim_points carries no vertex and is not part of any mesh or convex hull, so
                    // this write leaves geometry untouched -- refresh_after_paint's one precondition
                    // (see its docblock above) -- and reusing it here covers the object-list refresh,
                    // every instance's plate notification and the reslice reschedule the gizmo's own
                    // update_model_object performs, without a second copy of that bookkeeping.
                    refresh_after_paint(target);
                }

                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", target.object_id},
                    {"object_name", target.object->name},
                    {"coordinate_frame", "plate"},
                    {"instance_id", int(target.instance_idx)},
                    // The same field name and shape paint_object and get_object_paint report
                    // (bbox_json of a plate-frame BoundingBoxf3), so an agent placing ears near an
                    // edge reads it from the box these tools actually use, not from
                    // get_object_info's, which spans every instance. Always instance 0's, the same instance brim_points resolve
                    // through -- target.instance_idx is already guaranteed 0 above.
                    {"bounding_box", bbox_json(object_plate_bbox(*target.object, target.instance_idx))},
                    {"brim_ear_count", int(target.object->brim_points.size())},
                    {"brim_ears", brim_ears_json(*target.object, target.instance_idx)},
                    {"changed", changed},
                    {"active_warnings", get_active_warnings_json(plater)}
                };

                // Painted ears are only produced when brim_type is btPainted (Brim.cpp:449 and
                // Brim.cpp:530), so say so rather than let the caller slice and find no brim.
                const Slic3r::DynamicPrintConfig& global =
                    wxGetApp().preset_bundle->prints.get_edited_preset().config;
                const Slic3r::DynamicPrintConfig& object_cfg = target.object->config.get();
                const Slic3r::ConfigOption* brim_type_option =
                    effective_print_option(object_cfg, global, "brim_type");
                const Slic3r::BrimType brim_type = brim_type_option
                    ? static_cast<Slic3r::BrimType>(brim_type_option->getInt())
                    : Slic3r::BrimType::btAutoBrim;
                if (brim_type != Slic3r::BrimType::btPainted && !target.object->brim_points.empty())
                    result["info_messages"] = std::vector<std::string>{
                        "Brim ears are placed but will not be printed while brim_type is not 'painted'. "
                        "Set brim_type to 'painted' with apply_config or set_object_config."};

                return result;
            });
        }
    });

    register_tool({
        "get_object_paint",
        ToolCategory::Painting,
        "Read back an object's paint and ears",
        "Read what is currently painted on an object: per-volume facet counts and surface "
        "coverage for each of the four paint modes (color, support, seam, fuzzy_skin), plus its "
        "brim ears. mode texture (with texture_layer for one layer, else every layer of the object's stack) reads "
        "the texture displacement masks instead, per volume under `texture`: {layers: [{layer, painted_facets, "
        "coverage_percent, stale}]} (stale only when true: the mask points at facets the mesh no longer has); "
        "without mode the answer carries both. Coordinates are PLATE millimetres, the same frame get_object_info reports "
        "its bounding_box in. Use it to verify a paint_object call did what you asked. "
        "coverage_percent is how much of the surface a state covers -- use that. Do not divide "
        "facet_count by original_facets: facet_count counts the leaf triangles a paint stroke "
        "subdivided the mesh into, so on a painted volume it can exceed the original count.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Object index (0-based)"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", -1},
                    {"description", "Part index within the object (0-based); omit, or pass -1, for every part"}
                }},
                {"instance_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Which instance's transform defines plate coordinates (default 0). "
                                    "Paint is shared by every instance. Brim ears are reported through "
                                    "instance 0 regardless of this value (see brim_ears_instance_id in "
                                    "the response): slicing resolves brim_points through instance 0 "
                                    "only, unlike paint."}
                }},
                {"mode", {
                    {"type", "string"},
                    {"enum", {"color", "support", "seam", "fuzzy_skin", "texture", "painted_modifier"}},
                    {"description", "Omit to report the four paint modes and the texture layers' paint; texture "
                                    "reads only the texture displacement masks; painted_modifier reports the painted modifier "
                                    "volume_id names, or every one of the object, each with its host, depth, coverage of the "
                                    "host's surface and settings"}
                }},
                {"texture_layer", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"maximum", int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) - 1},
                    {"description", "mode=texture only: report this layer slot; omit for every layer of the "
                                    "object's stack"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::vector<MaskInput> mask_inputs; // the target volumes' masks, copied for the report made off the main thread
            std::vector<int>       texture_slots;
            bool                   with_texture = false;
            nlohmann::json         result = run_on_main_thread([&params, &mask_inputs, &texture_slots, &with_texture]() -> nlohmann::json {
                PaintTarget      target;
                std::string      error;
                PaintTargetNeeds needs;
                needs.every_painted_modifier = true;
                if (!resolve_paint_target(params, target, error, needs, target_channel_of(params)))
                    return nlohmann::json{{"status", "error"}, {"message", error}};

                PaintSelection selection;
                if (!resolve_paint_selection(params, layer_slots_of(texture_stack_owner(*target.object)), /*all_slots_default=*/false, selection, error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};
                const std::vector<PaintMode>& modes = selection.modes;
                // Without a mode the texture layers are reported beside the four modes; texture alone is the layers.
                with_texture = selection.texture || !selection.named_mode;
                texture_slots = selection.texture ? selection.texture_slots : layer_slots_of(texture_stack_owner(*target.object));
                if (with_texture)
                    for (std::size_t i = 0; i < target.volumes.size(); ++i)
                        mask_inputs.push_back(mask_input_of(*target.volumes[i], target.volume_ids[i], &texture_slots));

                nlohmann::json        volumes = nlohmann::json::array();
                // Merged as the per-volume boxes are computed rather than by a second pass through
                // target_plate_bbox, which would walk every vertex of every volume twice.
                Slic3r::BoundingBoxf3 object_bbox;
                int                   original_facets_total = 0;
                for (std::size_t i = 0; i < target.volumes.size(); ++i) {
                    Slic3r::ModelVolume* mv = target.volumes[i];
                    nlohmann::json by_mode = nlohmann::json::object();
                    for (PaintMode mode : modes)
                        by_mode[paint_mode_name(mode)] = painted_json(*mv, mode);
                    const Slic3r::BoundingBoxf3 volume_bbox = mv->mesh().transformed_bounding_box(
                        volume_to_plate(*target.object, *mv, target.instance_idx));
                    object_bbox.merge(volume_bbox);
                    original_facets_total += int(mv->mesh().its.indices.size());
                    nlohmann::json volume = {
                        {"volume_id", target.volume_ids[i]},
                        {"name", mv->name},
                        // Original triangles. Deliberately not named facets_total: the per-state
                        // facet_count is a count of leaf triangles, so the two are not a part and
                        // a whole and dividing them can exceed 100%. coverage_percent is the ratio.
                        {"original_facets", int(mv->mesh().its.indices.size())},
                        {"bounding_box", bbox_json(volume_bbox)},
                        {"modes", by_mode}
                    };
                    // A painted modifier: its host, depth, settings, and how much of the host's surface it claims.
                    if (mv->is_painted_modifier()) {
                        volume.update(painted_modifier_row_fields(*target.object, std::size_t(target.volume_ids[i])));
                        volume.update(painted_modifier_coverage_json(*mv));
                    }
                    volumes.push_back(std::move(volume));
                }

                // brim_points is object-level data that Brim.cpp resolves through instance 0 only
                // when slicing (unlike paint, which every instance shares in its own frame), so it
                // is always reported through instance 0 here, independent of instance_id -- which
                // instance the paint volumes/bounding_box above are read through. Named explicitly
                // in the response, not left implicit, so a caller reading a non-zero instance_id
                // does not assume brim_ears shares that frame too. set_brim_ears enforces the same
                // instance 0 rule on the write side, so the two agree.
                nlohmann::json answer = {
                    {"status", "success"},
                    {"object_id", target.object_id},
                    {"object_name", target.object->name},
                    {"coordinate_frame", "plate"},
                    {"instance_id", int(target.instance_idx)},
                    // Null for a painted_modifier read of an object with none: no volume, no box.
                    {"bounding_box", target.volumes.empty() ? nlohmann::json(nullptr) : bbox_json(object_bbox)},
                    // The same sum paint_object reports under the same name, so a caller comparing
                    // a write against a read is comparing two fields that mean the same thing.
                    {"original_facets_total", original_facets_total},
                    {"volumes", volumes},
                    {"brim_ears_instance_id", 0},
                    {"brim_ears", brim_ears_json(*target.object, 0)}
                };
                add_no_painted_modifier_answer(answer, target, selection);
                return answer;
            });
            if (result.value("status", "") != "success" || !with_texture)
                return result;
            // The texture masks are walked here, off the main thread, from the copies.
            const auto reports = mask_reports(mask_inputs, &texture_slots);
            for (std::size_t i = 0; i < reports.size() && i < result["volumes"].size(); ++i)
                result["volumes"][i]["texture"] = {{"layers", texture_paint_layers_json(reports[i], texture_slots)}};
            return result;
        }
    });

    register_tool({
        "get_object_components",
        ToolCategory::Models,
        "Loose parts and stray shells of a mesh",
        "Find loose parts, stray shells and mesh fragments: the connected shells of each MODEL PART's mesh "
        "-- component id, facet count, area and a "
        "plate-frame bounding box. Parts only: modifiers, negative volumes and support blockers are "
        "not listed here, so this is not a census of the object's volumes; get_object_info's `volumes` "
        "is, with each volume's type and filament. A generated or assembled model often has a feature (a bag, a "
        "wheel) as its own shell; paint_object {selection: \"component\", component: <id>} paints "
        "exactly that shell. Ids are stable for a given mesh: discovery order by lowest facet "
        "index. Coordinates are PLATE millimetres. On a mesh of millions of facets this takes "
        "seconds; it runs off the GUI thread, so other tools keep answering meanwhile.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {{"type", "integer"}, {"minimum", 0}, {"description", "Object index (0-based)"}}},
                {"volume_id", {{"type", "integer"}, {"minimum", -1},
                               {"description", "Part index within the object (0-based); omit, or pass -1, for every part"}}},
                {"instance_id", {{"type", "integer"}, {"minimum", 0},
                                 {"description", "Which instance's transform defines plate coordinates (default 0)"}}}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            PaintPlan plan;
            nlohmann::json gate = run_on_main_thread([&params, &plan]() -> nlohmann::json {
                PaintTarget target;
                std::string error;
                if (!resolve_paint_target(params, target, error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};
                plan = capture_paint_plan(target);
                return nlohmann::json{{"status", "success"}, {"object_name", target.object->name}};
            });
            if (gate.value("status", "") != "success")
                return gate;

            // Worker thread: the flood fill over the neighbour index, per volume.
            nlohmann::json volumes = nlohmann::json::array();
            for (const PaintPlanVolume& pv : plan.volumes) {
                const std::vector<ComponentInfo> shells     = shells_most_facets_first(pv.mesh->its, pv.to_plate);
                nlohmann::json                   components = nlohmann::json::array();
                for (const ComponentInfo& c : shells)
                    components.push_back(component_json(c));
                volumes.push_back({{"volume_id", pv.volume_id},
                                   {"name", pv.name},
                                   {"original_facets", int(pv.mesh->its.indices.size())},
                                   {"bounding_box", bbox_json(pv.mesh->transformed_bounding_box(pv.to_plate))},
                                   {"component_count", int(shells.size())},
                                   {"components", components}});
            }

            return nlohmann::json{{"status", "success"},
                                  {"object_id", plan.object_id},
                                  {"object_name", gate.value("object_name", "")},
                                  {"coordinate_frame", "plate"},
                                  {"instance_id", int(plan.instance_idx)},
                                  {"volumes", volumes}};
        }
    });

    register_tool({
        "pick_facet",
        ToolCategory::Painting,
        "The facet a point, ray or pixel hits",
        "Find the facet a point, a ray, or a pixel of a render lands on. Give ONE of: point "
        "[x,y,z] (plate mm; snaps to the nearest surface), ray {origin, direction} (plate mm; "
        "first hit), or pixel [u,v] plus the `camera` object from a render_plate_view result "
        "(u right, v down, (0,0) top-left). Returns the volume, facet, plate point and normal -- "
        "feed `point` straight into paint_object {selection: \"connected\", seed: {point}}. "
        "include_component adds the shell id for paint_object {selection: \"component\"}; it "
        "costs a pass over the mesh. texture_layers lists the slots of the texture displacement layers "
        "whose paint covers part or all of the picked facet (empty when none).",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {{"type", "integer"}, {"minimum", 0}, {"description", "Object index (0-based)"}}},
                {"volume_id", {{"type", "integer"}, {"minimum", -1},
                               {"description", "Restrict to one part (0-based); omit, or pass -1, to search every part"}}},
                {"instance_id", {{"type", "integer"}, {"minimum", 0},
                                 {"description", "Which instance's transform defines plate coordinates (default 0)"}}},
                {"point", {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3},
                           {"description", "Plate mm; the nearest surface point is picked"}}},
                {"ray", {{"type", "object"},
                         {"properties", {{"origin", {{"type", "array"}, {"items", {{"type", "number"}}}}},
                                         {"direction", {{"type", "array"}, {"items", {{"type", "number"}}}}}}},
                         {"additionalProperties", false},
                         {"description", "Plate mm; the first surface along the ray is picked"}}},
                {"pixel", {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2},
                           {"description", "[u, v] in the render's pixels, (0,0) top-left; needs `camera`"}}},
                {"camera", {{"type", "object"},
                            {"description", "The `camera` object a render_plate_view view returned, unchanged"}}},
                {"include_component", {{"type", "boolean"},
                                       {"description", "Also report the shell id of the hit facet (default false)"}}}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // Resolve the query first: it needs no Model, and a bad query should fail before any hop.
            const int given = int(params.contains("point")) + int(params.contains("ray")) + int(params.contains("pixel"));
            if (given != 1)
                return nlohmann::json{{"status", "error"},
                                      {"message", "give exactly one of point, ray, or pixel (+ camera)"}};

            std::string error;
            bool        by_point = false;
            Slic3r::Vec3d point = Slic3r::Vec3d::Zero(), origin = Slic3r::Vec3d::Zero(), dir = Slic3r::Vec3d::Zero();
            if (params.contains("point")) {
                by_point = true;
                if (!read_vec3(params["point"], point, "point", error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};
            } else if (params.contains("ray")) {
                const nlohmann::json& ray = params["ray"];
                if (!ray.is_object() || !ray.contains("origin") || !ray.contains("direction") ||
                    !read_vec3(ray["origin"], origin, "ray.origin", error) ||
                    !read_vec3(ray["direction"], dir, "ray.direction", error))
                    return nlohmann::json{{"status", "error"},
                                          {"message", error.empty() ? "ray needs origin and direction" : error}};
                if (dir.squaredNorm() == 0.0)
                    return nlohmann::json{{"status", "error"}, {"message", "ray.direction must not be zero"}};
            } else {
                if (!params.contains("camera"))
                    return nlohmann::json{{"status", "error"},
                                          {"message", "pixel needs the `camera` object from the render it came from"}};
                CameraFrame camera;
                if (!parse_camera_frame(params["camera"], camera, error))
                    return nlohmann::json{{"status", "error"}, {"message", error}};
                const nlohmann::json& px = params["pixel"];
                double u = 0.0, v = 0.0;
                if (!px.is_array() || px.size() != 2 || !parse_double_param(px[0], u) || !parse_double_param(px[1], v))
                    return nlohmann::json{{"status", "error"}, {"message", "pixel must be [u, v]"}};
                if (!unproject_pixel_to_ray(camera, u, v, origin, dir))
                    return nlohmann::json{{"status", "error"},
                                          {"message", "camera cannot be inverted (degenerate viewport or matrices)"}};
            }
            bool include_component = false;
            if (params.contains("include_component") && !parse_boolean_param(params["include_component"], include_component))
                return nlohmann::json{{"status", "error"}, {"message", "include_component must be true or false"}};

            // Hop 1: the plan.
            PaintPlan plan;
            std::vector<MaskInput> texture_masks; // the painted volumes' masks, so the texture layers need no hop of their own
            nlohmann::json gate = run_on_main_thread([&params, &plan, &texture_masks]() -> nlohmann::json {
                PaintTarget target;
                std::string err;
                if (!resolve_paint_target(params, target, err))
                    return nlohmann::json{{"status", "error"}, {"message", err}};
                plan = capture_paint_plan(target);
                for (std::size_t i = 0; i < target.volumes.size(); ++i)
                    if (has_texture_paint(*target.volumes[i]))
                        texture_masks.push_back(mask_input_of(*target.volumes[i], target.volume_ids[i]));
                return nlohmann::json{{"status", "success"}};
            });
            if (gate.value("status", "") != "success")
                return gate;

            // Hop 2: the pick, best over every target volume.
            const PaintPlanVolume* best_volume = nullptr;
            SurfacePick            best;
            bool                   any_degenerate = false;
            for (const PaintPlanVolume& pv : plan.volumes) {
                if (!plate_transform_is_invertible(pv.to_plate)) {
                    // scale_object takes a scale of 0 without complaint, which flattens the volume
                    // onto a plane or a point. Nothing on it has a plate position or a normal the
                    // caller could act on, and the picks would hand back NaN -- which serialises
                    // as null under status "success". Skipped, and said out loud below.
                    any_degenerate = true;
                    continue;
                }
                SurfacePick pick;
                const bool  hit = by_point ? pick_nearest_point(*pv.mesh, pv.to_plate, point, pick)
                                           : pick_ray(*pv.mesh, pv.to_plate, origin, dir, pick);
                if (hit && (best_volume == nullptr || pick.distance < best.distance)) {
                    best_volume = &pv;
                    best        = pick;
                }
            }
            if (best_volume == nullptr) {
                std::string message = by_point ? "no surface found (empty meshes?)"
                                               : "the ray does not hit the object";
                if (any_degenerate)
                    message = "object " + std::to_string(plan.object_id) +
                              " has a degenerate transform (a zero scale on some axis), so no point on it "
                              "has a position or a normal to report; rescale it first";
                return nlohmann::json{{"status", "error"}, {"message", message}};
            }

            nlohmann::json result = {
                {"status", "success"},
                {"object_id", plan.object_id},
                {"coordinate_frame", "plate"},
                {"instance_id", int(plan.instance_idx)},
                {"volume_id", best_volume->volume_id},
                {"volume_name", best_volume->name},
                {"facet", best.facet},
                {"point", {best.point_plate.x(), best.point_plate.y(), best.point_plate.z()}},
                {"normal", {best.normal_plate.x(), best.normal_plate.y(), best.normal_plate.z()}},
                {"distance_mm", best.distance},
                {"query", by_point ? "point" : (params.contains("ray") ? "ray" : "pixel")}
            };
            if (include_component) {
                int count = 0;
                const std::vector<int> ids = facet_component_ids(best_volume->mesh->its, count);
                result["component"]       = ids[std::size_t(best.facet)];
                result["component_count"] = count;
            }
            // Which texture layers' masks paint the facet, from the copies taken with the plan (none when the volume
            // has no paint, which needs no work at all).
            std::vector<int> layers;
            for (const MaskInput& input : texture_masks)
                if (input.volume_id == best_volume->volume_id)
                    layers = texture_slots_painting_facet(input, best.facet);
            result["texture_layers"] = layers;
            return result;
        }
    });
}
