// src/slic3r/GUI/OrcaMCP/OrcaMCPMeshBoolean.hpp
#pragma once

#include "slic3r/GUI/MeshBooleanOps.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// mesh_boolean's decisions apart from the app (tests/slic3rutils/test_mcp_mesh_boolean.cpp): the call read, and what
// the Mesh Boolean gizmo would not take, refused before anything is computed. The tool runs the gizmo's own
// capture, plan and apply (MeshBooleanOps) in OrcaMCPMeshBooleanTools.cpp.

namespace Slic3r {
class Model;
class ModelObject;
namespace GUI { namespace OrcaMCP {

// A mesh_boolean call as read: part mode (object_id with volume_ids) or object mode (object_ids). `a` is the first
// list (the source first), `b` the tools of a difference.
struct MeshBooleanRequest
{
    MeshBooleanOperation operation{MeshBooleanOperation::Union};
    MeshBooleanTarget    target{MeshBooleanTarget::Part};
    int                  object_id{-1};
    std::vector<int>     a;
    std::vector<int>     b;
    bool                 delete_input{false};
};

// operation's names, as the schema's enum gives them.
const std::vector<std::string>& mesh_boolean_operation_names();
std::string                     mesh_boolean_operation_name(MeshBooleanOperation operation);

// The call read, or `error` saying what to send instead: an operation, exactly one of object_id (with volume_ids)
// and object_ids, the lists each mode takes (two or more for a union or an intersection, one or more in each list
// for a difference, the tool list only with a difference), whole numbers 0 or more each listed once, in one list
// only, and delete_input only where it means something (a union always deletes its other inputs).
MeshBooleanRequest read_mesh_boolean_request(const nlohmann::json& params, std::string& error);

// Part mode: why object `object_id`'s volumes cannot be combined, or nothing: every listed volume one of its own,
// and none a painted modifier, which follows its part's surface.
std::optional<std::string> mesh_boolean_parts_refusal(int object_id, const ModelObject& object, const MeshBooleanRequest& request);

// Object mode: why the listed objects cannot be combined, or nothing: each one an object, none part of a cut (the
// gizmo's object mode takes none), and every instance of each wholly inside one and the same plate.
// `instance_plate(object, instance)` is the plate holding that instance wholly, or -1.
std::optional<std::string> mesh_boolean_objects_refusal(const Model& model, const MeshBooleanRequest& request,
                                                        const std::function<int(int, int)>& instance_plate);

// The answer's words for a plan that made nothing: the gizmo's warning, as an agent reads it.
std::string mesh_boolean_no_result_message(const MeshBooleanRequest& request, const MeshBooleanPlan& plan);

}}} // namespace Slic3r::GUI::OrcaMCP
