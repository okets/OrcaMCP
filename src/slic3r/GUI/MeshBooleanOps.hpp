#ifndef slic3r_MeshBooleanOps_hpp_
#define slic3r_MeshBooleanOps_hpp_

// The Mesh Boolean gizmo's operation in three steps, apart from the gizmo, so the gizmo and MCP's
// mesh_boolean run the same code (as FixModelByCgal does for the Repair):
//   capture -- main thread: what the operation reads, copied (shared mesh pointers, matrices, paintings);
//   plan    -- any thread: the boolean itself on those copies, never the model;
//   apply   -- main thread: the result put into the model under one "Mesh Boolean" undo step, if every
//              input is still as it was captured.

#include "libslic3r/Geometry.hpp"
#include "libslic3r/ObjectID.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleSelector.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Slic3r {

class Model;
class ModelObject;
class ModelVolume;
enum class ModelVolumeType : int;

namespace GUI {

// Part mode works on the parts of one object, object mode on several whole objects.
enum class MeshBooleanTarget {
    Part,
    Object,
};

enum class MeshBooleanOperation {
    Union,
    Difference,
    Intersection,
};

// Appended to the source's name; not translated, as before.
std::string mesh_boolean_operation_suffix(MeshBooleanOperation operation);

// What an operation reads, copied when it starts so the model can change meanwhile.
struct MeshBooleanInput
{
    struct Volume
    {
        ObjectID                                       id;
        std::shared_ptr<const TriangleMesh>            mesh;
        Transform3d                                    volume_matrix;
        std::optional<TriangleSelector::SavedPainting> painting;
    };

    // Object mode: one whole object, all its instances and volumes.
    struct Object
    {
        struct Part
        {
            Volume          input;
            ModelVolumeType type;
        };
        ObjectID                 id;
        std::vector<ObjectID>    instance_ids;
        std::vector<Transform3d> instance_matrices;
        std::vector<Part>        volumes;
    };

    MeshBooleanTarget    target{MeshBooleanTarget::Part};
    MeshBooleanOperation operation{MeshBooleanOperation::Union};
    // Difference: delete the tools; intersection: delete every input but the source. A union always does.
    bool                 delete_input{false};
    // Part mode: the object, the instance whose frame the parts are combined in, and the two lists.
    ObjectID             object_id;
    ObjectID             instance_id;
    Transform3d          instance_matrix{Transform3d::Identity()};
    std::vector<Volume>  a;
    std::vector<Volume>  b;
    // Object mode: the two lists of objects.
    std::vector<Object>  objects_a;
    std::vector<Object>  objects_b;
};

// Part mode: the volumes of `object` named by `list_a` and `list_b`, in the frame of instance `instance_idx`.
// Nothing (std::nullopt) when an id names no volume of the object, or the instance is out of range.
std::optional<MeshBooleanInput> capture_mesh_boolean_parts(const ModelObject &object, int instance_idx, const std::vector<ObjectID> &list_a,
                                                           const std::vector<ObjectID> &list_b, MeshBooleanOperation operation,
                                                           bool delete_input, bool keep_painting);
// Object mode: the objects of `model` named by `list_a` and `list_b`. Nothing when an id names no object.
std::optional<MeshBooleanInput> capture_mesh_boolean_objects(const Model &model, const std::vector<ObjectID> &list_a,
                                                             const std::vector<ObjectID> &list_b, MeshBooleanOperation operation,
                                                             bool delete_input, bool keep_painting);

// What the boolean made: one result for a union or an intersection, one per source (list a) for a difference,
// std::nullopt where nothing is left. `failed`: the inputs could not be built or the boolean could not be computed;
// `canceled`: it stopped on `cancel` before it was done.
struct MeshBooleanPlan
{
    std::vector<std::optional<TriangleMesh>> results;
    bool                                     failed{false};
    bool                                     canceled{false};

    bool has_result() const;
};

// Any thread: the boolean on the captured copies. `cancel` is asked between MCUT dispatches; `progress` gets 0-100.
MeshBooleanPlan plan_mesh_boolean(const MeshBooleanInput &input, const std::function<bool()> &cancel = {},
                                  const std::function<void(int)> &progress = {});

// Whether every input is still in `model` with the same mesh and the same volume and instance matrices.
bool mesh_boolean_applies_to(const Model &model, const MeshBooleanInput &input);

// What apply_mesh_boolean changed. Part mode: the object holding the results and its new volumes. Object mode:
// the new objects, in the model after the sources were deleted.
struct MeshBooleanApplied
{
    ModelObject                     *object{nullptr};
    std::vector<const ModelVolume *> new_volumes;
    std::vector<ModelObject *>       new_objects;
};

// Main thread: the plan's results put into the model under one "Mesh Boolean" undo step -- the inputs replaced or
// deleted as the gizmo does, the object(s) put on the bed, the object list and plates told, the plater updated.
// Call only after mesh_boolean_applies_to() and with plan.has_result(). Selects nothing.
MeshBooleanApplied apply_mesh_boolean(Model &model, const MeshBooleanInput &input, const MeshBooleanPlan &plan);

} // namespace GUI
} // namespace Slic3r

#endif // slic3r_MeshBooleanOps_hpp_
