// src/slic3r/GUI/OrcaMCP/OrcaMCPMeshBoolean.cpp
#include "OrcaMCPMeshBoolean.hpp"

#include "OrcaMCPCommon.hpp"
#include "OrcaMCPPartEdits.hpp"

#include "libslic3r/Model.hpp"

#include <algorithm>
#include <set>

namespace Slic3r { namespace GUI { namespace OrcaMCP {

namespace {

// A list of whole numbers 0 or more, each once; nothing when `key` is left out.
std::optional<std::vector<int>> read_index_list(const nlohmann::json& params, const std::string& key, std::string& error)
{
    if (!params.contains(key))
        return std::nullopt;
    const nlohmann::json& value = params.at(key);
    if (!value.is_array()) {
        error = key + " must be a list of whole numbers";
        return std::nullopt;
    }
    std::vector<int> ids;
    for (std::size_t i = 0; i < value.size(); ++i) {
        int id = -1;
        if (!parse_integer_param(value[i], id) || id < 0) {
            error = key + "[" + std::to_string(i) + "] must be a whole number 0 or more";
            return std::nullopt;
        }
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
            error = key + " lists " + std::to_string(id) + " twice: list each once";
            return std::nullopt;
        }
        ids.push_back(id);
    }
    return ids;
}

std::string joined(const std::vector<int>& ids)
{
    std::string text;
    for (const int id : ids)
        text += (text.empty() ? "" : ", ") + std::to_string(id);
    return text;
}

} // namespace

const std::vector<std::string>& mesh_boolean_operation_names()
{
    static const std::vector<std::string> names = {"union", "difference", "intersection"};
    return names;
}

std::string mesh_boolean_operation_name(MeshBooleanOperation operation) { return mesh_boolean_operation_suffix(operation); }

MeshBooleanRequest read_mesh_boolean_request(const nlohmann::json& params, std::string& error)
{
    MeshBooleanRequest request;
    const std::optional<std::string> operation = read_text(params, "operation", error);
    if (!error.empty())
        return request;
    if (operation == std::string("union"))
        request.operation = MeshBooleanOperation::Union;
    else if (operation == std::string("difference"))
        request.operation = MeshBooleanOperation::Difference;
    else if (operation == std::string("intersection"))
        request.operation = MeshBooleanOperation::Intersection;
    else {
        error = "operation must be union, difference or intersection";
        return request;
    }
    const bool difference = request.operation == MeshBooleanOperation::Difference;

    const bool parts   = params.contains("object_id");
    const bool objects = params.contains("object_ids");
    if (parts == objects) {
        error = parts ? "give object_id (with volume_ids) to combine one object's parts, or object_ids to combine whole objects, not both"
                      : "give object_id with volume_ids to combine one object's parts, or object_ids to combine whole objects";
        return request;
    }
    request.target = parts ? MeshBooleanTarget::Part : MeshBooleanTarget::Object;
    const std::string list_key = parts ? "volume_ids" : "object_ids";
    const std::string tool_key = parts ? "tool_volume_ids" : "tool_object_ids";
    for (const std::string other : {parts ? "object_ids" : "volume_ids", parts ? "tool_object_ids" : "tool_volume_ids"})
        if (params.contains(other)) {
            error = other + " is for " + (parts ? "object_ids (whole objects)" : "object_id (one object's parts)") + ": with " +
                    (parts ? "object_id give volume_ids and tool_volume_ids" : "object_ids give tool_object_ids");
            return request;
        }
    if (parts) {
        if (!parse_integer_param(params.at("object_id"), request.object_id) || request.object_id < 0) {
            error = "object_id must be a whole number 0 or more";
            return request;
        }
        if (!params.contains("volume_ids")) {
            error = "object_id needs volume_ids: the parts to combine, as get_object_info's volumes list them";
            return request;
        }
    }

    request.a = read_index_list(params, list_key, error).value_or(std::vector<int>());
    if (!error.empty())
        return request;
    const std::optional<std::vector<int>> tools = read_index_list(params, tool_key, error);
    if (!error.empty())
        return request;
    if (tools && !difference) {
        error = tool_key + " is for a difference only, the parts or objects subtracted: a " + mesh_boolean_operation_name(request.operation) +
                " takes every input in " + list_key;
        return request;
    }
    request.b = tools.value_or(std::vector<int>());

    const std::string what = parts ? "parts" : "objects";
    if (difference) {
        if (request.a.empty() || request.b.empty()) {
            error = "a difference takes one or more " + what + " to subtract from in " + list_key + " and one or more to subtract in " + tool_key;
            return request;
        }
        for (const int id : request.b)
            if (std::find(request.a.begin(), request.a.end(), id) != request.a.end()) {
                error = std::to_string(id) + " is in both " + list_key + " and " + tool_key + ": list it in one";
                return request;
            }
    } else if (request.a.size() < 2) {
        error = "a " + mesh_boolean_operation_name(request.operation) + " takes two or more " + what + " in " + list_key + ": it has " +
                std::to_string(request.a.size());
        return request;
    }

    const std::optional<bool> delete_input = read_flag(params, "delete_input", error);
    if (!error.empty())
        return request;
    if (delete_input && request.operation == MeshBooleanOperation::Union) {
        error = "delete_input is for a difference or an intersection: a union always replaces its inputs with the result";
        return request;
    }
    request.delete_input = delete_input.value_or(false);
    return request;
}

std::optional<std::string> mesh_boolean_parts_refusal(int object_id, const ModelObject& object, const MeshBooleanRequest& request)
{
    for (const std::vector<int>* list : {&request.a, &request.b})
        for (const int volume_id : *list) {
            if (const auto error = volume_id_error(object_id, object, volume_id))
                return error;
            if (const auto painted = painted_modifier_refusal(object_id, object, volume_id,
                                                              "it follows its part's surface and is never combined with other parts"))
                return painted;
        }
    return std::nullopt;
}

std::optional<std::string> mesh_boolean_objects_refusal(const Model& model, const MeshBooleanRequest& request,
                                                        const std::function<int(int, int)>& instance_plate)
{
    int plate = -1, plate_object = -1;
    for (const std::vector<int>* list : {&request.a, &request.b})
        for (const int id : *list) {
            if (std::size_t(id) >= model.objects.size())
                return object_text(id) + " is not an object: there are " + std::to_string(model.objects.size());
            if (const std::vector<int> siblings = cut_siblings(model, id); !siblings.empty())
                return cut_refusal(id, siblings, "the Mesh Boolean tool does not combine a piece of a cut with other objects");
            const ModelObject& object = *model.objects[std::size_t(id)];
            for (std::size_t i = 0; i < object.instances.size(); ++i) {
                const int p = instance_plate(id, int(i));
                if (p < 0)
                    return object_text(id) + "'s instance " + std::to_string(i) +
                           " is not wholly inside a plate: the Mesh Boolean tool combines only objects lying wholly on one plate. "
                           "Move it onto the plate (move_object, arrange_objects) first";
                if (plate >= 0 && p != plate)
                    return object_text(id) + " is on plate " + std::to_string(p) + " and " + object_text(plate_object) + " on plate " +
                           std::to_string(plate) + ": the Mesh Boolean tool combines only objects on one plate. Move them onto one first";
                plate        = p;
                plate_object = id;
            }
        }
    return std::nullopt;
}

std::string mesh_boolean_no_result_message(const MeshBooleanRequest& request, const MeshBooleanPlan& plan)
{
    const bool        objects = request.target == MeshBooleanTarget::Object;
    const std::string what    = objects ? "objects " + joined(request.a) : "parts " + joined(request.a) + " of object " + std::to_string(request.object_id);
    if (request.operation == MeshBooleanOperation::Intersection && !plan.failed)
        return "The " + what + " have no overlapping volume, so their intersection is empty and nothing was changed";
    if (request.operation == MeshBooleanOperation::Difference && !plan.failed)
        return "Subtracting left nothing of the " + what + ", or the cut could not be made, so nothing was changed";
    return std::string("Unable to perform the boolean operation on the selected ") + (objects ? "objects" : "parts") +
           ", so nothing was changed. Check their meshes with get_mesh_health: a mesh with holes, or one that intersects itself, "
           "may need repair_mesh first";
}

}}} // namespace Slic3r::GUI::OrcaMCP
