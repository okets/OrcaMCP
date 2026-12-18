#include "MeshBooleanOps.hpp"

#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/ObjectDataViewModel.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "libslic3r/MeshBoolean.hpp"
#include "libslic3r/Model.hpp"

#include <algorithm>
#include <utility>

namespace Slic3r {
namespace GUI {

namespace {

int volume_index(const ModelObject &mo, const ObjectID &id)
{
    for (size_t i = 0; i < mo.volumes.size(); ++i)
        if (mo.volumes[i]->id() == id)
            return int(i);
    return -1;
}

int object_index(const Model &model, const ObjectID &id)
{
    for (size_t i = 0; i < model.objects.size(); ++i)
        if (model.objects[i]->id() == id)
            return int(i);
    return -1;
}

MeshBooleanInput::Volume volume_input(const ModelVolume &mv, bool keep_painting)
{
    return MeshBooleanInput::Volume{mv.id(), mv.mesh_ptr(), mv.get_matrix(), keep_painting ? mv.save_painting() : std::nullopt};
}

bool volume_unchanged(const ModelVolume &mv, const MeshBooleanInput::Volume &input)
{
    return mv.id() == input.id && mv.mesh_ptr() == input.mesh && mv.get_matrix().matrix() == input.volume_matrix.matrix();
}

bool object_unchanged(const Model &model, const MeshBooleanInput::Object &input)
{
    const int idx = object_index(model, input.id);
    if (idx < 0)
        return false;
    const ModelObject *mo = model.objects[idx];
    if (mo->instances.size() != input.instance_ids.size() || mo->volumes.size() != input.volumes.size())
        return false;
    for (size_t i = 0; i < mo->instances.size(); ++i)
        if (mo->instances[i]->id() != input.instance_ids[i] || mo->instances[i]->get_matrix().matrix() != input.instance_matrices[i].matrix())
            return false;
    for (size_t i = 0; i < mo->volumes.size(); ++i)
        if (!volume_unchanged(*mo->volumes[i], input.volumes[i].input))
            return false;
    return true;
}

MeshBooleanApplied apply_part_result(Model &model, const MeshBooleanInput &job, const MeshBooleanPlan &plan)
{
    const int    obj_idx = object_index(model, job.object_id);
    ModelObject *mo      = model.objects[obj_idx];

    // One undo step for the whole operation; the deletes below take none of their own.
    Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Mesh Boolean");
    const std::string    suffix      = mesh_boolean_operation_suffix(job.operation);
    const bool           was_sinking = mo->min_z() < SINKING_Z_THRESHOLD;

    // Puts the result where `like` is, in its frame, with its name, type and settings, and carries over the paintings.
    MeshBooleanApplied applied;
    applied.object     = mo;
    const auto replace = [&](TriangleMesh mesh, const MeshBooleanInput::Volume &like, const std::vector<const MeshBooleanInput::Volume *> &painted) {
        const int    idx     = volume_index(*mo, like.id);
        ModelVolume *old_vol = mo->volumes[idx];
        mesh.transform(job.instance_matrix.inverse(), true);
        ModelVolume *new_vol = mo->add_volume_from_object_mesh(*old_vol, std::move(mesh));
        new_vol->name        = old_vol->name + " - " + suffix;
        for (const MeshBooleanInput::Volume *input : painted) {
            if (!input->painting)
                continue;
            std::optional<TriangleSelector::SavedPainting> painting = input->painting;
            painting->transform(like.volume_matrix.inverse() * input->volume_matrix);
            new_vol->restore_painting(painting, true);
        }
        // The result takes the old volume's slot.
        std::swap(mo->volumes[idx], mo->volumes.back());
        mo->delete_volume(mo->volumes.size() - 1);
        applied.new_volumes.push_back(new_vol);
    };

    std::vector<const MeshBooleanInput::Volume *> to_delete;
    if (job.operation == MeshBooleanOperation::Difference) {
        for (size_t i = 0; i < job.a.size(); ++i)
            if (i < plan.results.size() && plan.results[i])
                replace(*plan.results[i], job.a[i], {&job.a[i]});
        if (job.delete_input)
            for (const MeshBooleanInput::Volume &input : job.b)
                to_delete.push_back(&input);
    } else {
        std::vector<const MeshBooleanInput::Volume *> all;
        for (const MeshBooleanInput::Volume &input : job.a)
            all.push_back(&input);
        replace(*plan.results.front(), job.a.front(), all);
        // Union always consumes its inputs; Intersection keeps them unless asked.
        if (job.operation == MeshBooleanOperation::Union || job.delete_input)
            to_delete.assign(all.begin() + 1, all.end());
    }

    std::vector<ItemForDelete> items;
    for (const MeshBooleanInput::Volume *input : to_delete)
        items.emplace_back(ItemType::itVolume, obj_idx, volume_index(*mo, input->id));
    std::sort(items.begin(), items.end(), [](const ItemForDelete &l, const ItemForDelete &r) { return l.sub_obj_idx < r.sub_obj_idx; });
    if (!items.empty())
        wxGetApp().obj_list()->delete_from_model_and_list(items);

    // Put the object back on the bed, unless it was sinking and still is. The result may end above the bed, or just
    // below it, since mcut nudges the tool by a few microns when the parts share a plane. ensure_on_bed() leaves an
    // object with auto-drop off where it is
    if (!was_sinking || mo->min_z() >= SINKING_Z_THRESHOLD)
        mo->ensure_on_bed();

    wxGetApp().plater()->update();
    return applied;
}

MeshBooleanApplied apply_object_result(Model &model, const MeshBooleanInput &job, const MeshBooleanPlan &plan)
{
    // One undo step for the whole operation; the deletes below take none of their own.
    Plater::TakeSnapshot snapshot(wxGetApp().plater(), "Mesh Boolean");
    const std::string    suffix = mesh_boolean_operation_suffix(job.operation);

    // A new object in the place of `like`'s first instance, with its settings. The paintings of `from` are carried over,
    // and so are their modifiers and support blockers and enforcers; negative volumes are already in the mesh. Painted
    // modifiers are left out: they belong to a part of the source object.
    MeshBooleanApplied applied;
    const auto create = [&](TriangleMesh mesh, const MeshBooleanInput::Object &like, const std::vector<const MeshBooleanInput::Object *> &from) {
        const ModelObject *src         = model.objects[object_index(model, like.id)];
        const auto         source_of   = [&model](const MeshBooleanInput::Object *input) { return model.objects[object_index(model, input->id)]; };
        const bool         was_sinking = std::any_of(from.begin(), from.end(), [&](const MeshBooleanInput::Object *input) {
            return source_of(input)->min_z() < SINKING_Z_THRESHOLD;
        });
        ModelObject       *obj         = model.add_object();
        obj->name              = src->name + " - " + suffix;
        obj->config.assign_config(src->config);
        // Auto-drop stays off if any source had it off, as when objects are merged.
        obj->auto_drop = std::all_of(from.begin(), from.end(), [&](const MeshBooleanInput::Object *input) { return source_of(input)->auto_drop; });
        ModelInstance *instance = obj->add_instance(*src->instances.front());
        if (!instance->is_assemble_initialized())
            instance->set_assemble_transformation(instance->get_transformation());
        const Transform3d to_local = instance->get_matrix().inverse();

        mesh.transform(to_local, true);
        ModelVolume *result = obj->add_volume(std::move(mesh), ModelVolumeType::MODEL_PART, false);
        result->name        = obj->name;
        for (const MeshBooleanInput::Object *input : from) {
            const ModelObject *source = source_of(input);
            for (size_t v = 0; v < input->volumes.size(); ++v) {
                const MeshBooleanInput::Object::Part &volume = input->volumes[v];
                if (volume.type == ModelVolumeType::NEGATIVE_VOLUME || volume.type == ModelVolumeType::PAINTED_MODIFIER)
                    continue;
                for (const Transform3d &instance_matrix : input->instance_matrices) {
                    const Transform3d to_result = to_local * instance_matrix * volume.input.volume_matrix;
                    if (volume.type != ModelVolumeType::MODEL_PART) {
                        ModelVolume *carried = obj->add_volume(*source->volumes[v]);
                        carried->set_transformation(Geometry::Transformation(to_result));
                    } else if (volume.input.painting) {
                        std::optional<TriangleSelector::SavedPainting> painting = volume.input.painting;
                        painting->transform(to_result);
                        result->restore_painting(painting, true);
                    }
                }
            }
        }
        obj->invalidate_bounding_box();
        // As for parts: on the bed, unless a source was sinking and the result still is.
        if (!was_sinking || obj->min_z() >= SINKING_Z_THRESHOLD)
            obj->ensure_on_bed();
        applied.new_objects.push_back(obj);
    };

    std::vector<const MeshBooleanInput::Object *> to_delete;
    if (job.operation == MeshBooleanOperation::Difference) {
        for (size_t i = 0; i < job.objects_a.size(); ++i)
            if (i < plan.results.size() && plan.results[i]) {
                create(*plan.results[i], job.objects_a[i], {&job.objects_a[i]});
                to_delete.push_back(&job.objects_a[i]);
            }
        if (job.delete_input)
            for (const MeshBooleanInput::Object &input : job.objects_b)
                to_delete.push_back(&input);
    } else {
        std::vector<const MeshBooleanInput::Object *> all;
        for (const MeshBooleanInput::Object &input : job.objects_a)
            all.push_back(&input);
        create(*plan.results.front(), job.objects_a.front(), all);
        // The result replaces the first object. Union always consumes the others; Intersection keeps them unless asked.
        if (job.operation == MeshBooleanOperation::Union || job.delete_input)
            to_delete = all;
        else
            to_delete.push_back(all.front());
    }

    // Add the new objects and tell the plates first, then delete the sources.
    ObjectList *obj_list = wxGetApp().obj_list();
    for (ModelObject *obj : applied.new_objects) {
        const int idx = object_index(model, obj->id());
        obj_list->notify_instance_updated(idx);
        obj_list->add_object_to_list(size_t(idx));
    }
    std::vector<ItemForDelete> items;
    for (const MeshBooleanInput::Object *input : to_delete)
        items.emplace_back(ItemType::itObject, object_index(model, input->id), -1);
    std::sort(items.begin(), items.end(), [](const ItemForDelete &l, const ItemForDelete &r) { return l.obj_idx < r.obj_idx; });
    if (!items.empty())
        obj_list->delete_from_model_and_list(items);

    wxGetApp().plater()->update();
    return applied;
}

} // namespace

std::string mesh_boolean_operation_suffix(MeshBooleanOperation operation)
{
    switch (operation) {
    case MeshBooleanOperation::Union: return "union";
    case MeshBooleanOperation::Difference: return "difference";
    case MeshBooleanOperation::Intersection: return "intersection";
    }
    return {};
}

std::optional<MeshBooleanInput> capture_mesh_boolean_parts(const ModelObject &object, int instance_idx, const std::vector<ObjectID> &list_a,
                                                           const std::vector<ObjectID> &list_b, MeshBooleanOperation operation,
                                                           bool delete_input, bool keep_painting)
{
    if (instance_idx < 0 || instance_idx >= int(object.instances.size()))
        return std::nullopt;
    MeshBooleanInput input;
    input.target          = MeshBooleanTarget::Part;
    input.operation       = operation;
    input.delete_input    = delete_input;
    input.object_id       = object.id();
    input.instance_id     = object.instances[instance_idx]->id();
    input.instance_matrix = object.instances[instance_idx]->get_matrix();
    for (auto [list, inputs] : {std::pair{&list_a, &input.a}, std::pair{&list_b, &input.b}})
        for (const ObjectID &id : *list) {
            const int idx = volume_index(object, id);
            if (idx < 0)
                return std::nullopt;
            inputs->push_back(volume_input(*object.volumes[idx], keep_painting));
        }
    return input;
}

std::optional<MeshBooleanInput> capture_mesh_boolean_objects(const Model &model, const std::vector<ObjectID> &list_a,
                                                             const std::vector<ObjectID> &list_b, MeshBooleanOperation operation,
                                                             bool delete_input, bool keep_painting)
{
    MeshBooleanInput input;
    input.target       = MeshBooleanTarget::Object;
    input.operation    = operation;
    input.delete_input = delete_input;
    for (auto [list, inputs] : {std::pair{&list_a, &input.objects_a}, std::pair{&list_b, &input.objects_b}})
        for (const ObjectID &id : *list) {
            const int idx = object_index(model, id);
            if (idx < 0)
                return std::nullopt;
            const ModelObject      *mo = model.objects[idx];
            MeshBooleanInput::Object object{id, {}, {}, {}};
            for (const ModelInstance *mi : mo->instances) {
                object.instance_ids.push_back(mi->id());
                object.instance_matrices.push_back(mi->get_matrix());
            }
            for (const ModelVolume *mv : mo->volumes)
                object.volumes.push_back({volume_input(*mv, keep_painting), mv->type()});
            inputs->push_back(std::move(object));
        }
    return input;
}

bool MeshBooleanPlan::has_result() const
{
    return !failed && !canceled && std::any_of(results.begin(), results.end(), [](const auto &r) { return r.has_value(); });
}

MeshBooleanPlan plan_mesh_boolean(const MeshBooleanInput &job, const std::function<bool()> &cancel_cb, const std::function<void(int)> &progress)
{
    MeshBooleanPlan plan;
    const auto      cancel = [&cancel_cb]() { return cancel_cb && cancel_cb(); };
    // Maps 0-100 onto [first, first + span] of the whole operation's progress.
    const auto progress_in = [&progress](float first, float span) {
        return [&progress, first, span](float percent) {
            if (progress)
                progress(int(first + span * percent / 100.f));
        };
    };
    const auto to_world = [](TriangleMesh mesh, const Transform3d &matrix) {
        mesh.transform(matrix, true);
        MeshBoolean::ops::normalize_input(mesh);
        return mesh;
    };
    // Part mode: the listed volumes. Object mode: each listed object's printed solid over all its instances,
    // which takes the first half of the progress.
    const size_t object_count = job.objects_a.size() + job.objects_b.size();
    size_t       objects_done = 0;
    const auto   meshes       = [&](const std::vector<MeshBooleanInput::Volume> &parts, const std::vector<MeshBooleanInput::Object> &objects) {
        std::vector<TriangleMesh> result;
        for (const MeshBooleanInput::Volume &input : parts)
            result.push_back(to_world(*input.mesh, job.instance_matrix * input.volume_matrix));
        for (const MeshBooleanInput::Object &object : objects) {
            std::vector<TriangleMesh> solids, negatives;
            for (const Transform3d &instance : object.instance_matrices)
                for (const MeshBooleanInput::Object::Part &volume : object.volumes) {
                    if (volume.type == ModelVolumeType::MODEL_PART)
                        solids.push_back(to_world(*volume.input.mesh, instance * volume.input.volume_matrix));
                    else if (volume.type == ModelVolumeType::NEGATIVE_VOLUME)
                        negatives.push_back(to_world(*volume.input.mesh, instance * volume.input.volume_matrix));
                }
            std::optional<TriangleMesh> solid =
                MeshBoolean::ops::solid(solids, negatives, cancel, progress_in(50.f * objects_done / object_count, 50.f / object_count));
            ++objects_done;
            if (!solid)
                return std::vector<TriangleMesh>();
            result.push_back(std::move(*solid));
        }
        return result;
    };
    const auto op_progress = job.target == MeshBooleanTarget::Object ? progress_in(50.f, 50.f) : progress_in(0.f, 100.f);
    const auto stopped     = [&plan, &cancel]() {
        if (cancel())
            plan.canceled = true;
        return plan.canceled;
    };

    const std::vector<TriangleMesh> a = meshes(job.a, job.objects_a);
    if (stopped())
        return plan;
    if (a.empty()) {
        plan.failed = true;
        return plan;
    }
    switch (job.operation) {
    case MeshBooleanOperation::Union:
        plan.results = {MeshBoolean::ops::union_all(a, cancel, op_progress)};
        break;
    case MeshBooleanOperation::Intersection:
        plan.results = {MeshBoolean::ops::intersect_all(a, cancel, op_progress, &plan.failed)};
        break;
    case MeshBooleanOperation::Difference: {
        const std::vector<TriangleMesh> b = meshes(job.b, job.objects_b);
        if (stopped())
            return plan;
        if (b.empty()) {
            plan.failed = true;
            return plan;
        }
        // A part is cut by each tool in turn; an object by the union of the tool objects.
        plan.results = job.target == MeshBooleanTarget::Part ? MeshBoolean::ops::subtract_each(a, b, cancel, op_progress) :
                                                                MeshBoolean::ops::subtract_union(a, b, cancel, op_progress);
        break;
    }
    }
    stopped();
    return plan;
}

bool mesh_boolean_applies_to(const Model &model, const MeshBooleanInput &input)
{
    if (input.target == MeshBooleanTarget::Object)
        return std::all_of(input.objects_a.begin(), input.objects_a.end(), [&model](const auto &o) { return object_unchanged(model, o); }) &&
               std::all_of(input.objects_b.begin(), input.objects_b.end(), [&model](const auto &o) { return object_unchanged(model, o); });

    const int obj_idx = object_index(model, input.object_id);
    if (obj_idx < 0)
        return false;
    const ModelObject &mo       = *model.objects[obj_idx];
    const auto         instance = std::find_if(mo.instances.begin(), mo.instances.end(),
                                               [&input](const ModelInstance *mi) { return mi->id() == input.instance_id; });
    if (instance == mo.instances.end() || (*instance)->get_matrix().matrix() != input.instance_matrix.matrix())
        return false;
    const auto unchanged = [&mo](const MeshBooleanInput::Volume &volume) {
        const int idx = volume_index(mo, volume.id);
        return idx >= 0 && volume_unchanged(*mo.volumes[idx], volume);
    };
    return std::all_of(input.a.begin(), input.a.end(), unchanged) && std::all_of(input.b.begin(), input.b.end(), unchanged);
}

MeshBooleanApplied apply_mesh_boolean(Model &model, const MeshBooleanInput &input, const MeshBooleanPlan &plan)
{
    return input.target == MeshBooleanTarget::Part ? apply_part_result(model, input, plan) : apply_object_result(model, input, plan);
}

} // namespace GUI
} // namespace Slic3r
