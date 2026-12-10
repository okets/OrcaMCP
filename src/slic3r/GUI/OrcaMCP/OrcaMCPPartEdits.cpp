// src/slic3r/GUI/OrcaMCP/OrcaMCPPartEdits.cpp
#include "OrcaMCPPartEdits.hpp"

#include "OrcaMCPCommon.hpp"
#include "OrcaMCPFilamentModel.hpp"
#include "OrcaMCPInstanceEdits.hpp"
#include "OrcaMCPNextSteps.hpp"
#include "OrcaMCPPaintedModifier.hpp"
#include "OrcaMCPPaintSelect.hpp"
#include "OrcaMCPTextureDisplacement.hpp"
#include "OrcaMCPUiJob.hpp"

#include "slic3r/GUI/Plater.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleSelector.hpp"

#include <boost/algorithm/string/predicate.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace Slic3r { namespace GUI { namespace OrcaMCP {

namespace {

const std::vector<std::pair<std::string, ModelVolumeType>>& named_volume_types()
{
    static const std::vector<std::pair<std::string, ModelVolumeType>> types = {
        {"part", ModelVolumeType::MODEL_PART},
        {"negative_volume", ModelVolumeType::NEGATIVE_VOLUME},
        {"modifier", ModelVolumeType::PARAMETER_MODIFIER},
        {"support_blocker", ModelVolumeType::SUPPORT_BLOCKER},
        {"support_enforcer", ModelVolumeType::SUPPORT_ENFORCER},
    };
    return types;
}

bool is_support_volume_type(ModelVolumeType type)
{
    return type == ModelVolumeType::SUPPORT_BLOCKER || type == ModelVolumeType::SUPPORT_ENFORCER;
}

Transform3d instance_matrix(const ModelObject& object, std::size_t instance_idx)
{
    return instance_idx < object.instances.size() ? object.instances[instance_idx]->get_matrix() : Transform3d::Identity();
}

// The highest point of instance 0's solid parts: Selection::ensure_not_below_bed keeps it above the
// bed after a part moves.
double instance_top_z(const ModelObject& object)
{
    double top = std::numeric_limits<double>::lowest();
    for (std::size_t i = 0; i < object.volumes.size(); ++i)
        if (object.volumes[i]->is_model_part())
            top = std::max(top, volume_world_box(object, i).max.z());
    return top;
}

const std::set<std::string>& region_setting_keys()
{
    static const std::set<std::string> keys = [] {
        const t_config_option_keys all = PrintRegionConfig().keys();
        return std::set<std::string>(all.begin(), all.end());
    }();
    return keys;
}

const std::set<std::string>& object_setting_keys()
{
    static const std::set<std::string> keys = [] {
        const t_config_option_keys all = PrintObjectConfig().keys();
        return std::set<std::string>(all.begin(), all.end());
    }();
    return keys;
}

} // namespace

std::string object_text(int object_id) { return "Object " + std::to_string(object_id); }

std::string volume_text(int object_id, int volume_id)
{
    return "Volume " + std::to_string(volume_id) + " of object " + std::to_string(object_id);
}

// ---- Reading a call ----

std::optional<std::string> edit_job_refusal(bool ui_job_running, const std::string& tool)
{
    if (ui_job_running)
        return ui_job_busy_message(tool);
    return std::nullopt;
}

std::optional<std::string> center_on_plate_refusal(const nlohmann::json& params)
{
    for (const char* key : {"x", "y", "z", "relative"})
        if (params.contains(key))
            return std::string("center_on_plate moves the box's centre to its plate's centre in X and Y and keeps Z, so it takes no ") +
                   key + ": send center_on_plate alone, or x / y / z without it";
    return std::nullopt;
}

std::optional<int> read_volume_id(const nlohmann::json& params, std::string& error)
{
    if (!params.contains("volume_id"))
        return std::nullopt;
    int volume_id = -1;
    if (!parse_integer_param(params.at("volume_id"), volume_id) || volume_id < 0) {
        error = "volume_id must be a whole number 0 or more, as get_object_info lists the volumes; got " + params.at("volume_id").dump() +
                ": omit volume_id for the whole object";
        return std::nullopt;
    }
    return volume_id;
}

std::optional<bool> read_flag(const nlohmann::json& params, const std::string& key, std::string& error)
{
    if (!params.contains(key))
        return std::nullopt;
    bool value = false;
    if (!parse_boolean_param(params.at(key), value)) {
        error = key + " must be true or false; got " + params.at(key).dump() + ": omit " + key + " for its default";
        return std::nullopt;
    }
    return value;
}

std::optional<std::string> read_text(const nlohmann::json& params, const std::string& key, std::string& error)
{
    if (!params.contains(key))
        return std::nullopt;
    if (!params.at(key).is_string()) {
        error = key + " must be text; got " + params.at(key).dump();
        return std::nullopt;
    }
    return params.at(key).get<std::string>();
}

// ---- Volumes ----

const std::vector<std::string>& volume_type_names()
{
    static const std::vector<std::string> names = [] {
        std::vector<std::string> out;
        for (const auto& [name, type] : named_volume_types())
            out.push_back(name);
        return out;
    }();
    return names;
}

std::optional<ModelVolumeType> volume_type_from_name(const std::string& name)
{
    for (const auto& [known, type] : named_volume_types())
        if (known == name)
            return type;
    return std::nullopt;
}

const std::vector<std::string>& add_volume_type_names()
{
    // painted_modifier last: the object list's Add Painted Modifier, which Change Type does not offer, so
    // volume_type_names (and volume_type_from_name, which set_volume_type reads) stay the menu's own five.
    static const std::vector<std::string> names = [] {
        std::vector<std::string> out = volume_type_names();
        out.push_back("painted_modifier");
        return out;
    }();
    return names;
}

std::optional<std::string> volume_id_error(int object_id, const ModelObject& object, int volume_id)
{
    if (volume_id >= 0 && std::size_t(volume_id) < object.volumes.size())
        return std::nullopt;
    return object_text(object_id) + " has no volume " + std::to_string(volume_id) + ": its volumes are 0 to " +
           std::to_string(int(object.volumes.size()) - 1) + ", as get_object_info lists them";
}

std::string painted_modifier_words(int object_id, int volume_id, int host_volume_id, const std::string& what)
{
    const std::string host = host_volume_id >= 0 ? "volume " + std::to_string(host_volume_id) + ", the part it is painted on"
                                                 : std::string("the part it is painted on");
    return volume_text(object_id, volume_id) + " is a painted modifier: it shares the mesh and placement of " + host +
           ", so " + what + ". Act on that part instead";
}

std::optional<std::string> painted_modifier_refusal(int object_id, const ModelObject& object, int volume_id, const std::string& what)
{
    const ModelVolume& volume = *object.volumes[std::size_t(volume_id)];
    if (!volume.is_painted_modifier())
        return std::nullopt;
    int host_id = -1;
    if (const ModelVolume* part = object.painted_modifier_host(volume))
        for (std::size_t i = 0; i < object.volumes.size(); ++i)
            if (object.volumes[i] == part)
                host_id = int(i);
    return painted_modifier_words(object_id, volume_id, host_id, what);
}

std::vector<int> painted_modifiers_on(const ModelObject& object, int volume_id)
{
    std::vector<int> painted;
    const ModelVolume* host = object.volumes[std::size_t(volume_id)];
    for (std::size_t i = 0; i < object.volumes.size(); ++i) {
        const ModelVolume& volume = *object.volumes[i];
        if (volume.is_painted_modifier() && object.painted_modifier_host(volume) == host)
            painted.push_back(int(i));
    }
    return painted;
}

std::size_t model_part_count(const ModelObject& object)
{
    return std::size_t(std::count_if(object.volumes.begin(), object.volumes.end(), [](const ModelVolume* v) { return v->is_model_part(); }));
}

bool volume_listed_in_object_list(const ModelObject& object, int volume_idx)
{
    if (object.volumes.size() < 2 || volume_idx < 0 || std::size_t(volume_idx) >= object.volumes.size())
        return false;
    return !(object.is_cut() && object.volumes[std::size_t(volume_idx)]->is_cut_connector());
}

std::optional<std::string> model_file_load_error(const std::string& path, const StepDeflection& step)
{
    try {
        Model model;
        if (boost::iends_with(path, ".stp") || boost::iends_with(path, ".step")) {
            model = Model::read_from_step(
                path, LoadStrategy::LoadModel, nullptr, nullptr,
                [&step](Slic3r::Step&, double& linear, double& angle, bool& split) -> int {
                    linear = step.linear;
                    angle  = step.angle;
                    split  = step.split_compound;
                    return 1;
                },
                step.linear, step.angle, step.split_compound);
        } else {
            model = Model::read_from_file(path, nullptr, nullptr, LoadStrategy::LoadModel);
        }
        model.add_default_instances(); // as the list's loader does before it takes the mesh
        if (model.objects.empty() || model.mesh().empty())
            return "the app could not read a mesh from " + path + ": the file has none, so nothing was added";
    } catch (const std::exception& e) {
        return "the app could not read " + path + " (" + e.what() + "), so nothing was added";
    }
    return std::nullopt;
}

BoundingBoxf3 volume_world_box(const ModelObject& object, std::size_t volume_idx, std::size_t instance_idx)
{
    const ModelVolume& volume = *object.volumes[volume_idx];
    return volume.mesh().transformed_bounding_box(instance_matrix(object, instance_idx) * volume.get_matrix());
}

nlohmann::json volume_rows_json(const ModelObject& object, bool with_paint_coverage)
{
    nlohmann::json rows = nlohmann::json::array();
    for (const VolumeFilament& v : describe_volume_filaments(object)) {
        const std::size_t   volume_idx = std::size_t(v.volume_id);
        const BoundingBoxf3 box        = volume_world_box(object, volume_idx);
        const Vec3d         centre     = box.center();
        nlohmann::json row = {{"volume_id", v.volume_id},
                              {"name", v.name},
                              {"type", v.type},
                              {"own_filament", v.own_filament > 0 ? nlohmann::json(v.own_filament) : nlohmann::json(nullptr)},
                              {"effective_filament", v.effective_filament},
                              {"bounding_box", bbox_json(box)},
                              {"position", {{"x", centre.x()}, {"y", centre.y()}, {"z", centre.z()}}}};
        row.update(texture_volume_fields(object, volume_idx));
        if (object.volumes[volume_idx]->is_painted_modifier()) {
            row.update(painted_modifier_row_fields(object, volume_idx));
            // The selector it reads is what makes coverage not-cheap: only where a caller reports it.
            if (with_paint_coverage)
                row.update(painted_modifier_coverage_json(*object.volumes[volume_idx]));
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

nlohmann::json volume_row_json(const ModelObject& object, std::size_t volume_idx)
{
    return volume_rows_json(object).at(volume_idx);
}

// ---- Cut objects ----

std::vector<int> cut_siblings(const Model& model, int object_id)
{
    std::vector<int> siblings;
    if (object_id < 0 || std::size_t(object_id) >= model.objects.size() || !model.objects[std::size_t(object_id)]->is_cut())
        return siblings;
    // CutObjectBase::is_equal is not const: compare through a copy, as ObjectList does with its own.
    CutObjectBase cut = model.objects[std::size_t(object_id)]->cut_id;
    for (std::size_t i = 0; i < model.objects.size(); ++i)
        if (cut.is_equal(model.objects[i]->cut_id))
            siblings.push_back(int(i));
    return siblings;
}

std::string cut_refusal(int object_id, const std::vector<int>& siblings, const std::string& what)
{
    return object_text(object_id) + " is part of a cut, with objects " + listed_ids(siblings) + ", which the app keeps together: " +
           what + ". invalidate_cut_info {\"object_id\": " + std::to_string(object_id) +
           "} ends that for every piece of the cut, as the object list's Invalidate cut info does; then call this again";
}

// ---- split_object ----

namespace {

// The object's model parts, in volume order.
std::vector<const ModelVolume*> model_parts(const ModelObject& object)
{
    std::vector<const ModelVolume*> parts;
    for (const ModelVolume* volume : object.volumes)
        if (volume->is_model_part())
            parts.push_back(volume);
    return parts;
}

} // namespace

bool splits_to_several_objects(const ModelObject& object)
{
    // ModelObject::split counts model parts only (upstream 77dbd7dbdc): one part splits into its
    // shells whatever else the object holds; a multi-part object into one object per part with a
    // mesh of at least 3 facets.
    const std::vector<const ModelVolume*> parts = model_parts(object);
    if (parts.size() == 1)
        return parts.front()->is_splittable();
    const auto with_mesh = std::count_if(parts.begin(), parts.end(), [](const ModelVolume* v) { return v->mesh().facets_count() >= 3; });
    return with_mesh > 1;
}

std::vector<std::vector<int>> split_volume_destinations(const ModelObject& object)
{
    std::vector<std::vector<int>> destinations(object.volumes.size());
    // A copy of the object's model, as Plater::priv::split_object makes one: its objects and volumes
    // keep their ids, split() adds the pieces to it, and a copy takes no crash backup. Paint is not
    // remapped: where a volume goes does not read it.
    const Model* model = object.get_model();
    if (model == nullptr)
        return destinations;
    const auto it = std::find(model->objects.begin(), model->objects.end(), &object);
    if (it == model->objects.end())
        return destinations;
    Model           scratch = *model;
    ModelObjectPtrs pieces;
    scratch.objects[std::size_t(it - model->objects.begin())]->split(&pieces, false);
    for (std::size_t piece = 0; piece < pieces.size(); ++piece)
        for (const ModelVolume* volume : pieces[piece]->volumes) {
            if (volume->is_model_part())
                continue;
            for (std::size_t i = 0; i < object.volumes.size(); ++i)
                if (object.volumes[i]->id() == volume->id()) {
                    destinations[i].push_back(int(piece));
                    break;
                }
        }
    return destinations;
}

std::vector<int> painted_modifiers_dropped_by_split(const std::vector<std::vector<int>>& destinations, const ModelObject& object)
{
    std::vector<int> dropped;
    for (std::size_t i = 0; i < object.volumes.size() && i < destinations.size(); ++i)
        if (object.volumes[i]->is_painted_modifier() && destinations[i].empty())
            dropped.push_back(int(i));
    return dropped;
}

std::optional<int> split_volume_of(const ModelObject& object, std::optional<int> volume_id)
{
    if (volume_id)
        return volume_id;
    if (object.volumes.size() == 1)
        return 0;
    return std::nullopt;
}

std::optional<std::string> split_refusal(int object_id, const ModelObject& object, SplitTarget target,
                                         std::optional<int> volume_id, bool keep_height_given, const std::vector<int>& cut_siblings)
{
    if (target == SplitTarget::objects) {
        if (volume_id)
            return std::string("A split to objects splits the whole object: omit volume_id (to split one part into parts, "
                               "pass to: \"parts\" with its volume_id)");
        if (splits_to_several_objects(object))
            return std::nullopt;
        const std::size_t parts = model_part_count(object);
        if (parts == 1)
            return object_text(object_id) + " is one part with one shell, so a split leaves one object: there is nothing to split";
        if (parts == 0)
            return object_text(object_id) + " has no solid part, and a split to objects makes one object per solid part: add a part first "
                                            "(add_volume)";
        return object_text(object_id) + " has one solid part with a mesh, and a split to objects makes one object per solid part that has "
                                       "one: split that part into parts first (to: \"parts\" with its volume_id), then split the object";
    }
    if (keep_height_given)
        return std::string("keep_height answers the question a split to objects asks about floating pieces; a split to parts "
                           "keeps every piece where it is: leave keep_height out");
    if (!cut_siblings.empty())
        return cut_refusal(object_id, cut_siblings, "its volumes are not split to parts on their own");
    const std::optional<int> volume = split_volume_of(object, volume_id);
    if (!volume)
        return object_text(object_id) + " has " + std::to_string(object.volumes.size()) +
               " volumes: name the one to split with volume_id (get_object_components lists each part's shells)";
    if (const auto error = volume_id_error(object_id, object, *volume))
        return error;
    if (const auto painted = painted_modifier_refusal(object_id, object, *volume, "it is not split on its own"))
        return painted;
    if (!object.volumes[std::size_t(*volume)]->is_splittable())
        return volume_text(object_id, *volume) + " is one shell: there is nothing to split";
    return std::nullopt;
}

// ---- set_volume_type ----

std::optional<std::string> volume_type_change_refusal(int object_id, const ModelObject& object, int volume_id, ModelVolumeType to,
                                                      const std::vector<int>& cut_siblings)
{
    if (const auto error = volume_id_error(object_id, object, volume_id))
        return error;
    if (!cut_siblings.empty())
        return cut_refusal(object_id, cut_siblings, "its volumes keep their types");
    if (const auto painted = painted_modifier_refusal(object_id, object, volume_id, "its type cannot be changed"))
        return painted;
    const ModelVolume& volume = *object.volumes[std::size_t(volume_id)];
    if (to != ModelVolumeType::MODEL_PART && volume.is_model_part() && model_part_count(object) == 1)
        return volume_text(object_id, volume_id) + " is the object's last solid part, whose type cannot be changed (the object "
                                                   "list refuses it too): add a part first (add_volume), or change another volume";
    if (is_support_volume_type(to) && (volume.is_text() || volume.is_svg()))
        return volume_text(object_id, volume_id) + " is a " + (volume.is_text() ? "text" : "SVG") +
               " volume, which cannot become a support blocker or enforcer: add one with add_volume instead";
    return std::nullopt;
}

// ---- delete_object with volume_id ----

std::optional<std::string> volume_delete_refusal(int object_id, const ModelObject& object, int volume_id,
                                                 const std::vector<int>& cut_siblings)
{
    if (const auto error = volume_id_error(object_id, object, volume_id))
        return error;
    const ModelVolume& volume = *object.volumes[std::size_t(volume_id)];
    if (volume.is_model_part() && model_part_count(object) == 1)
        return volume_text(object_id, volume_id) + " is the object's last solid part, which is not deleted on its own (the object "
                                                   "list refuses it too): delete_object without volume_id deletes the whole object";
    if (!cut_siblings.empty() && (volume.is_model_part() || volume.is_negative_volume()))
        return cut_refusal(object_id, cut_siblings, "its solid parts, negative volumes and connectors are not deleted on their own");
    return std::nullopt;
}

std::vector<std::string> settings_moving_to_object(const ModelObject& object, int volume_id)
{
    if (object.volumes.size() != 2 || volume_id < 0 || volume_id > 1)
        return {};
    return object.volumes[volume_id == 0 ? 1 : 0]->config.keys();
}

// ---- Transforms of one volume ----

std::optional<std::string> volume_transform_refusal(int object_id, const ModelObject& object, int volume_id,
                                                    const std::vector<int>& cut_siblings)
{
    if (const auto error = volume_id_error(object_id, object, volume_id))
        return error;
    if (object.volumes.size() == 1)
        return object_text(object_id) + " has one volume, which moves with the object: transform the whole object (omit volume_id)";
    if (const auto painted = painted_modifier_refusal(object_id, object, volume_id, "it is not moved, rotated, scaled or mirrored on its own"))
        return painted;
    const ModelVolume& volume = *object.volumes[std::size_t(volume_id)];
    if (!cut_siblings.empty() && (volume.is_model_part() || volume.is_cut_connector()))
        return cut_refusal(object_id, cut_siblings, "its solid parts and connectors are not moved, rotated, scaled or mirrored on their own");
    return std::nullopt;
}

void transform_volume_in_plate_frame(ModelObject& object, std::size_t volume_idx, const Transform3d& world_transform)
{
    // Selection::transform_volume_relative, world coordinates: the plate-frame transform brought into
    // the object's frame through instance 0, about the volume's own centre, on the volume's matrix.
    const Transform3d instance = instance_matrix(object, 0);
    const Vec3d       pivot    = volume_world_box(object, volume_idx).center();
    const Transform3d about    = Geometry::translation_transform(pivot) * world_transform * Geometry::translation_transform(-pivot);
    ModelVolume&      volume   = *object.volumes[volume_idx];
    volume.set_transformation(Geometry::Transformation(instance.inverse() * about * instance * volume.get_matrix()));
    object.invalidate_bounding_box();
}

void translate_volume_in_plate_frame(ModelObject& object, std::size_t volume_idx, const Vec3d& displacement)
{
    transform_volume_in_plate_frame(object, volume_idx, Geometry::translation_transform(displacement));
    // Selection::ensure_not_below_bed: a move never takes every solid part below the bed.
    if (object.volumes[volume_idx]->is_model_part()) {
        const double lift = SINKING_MIN_Z_THRESHOLD - instance_top_z(object);
        if (lift > 0.)
            transform_volume_in_plate_frame(object, volume_idx, Geometry::translation_transform(Vec3d(0., 0., lift)));
    }
}

std::vector<double> instances_lowest_z(const ModelObject& object)
{
    std::vector<double> lowest;
    for (std::size_t i = 0; i < object.instances.size(); ++i)
        lowest.push_back(instance_min_z(object, i));
    return lowest;
}

std::vector<double> drop_after_volume_change(ModelObject& object, const std::vector<double>& lowest_before, VolumeChange change)
{
    std::vector<double> dropped(object.instances.size(), 0.);
    for (std::size_t i = 0; i < object.instances.size(); ++i) {
        ModelInstance& instance = *object.instances[i];
        const double   after    = instance_min_z(object, i);
        if (!object.auto_drop || after == std::numeric_limits<double>::max())
            continue;
        // GLCanvas3D::do_move drops a floating instance and leaves a sinking one; do_rotate and do_scale
        // also leave one that was sinking before, unless the change lifted it clear of the bed.
        const bool drop = change == VolumeChange::move ? after > SINKING_Z_THRESHOLD && after != 0.
                                                       : i < lowest_before.size() && should_drop_to_bed(lowest_before[i], after);
        if (!drop)
            continue;
        instance.set_offset(instance.get_offset() - Vec3d(0., 0., after));
        dropped[i] = after;
    }
    object.invalidate_bounding_box();
    return dropped;
}

// ---- drop_to_bed ----

bool can_drop_to_bed(double lowest_z)
{
    return std::abs(lowest_z) > -SINKING_Z_THRESHOLD;
}

double instances_drop_min_z(const ModelObject& object, const std::vector<std::size_t>& instances)
{
    double lowest = std::numeric_limits<double>::max();
    for (std::size_t instance : instances)
        lowest = std::min(lowest, instance_min_z(object, instance));
    return lowest == std::numeric_limits<double>::max() ? 0. : lowest;
}

double volume_drop_min_z(const ModelObject& object, std::size_t volume_idx)
{
    return volume_world_box(object, volume_idx).min.z();
}

std::optional<std::string> drop_refusal(int object_id, const ModelObject& object, std::optional<int> volume_id,
                                        std::optional<int> instance_id, const std::vector<int>& cut_siblings)
{
    if (volume_id && instance_id)
        return std::string("give instance_id or volume_id, not both: a volume drops on instance 0, within the object");
    if (volume_id)
        return volume_transform_refusal(object_id, object, *volume_id, cut_siblings);
    if (instance_id)
        return instance_id_error(object_id, object, *instance_id);
    return std::nullopt;
}

std::vector<double> drop_instances_to_bed(ModelObject& object, const std::vector<std::size_t>& instances, double min_z)
{
    std::vector<double> before;
    for (const auto& instance : object.instances)
        before.push_back(instance->get_offset().z());
    for (std::size_t i : instances)
        object.instances[i]->set_offset(object.instances[i]->get_offset() - Vec3d(0., 0., min_z));
    object.invalidate_bounding_box();
    drop_after_volume_change(object, {}, VolumeChange::move);
    std::vector<double> changes;
    for (std::size_t i = 0; i < object.instances.size(); ++i)
        changes.push_back(object.instances[i]->get_offset().z() - before[i]);
    return changes;
}

// ---- Settings on objects and parts ----

std::optional<std::string> setting_key_refusal(const std::string& key, SettingsHolder holder)
{
    if (key == "extruder") {
        if (holder == SettingsHolder::object)
            return std::nullopt;
        return std::string("extruder: a part's filament is set with set_object_filament and volume_id");
    }
    // A region setting the app offers only on a height range (TabPrintLayer's Special mode group), which
    // ConfigManipulation completes with its wall, shell and infill values there alone.
    if (key.rfind("range_spiral_", 0) == 0)
        return key + " is set on a height range only, as the object list offers it: set_object_layer_range sets it "
                     "(with the wall, shell and infill values a spiral range needs)";
    if (region_setting_keys().count(key) > 0)
        return std::nullopt;
    if (object_setting_keys().count(key) > 0) {
        if (holder == SettingsHolder::object)
            return std::nullopt;
        return key + " is set per object, not per part: omit volume_id to set it on the object";
    }
    return key + " is not a per-object setting: it is a printer, filament or whole-print setting, never read per " +
           (holder == SettingsHolder::object ? "object" : "part") + "; apply_config sets it for the whole print";
}

std::optional<std::string> volume_settings_refusal(int object_id, int volume_id, const ModelVolume& volume)
{
    if (volume.is_model_part() || volume.is_region_modifier())
        return std::nullopt;
    const std::string type = volume_type_name(volume.type());
    return volume_text(object_id, volume_id) + " is a " + type +
           ": the slicer reads settings from parts and modifiers only, so a " + type +
           "'s would never be used. Set them on the object (omit volume_id), or make it a modifier (set_volume_type)";
}

// ---- assemble_objects and merge_parts ----

std::optional<std::string> assemble_refusal(const Model& model, const std::vector<int>& object_ids)
{
    std::set<int> seen;
    for (std::size_t i = 0; i < object_ids.size(); ++i) {
        const int id = object_ids[i];
        if (id < 0 || std::size_t(id) >= model.objects.size())
            return "object_ids[" + std::to_string(i) + "] is " + std::to_string(id) + ", which is not an object: there are " +
                   std::to_string(model.objects.size()) + " (0 to " + std::to_string(int(model.objects.size()) - 1) + ")";
        if (!seen.insert(id).second)
            return object_text(id) + " is listed twice in object_ids: list each object once";
    }
    if (seen.size() < 2)
        return std::string("assemble_objects takes two or more objects: object_ids has ") + std::to_string(seen.size());
    for (const int id : object_ids)
        if (const std::vector<int> siblings = cut_siblings(model, id); !siblings.empty())
            return cut_refusal(id, siblings, "the object list does not assemble a piece of a cut into another object");
    return std::nullopt;
}

std::optional<std::string> merge_parts_refusal(int object_id, const ModelObject& object)
{
    if (object.volumes.size() > 1 || (object.volumes.size() == 1 && object.volumes.front()->is_splittable()))
        return std::nullopt;
    return object_text(object_id) + " is one part with one shell: there is nothing to merge";
}

// ---- rename_object ----

std::optional<std::string> name_refusal(const std::string& name)
{
    if (name.empty())
        return std::string("new_name is empty: give the name to set");
    if (Plater::has_illegal_filename_characters(name))
        return std::string("Invalid name, the following characters are not allowed: <>:/\\|?*\"");
    return std::nullopt;
}

// ---- add_volume's primitive size ----

namespace {

std::vector<std::string> primitive_size_field_names(const std::string& shape)
{
    if (shape == "cube")
        return {"x", "y", "z"};
    if (shape == "cylinder" || shape == "cone" || shape == "disc")
        return {"diameter", "height"};
    if (shape == "sphere")
        return {"diameter"};
    if (shape == "torus")
        return {"inner_diameter", "tube_diameter"};
    return {};
}

std::string joined_names(const std::vector<std::string>& names)
{
    std::string text;
    for (const std::string& name : names)
        text += (text.empty() ? "" : ", ") + name;
    return text;
}

constexpr double max_primitive_size_mm = 1000.;

} // namespace

PrimitiveSize primitive_size_values(const std::string& shape, const nlohmann::json& size)
{
    PrimitiveSize           result;
    const auto              names = primitive_size_field_names(shape);
    const std::string       takes = "a " + shape + "'s size takes " + joined_names(names);
    if (names.empty()) {
        result.refusal = "size is for a primitive shape: cube, cylinder, sphere, cone, disc or torus";
        return result;
    }
    if (!size.is_object()) {
        result.refusal = "size must be an object; " + takes;
        return result;
    }
    for (const auto& [key, value] : size.items())
        if (std::find(names.begin(), names.end(), key) == names.end()) {
            result.refusal = "size has no field \"" + key + "\" for a " + shape + "; " + takes;
            return result;
        }
    for (const std::string& name : names) {
        if (!size.contains(name)) {
            result.refusal = "size is missing " + name + "; " + takes + ", all required";
            result.values.clear();
            return result;
        }
        const nlohmann::json& value = size.at(name);
        const double          mm    = value.is_number() ? value.get<double>() : 0.;
        if (!value.is_number() || !std::isfinite(mm) || mm <= 0. || mm > max_primitive_size_mm) {
            result.refusal = "size." + name + " must be a number above 0 and at most " + std::to_string(int(max_primitive_size_mm)) + " mm";
            result.values.clear();
            return result;
        }
        result.values.push_back(mm);
    }
    return result;
}

}}} // namespace Slic3r::GUI::OrcaMCP
