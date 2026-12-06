// src/slic3r/GUI/OrcaMCP/OrcaMCPLayerGcode.hpp
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "libslic3r/CustomGCode.hpp"
#include "OrcaMCPFilamentSlots.hpp"

// G-code at a layer -- a pause, a filament change, custom G-code or the printer's template -- as the
// Preview's layer slider adds, edits and deletes it (IMSlider::render_add_menu / render_edit_menu,
// add_code_as_tick, add_custom_gcode, delete_tick; TickCodeInfo::add_tick). The slider works only on the
// plate the Preview shows and posts its change when the preview canvas next draws, so add_layer_gcode and
// delete_layer_gcode edit the same data, the plate's CustomGCode::Info (Model::plates_custom_gcodes), by
// the slider's rules, and then run what the slider's change runs (Plater::on_layer_gcodes_changed). No wx:
// the tests drive it with plain values (tests/slic3rutils/test_layer_gcode.cpp).

namespace Slic3r {
class DynamicPrintConfig;
class ModelObject;
class Print;
namespace GUI { namespace OrcaMCP {

// What add_layer_gcode's `type` takes, as the slider's menu names them.
enum class LayerGcodeKind { pause, filament_change, custom, template_gcode };

std::optional<LayerGcodeKind> layer_gcode_kind_named(const std::string& name);
// The name a stored item's type is reported by: pause, filament_change, custom, template, and
// color_change or unknown for what an older project may hold (the slider offers neither).
std::string layer_gcode_type_name(CustomGCode::Type type);

// What decides what the slider offers on a plate (Preview::update_layers_slider,
// update_layers_slider_mode, IMSlider::SetDrawMode, SetModeAndOnlyExtruder).
struct LayerGcodeRules
{
    FilamentSlotsState       slots;            // the project's filament slots, which the menu lists
    std::vector<std::string> filament_colors;  // one per slot (filament_colour): a filament change's colour
    std::vector<int>         plate_filaments;  // PartPlate::get_extruders_without_support, 1-based: what a pause records
    // The filaments the plate's objects print, 1-based, as the slicer counts them (Print::object_extruders, which the
    // Preview's slider decides by): known from the plate's Print only while it is current and up to date.
    std::optional<std::vector<int>> object_filaments;
    // The top of the highest object the slicer prints on the plate, in mm from the bed, the largest layer height an
    // object on it can print with, and the largest Z shrinkage compensation of its filaments (%, 100 without): the
    // slicer's layers reach at least the top as it scales it less half such a layer (layers_reach_mm). Tells a change
    // at a layer the slicer reaches before the plate's layers are known.
    std::optional<double> objects_top_mm;
    double                largest_layer_mm    = 0.;
    double                z_shrinkage_percent = 100.;
    bool                       by_object            = false; // the plate prints one object after another
    bool                       template_gcode_empty = true;  // the printer's template_custom_gcode
    // The plate's spiral vase mode is not here: upstream (#17054) prints a vase plate's filament changes (the change
    // layer flat), so vase mode decides nothing about them, here or in CustomGCode::tool_changes_off.
};

// The slider's mode, which it writes into the plate's Info with every change: MultiAsSingle when the
// project has several filaments and the plate prints with one or more, SingleExtruder otherwise.
CustomGCode::Mode slider_mode(const LayerGcodeRules& rules);
// The filament a pause, template or custom G-code records (IMSlider's max(1, m_only_extruder)).
int recorded_filament(const LayerGcodeRules& rules);

// The layer (0-based) a stored item at `print_z` is shown at: the first layer at or above it, within the
// slider's tolerance (IMSlider::get_tick_from_value), or nullopt past the last layer.
std::optional<std::size_t> layer_of(const std::vector<double>& layer_zs, double print_z);

// An add_layer_gcode call.
struct LayerGcodeRequest
{
    LayerGcodeKind kind     = LayerGcodeKind::pause;
    int            filament = 0;  // filament_change: 1-based slot
    std::string    gcode;         // custom
};

// How the slicer takes the plate's filament changes recorded in `mode` (CustomGCode::tool_changes_off, the rule the
// Preview's slider shows them by), or nullopt when only the filaments its objects print could tell and they are not known.
std::optional<CustomGCode::ToolChangesOff> filament_changes_off(const LayerGcodeRules& rules, CustomGCode::Mode mode);

// Why add_layer_gcode refuses `request` on this plate whatever the layer, or nullopt: a plate printed by object, and the
// kind's own rules (a template the printer lacks, custom G-code's length, a filament change the slider does not offer).
// A filament change on a plate whose objects' filaments are not known yet is refused only once they are.
std::optional<std::string> layer_gcode_request_refusal(const LayerGcodeRequest& request, const LayerGcodeRules& rules);

// The height the slicer's layers reach at least, before the plate is sliced: the top of its highest object as the slicer
// slices it -- scaled by 100 / `z_shrinkage_percent` (Print::shrinkage_compensation) -- less half the largest layer an
// object can print with there, since generate_object_layers stops once the next layer's middle would pass the top. A
// raft only lifts the layers. Z shrinkage under 100 % is left out, though the slicer applies it (every filament at 95 %
// slices the objects taller): a taller slice reaches higher, so the bound stays one the slicer's layers reach.
double layers_reach_mm(double objects_top_mm, double z_shrinkage_percent, double largest_layer_mm);

// The largest layer `object` can print with under `config`, the full config its plate slices with: its own layer height
// or the print preset's, the first layer's (an object one layer tall), its layer ranges', and with a variable or
// adaptive layer height profile both the largest height stored in it, which the slicer takes as it is (a profile
// painted for another nozzle, or loaded from a 3MF, is never held to this one's limit), and the largest any extruder's
// nozzle allows, as the slicer reads it (Slicing::max_layer_height_from_nozzle: a max_layer_height of 0, its default,
// is 3/4 of the nozzle).
double object_largest_layer_mm(const ModelObject& object, const DynamicPrintConfig& config);

// What an add or a delete did: the item it wrote or removed, and one it replaced.
struct LayerGcodeChange
{
    bool                             changed = false;
    CustomGCode::Item                item{};
    std::optional<CustomGCode::Item> replaced;
};

// Adds the request at layer `layer` (0-based) of `layer_zs` to `info`, or edits what is there where the
// slider's Edit would (a custom G-code's text, a filament change's filament). Returns why not, before
// changing anything: a by-object plate; a layer that holds another kind (the slider offers only Delete
// there); a template the printer has none of; empty or too long custom G-code; a filament change on a
// project of one filament, on a plate printed with several, or to a slot the project lacks. A request for
// what is already there changes nothing.
std::optional<std::string> add_layer_gcode(CustomGCode::Info& info, const std::vector<double>& layer_zs, std::size_t layer,
                                           const LayerGcodeRequest& request, const LayerGcodeRules& rules, LayerGcodeChange& change);

// Removes the item at layer `layer`, as the slider's Delete does, or says there is none.
std::optional<std::string> delete_layer_gcode(CustomGCode::Info& info, const std::vector<double>& layer_zs, std::size_t layer,
                                              LayerGcodeChange& change);

// Which slice a plate's layers were read from: each object's slicing and support steps, with the stamp each
// took when it was last done. A step done again takes a new stamp, so the same stamps are the same layers;
// "the steps are done", which is all the Print tells otherwise, holds for another slice's layers too.
struct SliceLayersStamp
{
    std::vector<std::array<std::size_t, 3>> objects; // {model object id, slicing step's stamp, support step's stamp}
    bool operator==(const SliceLayersStamp& other) const { return objects == other.objects; }
    bool operator!=(const SliceLayersStamp& other) const { return !(*this == other); }
};

// The stamp of `print`'s layers, or nullopt while an object's layers or support are not done.
std::optional<SliceLayersStamp> slice_layers_stamp(const Print& print);

// One item as get_scene_info's layer_gcodes and the tools' answers give it: {layer (1-based, null when
// the plate's layers are not known), z_mm, type, filament (a filament change), gcode (custom)}.
nlohmann::json layer_gcode_json(const CustomGCode::Item& item, const std::vector<double>* layer_zs);
// The plate's items as layer_gcode_json gives them. With the plate's rules, a filament change also says whether it
// writes a switch in the G-code, as the slicer takes them (CustomGCode::tool_change_effects, and never above the
// plate's last layer): active (true, false or null when not known) and, when false, inactive_reason.
nlohmann::json layer_gcodes_json(const CustomGCode::Info& info, const std::vector<double>* layer_zs, const LayerGcodeRules* rules = nullptr);
// `item` as layer_gcodes_json gives it among `info`'s (with whether it is active), or as layer_gcode_json when it is not
// among them (deleted, or replaced).
nlohmann::json layer_gcode_in(const CustomGCode::Info& info, const CustomGCode::Item& item, const std::vector<double>* layer_zs,
                              const LayerGcodeRules* rules);

}}} // namespace Slic3r::GUI::OrcaMCP
