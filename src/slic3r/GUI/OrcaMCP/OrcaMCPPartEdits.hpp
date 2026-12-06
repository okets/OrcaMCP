// src/slic3r/GUI/OrcaMCP/OrcaMCPPartEdits.hpp
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/Point.hpp"

// The decisions of the part and mesh-edit tools (split_object, add_volume, set_volume_type, the
// volume_id forms of the transform, delete, rename and settings tools, assemble_objects, merge_parts,
// invalidate_cut_info), apart from the app, so they are tested without it
// (tests/slic3rutils/test_part_edits.cpp). Each refusal is what the object list's own action refuses,
// or would ask about, said before anything changes, with what to send instead. The tools themselves
// (OrcaMCPPartTools.cpp, and the extended tools in OrcaMCPServer.cpp) run the object list's actions.

namespace Slic3r {
class Model;
class ModelObject;
class ModelVolume;
enum class ModelVolumeType : int;
namespace GUI { namespace OrcaMCP {

// ---- Reading a call ----

// Why an edit must wait, or nothing: while an arrange, orient or bed fill runs (`ui_job_running`) the job finalizes
// through the objects it started on, and an edit that deletes one leaves it a freed instance.
std::optional<std::string> edit_job_refusal(bool ui_job_running, const std::string& tool);

// The volume_id a call gives: nothing when it leaves volume_id out (the whole object), else a whole number
// 0 or more, read as every integer argument is (parse_integer_param). Given as anything else -- null,
// text, a fraction, a negative number -- `error` says so: it is never read as the whole object.
std::optional<int> read_volume_id(const nlohmann::json& params, std::string& error);

// A true-or-false argument `key`: nothing when left out; given null or as anything but a boolean,
// `error` says so, rather than reading it as left out.
std::optional<bool> read_flag(const nlohmann::json& params, const std::string& key, std::string& error);

// Why move_object's center_on_plate cannot come with a position: it puts the box's centre on its plate's centre in X
// and Y, as the move gizmo's Center button does, and keeps Z, so x, y, z and relative would ask for another move.
// Nothing when none of them is given.
std::optional<std::string> center_on_plate_refusal(const nlohmann::json& params);

// A text argument `key`: nothing when left out; given null or as anything but text, `error` says so.
std::optional<std::string> read_text(const nlohmann::json& params, const std::string& key, std::string& error);

// How refusals name an object and a volume: "Object 2", "Volume 1 of object 2".
std::string object_text(int object_id);
std::string volume_text(int object_id, int volume_id);

// ---- Volumes ----

// The type names the part tools take, as get_object_info reports them: "part", "negative_volume",
// "modifier", "support_blocker", "support_enforcer".
const std::vector<std::string>& volume_type_names();
std::optional<ModelVolumeType> volume_type_from_name(const std::string& name);

// add_volume's `type` values: the types above plus "painted_modifier" last (the object list's Add Painted
// Modifier, which is not a Change Type target, so set_volume_type keeps refusing it).
const std::vector<std::string>& add_volume_type_names();

// What is wrong with `volume_id` for object `object_id`, or nothing: it must be one of its volumes, as
// get_object_info lists them.
std::optional<std::string> volume_id_error(int object_id, const ModelObject& object, int volume_id);

// How many of the object's volumes are model parts (solid parts, cut connectors included).
std::size_t model_part_count(const ModelObject& object);

// Whether the object list shows volume `volume_idx` in a row of its own: only a multi-volume object's
// volumes have rows, and a cut object's connectors none (ObjectList::add_volumes_to_object_in_list).
bool volume_listed_in_object_list(const ModelObject& object, int volume_idx);

// Why add_volume cannot load `path` as a volume, or nothing: the object list's Load... reads it only after
// recording its undo step, so a file it cannot read left an undo step that changed nothing. Read here as
// the list reads it (ObjectList::load_modifier): a STEP file tessellated with `step`.
struct StepDeflection
{
    double linear         = 0.003;
    double angle          = 0.5;
    bool   split_compound = false;
};
std::optional<std::string> model_file_load_error(const std::string& path, const StepDeflection& step);

// The world box of volume `volume_idx` on instance `instance_idx`, in plate millimetres.
BoundingBoxf3 volume_world_box(const ModelObject& object, std::size_t volume_idx, std::size_t instance_idx = 0);

// One volume as the part tools report it: {volume_id, name, type, own_filament (null: the object's),
// effective_filament, bounding_box {min, max} and position (its centre), in plate mm on instance 0}.
// A painted modifier's row adds painted_modifier_row_fields' keys. Cheap: never builds a selector.
nlohmann::json volume_row_json(const ModelObject& object, std::size_t volume_idx);
// Every volume of the object, in order. With with_paint_coverage, a painted modifier's row also carries
// painted_modifier_coverage_json's keys (painted_facets, coverage_percent), which build a selector over
// the mesh -- asked for only where a response reports coverage.
nlohmann::json volume_rows_json(const ModelObject& object, bool with_paint_coverage = false);

// ---- Cut objects ----

// The objects cut from the same object as `object_id` (those sharing its cut id), itself included,
// ascending; empty for an object that is not part of a cut. The object list keeps them together: a
// cut object's solid parts and connectors cannot be moved, deleted or assembled until
// invalidate_cut_info breaks that correspondence.
std::vector<int> cut_siblings(const Model& model, int object_id);

// "Object 3 is part of a cut (with objects 3 and 4): <what> ... call invalidate_cut_info ...".
std::string cut_refusal(int object_id, const std::vector<int>& siblings, const std::string& what);

// ---- split_object ----

enum class SplitTarget { objects, parts };

// Whether a split to objects makes more than one object: one per model part with a mesh of a
// multi-part object, one per shell of a one-part object -- whatever else the object holds, since
// only model parts count (ModelObject::split).
bool splits_to_several_objects(const ModelObject& object);

// Where a split to objects puts each volume that is not a model part: for each volume index of
// `object`, the pieces (0-based, in the order ModelObject::split makes them, which is the order the
// app adds them) that get a copy; empty for a model part and for a volume no piece gets. Worked out
// by running upstream's split on a copy in a scratch model, whose pieces' copies keep the source
// volume's id, so volumes alike in name and type are never confused.
std::vector<std::vector<int>> split_volume_destinations(const ModelObject& object);

// The painted modifiers a split to objects would leave on no piece: ModelObject::split gives a
// painted modifier only to the pieces of its host part whose mesh holds some of its paint, and
// copies it nowhere when none does. Every other non-part volume goes to a piece -- each one its box
// overlaps, or the first when it overlaps none -- so only painted modifiers can be dropped.
std::vector<int> painted_modifiers_dropped_by_split(const std::vector<std::vector<int>>& destinations, const ModelObject& object);

// The volume a split to parts splits: `volume_id`, or the only volume of a one-volume object.
// Nothing when a multi-volume object names none.
std::optional<int> split_volume_of(const ModelObject& object, std::optional<int> volume_id);

// Why split_object must not split object `object_id` so, or nothing. A cut object's volumes are not
// split to parts (`cut_siblings`: its cut's pieces): the object list reads a cut object's rows as volume
// indices there, which its hidden connectors make another volume's.
std::optional<std::string> split_refusal(int object_id, const ModelObject& object, SplitTarget target,
                                         std::optional<int> volume_id, bool keep_height_given, const std::vector<int>& cut_siblings);

// ---- set_volume_type ----

// Why volume `volume_id` cannot become `to`, or nothing (the same type is a change of nothing, not a
// refusal): the object's last solid part stays a part, and a text or SVG volume never becomes a
// support blocker or enforcer (ObjectList::set_volume_type). A cut object's volumes keep their types
// until invalidate_cut_info (`cut_siblings`), as its parts are not moved or deleted on their own.
std::optional<std::string> volume_type_change_refusal(int object_id, const ModelObject& object, int volume_id, ModelVolumeType to,
                                                      const std::vector<int>& cut_siblings);

// ---- delete_object with volume_id ----

// Why volume `volume_id` cannot be deleted, or nothing: the last solid part (delete the object), and a
// cut object's solid part or connector (ObjectList::del_subobject_from_object).
std::optional<std::string> volume_delete_refusal(int object_id, const ModelObject& object, int volume_id,
                                                 const std::vector<int>& cut_siblings);

// The settings that move from the remaining volume to the object when deleting `volume_id` leaves one
// volume (ObjectList::del_subobject_from_object applies its config to the object's).
std::vector<std::string> settings_moving_to_object(const ModelObject& object, int volume_id);

// ---- Transforms of one volume ----

// Why volume `volume_id` cannot be moved, rotated, scaled or mirrored, or nothing: a one-volume object
// has no part rows to transform (transform the object), and a cut object's solid parts and connectors
// cannot be manipulated (ObjectList::part_selection_changed).
std::optional<std::string> volume_transform_refusal(int object_id, const ModelObject& object, int volume_id,
                                                    const std::vector<int>& cut_siblings);

// `world_transform` -- a rotation, scale or mirror in plate axes -- applied to volume `volume_idx`
// about the centre of its world box on instance 0: the object-list selection's own formula for one
// volume in world coordinates (Selection::transform_volume_relative). The volume is shared by every
// instance, so each copy of the object shows the change in its own frame, as in the GUI.
void transform_volume_in_plate_frame(ModelObject& object, std::size_t volume_idx, const Transform3d& world_transform);

// `displacement` (plate mm, on instance 0) applied to volume `volume_idx` (Selection::translate).
void translate_volume_in_plate_frame(ModelObject& object, std::size_t volume_idx, const Vec3d& displacement);

// Each instance's lowest point, from its model parts, as the GUI's drop reads it.
std::vector<double> instances_lowest_z(const ModelObject& object);

// Which drop the GUI does after a volume changed: GLCanvas3D::do_move after a move (a floating
// instance comes down, a sinking one stays), do_rotate / do_scale after a rotation, scale or mirror
// (should_drop_to_bed, with the lowest point before).
enum class VolumeChange { move, reshape };

// The GUI's drop after a volume changed, for every instance of an object with auto_drop (an object's
// setting, shared by its instances); how far each instance went down (0 for one that stayed).
std::vector<double> drop_after_volume_change(ModelObject& object, const std::vector<double>& lowest_before, VolumeChange change);

// ---- drop_to_bed ----

// Selection::can_drop: a lowest point off the bed by more than 0.001 mm (SINKING_Z_THRESHOLD), above or below.
bool can_drop_to_bed(double lowest_z);

// Selection::get_drop_min_z for `instances`: their lowest point, from the model parts (instance_min_z); 0 when
// none has a part.
double instances_drop_min_z(const ModelObject& object, const std::vector<std::size_t>& instances);

// The same for volume `volume_idx` on instance 0: its own lowest point, a modifier's too.
double volume_drop_min_z(const ModelObject& object, std::size_t volume_idx);

// Why drop_to_bed cannot drop what it is asked, or nothing: volume_id with instance_id (a volume drops on
// instance 0, as the volume transforms move it), then volume_transform_refusal for volume_id, then
// instance_id_error for instance_id.
std::optional<std::string> drop_refusal(int object_id, const ModelObject& object, std::optional<int> volume_id,
                                        std::optional<int> instance_id, const std::vector<int>& cut_siblings);

// Selection::drop then GLCanvas3D::do_move: `instances` moved by -min_z along Z, then every instance of the
// object left floating dropped, unless its auto drop is off (drop_after_volume_change). Each instance's Z change.
std::vector<double> drop_instances_to_bed(ModelObject& object, const std::vector<std::size_t>& instances, double min_z);

// ---- Settings on objects and parts ----

enum class SettingsHolder { object, part };

// Why `key` cannot be set on an object (its settings tab: object and region settings, and its
// filament, extruder) or a part (region settings only), or nothing. Any other key is stored but never
// read per object or part, so it is refused, with where it belongs.
std::optional<std::string> setting_key_refusal(const std::string& key, SettingsHolder holder);

// Why volume `volume_id` takes no settings, or nothing: the slicer reads settings from parts and
// modifiers only (PrintApply), so a negative volume's, a blocker's or an enforcer's would be inert.
std::optional<std::string> volume_settings_refusal(int object_id, int volume_id, const ModelVolume& volume);

// A painted modifier shares its host part's mesh and placement (upstream's PAINTED_MODIFIER): `what` cannot be done to
// it on its own. The refusal names the host's volume_id. nullopt for any other volume; `volume_id` must be valid.
std::optional<std::string> painted_modifier_refusal(int object_id, const ModelObject& object, int volume_id, const std::string& what);

// That refusal's words, apart from the Model: `host_volume_id` is the host part's volume_id, -1 when it is not
// found. replace_volume_with_file's planner (OrcaMCPSourceFiles.cpp), which reads no Model, says the same.
std::string painted_modifier_words(int object_id, int volume_id, int host_volume_id, const std::string& what);

// The painted modifiers painted on volume `volume_id` (their host), by volume_id: deleting the part deletes
// them with it, as the object list does.
std::vector<int> painted_modifiers_on(const ModelObject& object, int volume_id);

// ---- assemble_objects and merge_parts ----

// Why the objects cannot be assembled into one, or nothing: two or more distinct objects, none of them
// part of a cut (ObjectList::can_merge_to_multipart_object).
std::optional<std::string> assemble_refusal(const Model& model, const std::vector<int>& object_ids);

// Why object `object_id`'s parts cannot be merged into one, or nothing: it needs more than one volume,
// or one volume of several shells (ObjectList::can_mesh_boolean).
std::optional<std::string> merge_parts_refusal(int object_id, const ModelObject& object);

// ---- rename_object ----

// Why `name` cannot be an object's or a part's name, or nothing: empty, or with a character the object
// list refuses (Plater::has_illegal_filename_characters).
std::optional<std::string> name_refusal(const std::string& name);

// ---- add_volume's primitive size ----

// A primitive's size in the order of the object list's size dialog (ObjectList's primitive_size_fields), or why
// `size` cannot be one: `refusal` names the fields the shape takes.
struct PrimitiveSize
{
    std::vector<double> values;
    std::string         refusal; // empty when values holds the size
};

// `shape` is the tool's name for it (cube, cylinder, sphere, cone, disc, torus). Fields: cube x, y, z; cylinder, cone
// and disc diameter, height; sphere diameter; torus inner_diameter, tube_diameter. Every field of the shape is
// required, a number above 0 and at most 1000 mm; a field of another shape is refused.
PrimitiveSize primitive_size_values(const std::string& shape, const nlohmann::json& size);

}} // namespace GUI::OrcaMCP
} // namespace Slic3r
