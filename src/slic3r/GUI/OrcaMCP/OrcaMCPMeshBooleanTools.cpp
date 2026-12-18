// src/slic3r/GUI/OrcaMCP/OrcaMCPMeshBooleanTools.cpp
//
// mesh_boolean: the Mesh Boolean tool's union, difference and intersection, of one object's parts or of whole
// objects, in its three steps (MeshBooleanOps): capture on the main thread, the boolean on the HTTP thread within
// the call's wait, apply on the main thread if every input is still as captured. Its decisions are
// OrcaMCPMeshBoolean.cpp.
#include "OrcaMCPServer.hpp"
#include "OrcaMCPCommon.hpp"
#include "OrcaMCPMeshBoolean.hpp"
#include "OrcaMCPPartEdits.hpp"
#include "OrcaMCPUiJob.hpp"

#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/MeshBooleanOps.hpp"
#include "slic3r/GUI/PartPlate.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "libslic3r/AppConfig.hpp"
#include "libslic3r/Model.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

using namespace Slic3r;
using namespace Slic3r::GUI;
using namespace Slic3r::GUI::OrcaMCP;

namespace {

// A mesh_boolean call, as its first step leaves it for the next two.
struct BooleanCall
{
    MeshBooleanRequest    request;
    bool                  keep_painting       = false;
    bool                  keep_painting_given = false;
    MeshBooleanInput      input;
    std::vector<ObjectID> order_before;
};

std::optional<std::string> worker_refusal(Plater& plater) { return edit_job_refusal(!plater.get_ui_job_worker().is_idle(), "mesh_boolean"); }

int index_in(const std::vector<ObjectID>& ids, const ObjectID& id)
{
    const auto it = std::find(ids.begin(), ids.end(), id);
    return it == ids.end() ? -1 : int(it - ids.begin());
}

// Main thread, the first step: the call read and checked, and what the boolean reads captured. Null to go on, else
// the answer.
nlohmann::json start_boolean(const nlohmann::json& params, BooleanCall& call)
{
    std::string error;
    call.request = read_mesh_boolean_request(params, error);
    if (!error.empty())
        return error_response(error);
    const std::optional<bool> keep = read_flag(params, "keep_painting", error);
    if (!error.empty())
        return error_response(error);
    call.keep_painting_given = keep.has_value();
    call.keep_painting       = keep.value_or(wxGetApp().app_config->get_bool("keep_painting"));

    Plater* plater = wxGetApp().plater();
    Model&  model  = plater->model();
    if (const auto refusal = worker_refusal(*plater))
        return error_response(*refusal);

    const MeshBooleanRequest& request = call.request;
    std::optional<MeshBooleanInput> input;
    if (request.target == MeshBooleanTarget::Part) {
        int          object_id = -1;
        ModelObject* object    = resolve_object_id(params, model, object_id, error);
        if (object == nullptr)
            return error_response(error);
        if (const auto refusal = mesh_boolean_parts_refusal(object_id, *object, request))
            return error_response(*refusal);
        std::vector<ObjectID> a, b;
        for (const int v : request.a)
            a.push_back(object->volumes[std::size_t(v)]->id());
        for (const int v : request.b)
            b.push_back(object->volumes[std::size_t(v)]->id());
        input = capture_mesh_boolean_parts(*object, 0, a, b, request.operation, request.delete_input, call.keep_painting);
    } else {
        auto&          plates         = plater->get_partplate_list();
        const auto     instance_plate = [&plates](int object, int instance) {
            const int p = plates.find_instance(object, instance);
            return p >= 0 && plates.get_plate(p)->contain_instance_totally(object, instance) ? p : -1;
        };
        if (const auto refusal = mesh_boolean_objects_refusal(model, request, instance_plate))
            return error_response(*refusal);
        std::vector<ObjectID> a, b;
        for (const int o : request.a)
            a.push_back(model.objects[std::size_t(o)]->id());
        for (const int o : request.b)
            b.push_back(model.objects[std::size_t(o)]->id());
        input = capture_mesh_boolean_objects(model, a, b, request.operation, request.delete_input, call.keep_painting);
    }
    if (!input)
        return error_response("The listed parts or objects could not be read, so nothing was changed: call mesh_boolean again");
    call.input        = std::move(*input);
    call.order_before = object_order(model);
    return nullptr;
}

// The pre-call indices of the inputs the apply deleted, as apply_mesh_boolean deletes them.
std::vector<int> deleted_inputs(const MeshBooleanRequest& request, const MeshBooleanPlan& plan)
{
    std::vector<int> deleted;
    if (request.operation == MeshBooleanOperation::Difference) {
        if (request.target == MeshBooleanTarget::Object)
            for (std::size_t i = 0; i < request.a.size(); ++i)
                if (i < plan.results.size() && plan.results[i])
                    deleted.push_back(request.a[i]);
        if (request.delete_input)
            deleted.insert(deleted.end(), request.b.begin(), request.b.end());
    } else if (request.operation == MeshBooleanOperation::Union || request.delete_input) {
        deleted.assign(request.a.begin() + (request.target == MeshBooleanTarget::Part ? 1 : 0), request.a.end());
    } else if (request.target == MeshBooleanTarget::Object) {
        deleted.push_back(request.a.front());
    }
    std::sort(deleted.begin(), deleted.end());
    return deleted;
}

// The sources a difference left as they were: nothing was left of them, or their cut failed.
std::vector<int> unchanged_sources(const MeshBooleanRequest& request, const MeshBooleanPlan& plan)
{
    std::vector<int> unchanged;
    if (request.operation == MeshBooleanOperation::Difference)
        for (std::size_t i = 0; i < request.a.size(); ++i)
            if (i >= plan.results.size() || !plan.results[i])
                unchanged.push_back(request.a[i]);
    return unchanged;
}

nlohmann::json part_answer(Model& model, const BooleanCall& call, const MeshBooleanPlan& plan, const MeshBooleanApplied& applied)
{
    const ModelObject& object    = *applied.object;
    const int          object_id = int(std::find(model.objects.begin(), model.objects.end(), applied.object) - model.objects.begin());
    std::vector<int>   result_ids;
    for (const ModelVolume* volume : applied.new_volumes) {
        const auto it = std::find(object.volumes.begin(), object.volumes.end(), volume);
        if (it != object.volumes.end())
            result_ids.push_back(int(it - object.volumes.begin()));
    }
    nlohmann::json answer = {{"object_id", object_id},
                             {"object_name", object.name},
                             {"result_volume_ids", result_ids},
                             {"deleted_volume_ids", deleted_inputs(call.request, plan)},
                             {"volumes", volume_rows_json(object)}};
    if (const std::vector<int> unchanged = unchanged_sources(call.request, plan); !unchanged.empty())
        answer["unchanged_volume_ids"] = unchanged;
    if (!answer["deleted_volume_ids"].empty())
        answer["note"] = "volume_ids are as they are now: the deleted volumes are gone and the volumes after them moved up";
    rehome_and_report_placement(answer, object_id, /*moved=*/true);
    return answer;
}

nlohmann::json object_answer(Model& model, const BooleanCall& call, const MeshBooleanPlan& plan, const MeshBooleanApplied& applied)
{
    const std::vector<ObjectID> order = object_order(model);
    nlohmann::json              results = nlohmann::json::array();
    std::vector<int>            new_ids;
    for (const ModelObject* object : applied.new_objects) {
        const int id = index_in(order, object->id());
        if (id < 0)
            continue;
        new_ids.push_back(id);
        nlohmann::json row = {{"object_id", id}, {"object_name", object->name}, {"volumes", volume_rows_json(*object)}};
        report_placement(row, id);
        results.push_back(std::move(row));
    }
    nlohmann::json answer = {{"new_object_ids", new_ids},
                             {"objects", results},
                             {"deleted_object_ids", deleted_inputs(call.request, plan)},
                             {"object_id_changes", object_id_changes(call.order_before, model)}};
    if (const std::vector<int> unchanged = unchanged_sources(call.request, plan); !unchanged.empty())
        answer["unchanged_object_ids"] = unchanged;
    answer["note"] = "The result is a new object, the last one; the inputs it replaced are deleted and the objects after them moved "
                     "down (object_id_changes lists every object whose object_id changed)";
    return answer;
}

// Main thread, the last step: the plan applied under one undo step if every input is as captured, else why not.
nlohmann::json finish_boolean(BooleanCall& call, const MeshBooleanPlan& plan, double wait_cap_s)
{
    Plater* plater = wxGetApp().plater();
    Model&  model  = plater->model();
    if (plan.canceled)
        return error_response("The boolean took longer than this call may wait (" + std::to_string(int(wait_cap_s)) +
                              " s), so nothing was changed. Raise ORCAMCP_TIMEOUT, or combine fewer or smaller meshes");
    if (!plan.has_result())
        return error_response(mesh_boolean_no_result_message(call.request, plan));
    if (const auto refusal = worker_refusal(*plater))
        return error_response(*refusal);
    // Calls are served one at a time, so only the user changed the scene meanwhile.
    if (!mesh_boolean_applies_to(model, call.input))
        return error_response("The parts or objects changed in the app while the boolean was computed, so nothing was changed: call "
                              "mesh_boolean again");

    const std::string closed_tool = close_open_toolbar_tool(*plater);
    if (!closed_tool.empty()) {
        if (toolbar_tool_open(*plater))
            return with_closed_tool(error_response("The toolbar tool " + closed_tool + " is open in the app and did not close, so nothing was changed"),
                                    closed_tool);
        if (!mesh_boolean_applies_to(model, call.input))
            return with_closed_tool(error_response("Closing the toolbar tool " + closed_tool +
                                                   " changed the inputs, so nothing was changed: call mesh_boolean again"),
                                    closed_tool);
    }

    McpDialogSuppressionGuard guard;
    const MeshBooleanApplied  applied = apply_mesh_boolean(model, call.input, plan);
    nlohmann::json answer = call.request.target == MeshBooleanTarget::Part ? part_answer(model, call, plan, applied) :
                                                                              object_answer(model, call, plan, applied);
    answer["status"]             = "success";
    answer["operation"]          = mesh_boolean_operation_name(call.request.operation);
    answer["mode"]               = call.request.target == MeshBooleanTarget::Part ? "parts" : "objects";
    answer["keep_painting"]      = call.keep_painting;
    answer["keep_painting_from"] = call.keep_painting_given ? "argument" : "app_setting";
    answer["active_warnings"]    = get_active_warnings_json(plater);
    return guard.report(with_closed_tool(std::move(answer), closed_tool));
}

nlohmann::json mesh_boolean_tool(const nlohmann::json& params)
{
    BooleanCall          call;
    const nlohmann::json refusal = run_on_main_thread([&params, &call]() -> nlohmann::json { return start_boolean(params, call); });
    if (!refusal.is_null())
        return refusal;

    const auto            wait_cap = tool_wait_cap();
    const auto            deadline = std::chrono::steady_clock::now() + wait_cap;
    const MeshBooleanPlan plan     = plan_mesh_boolean(call.input, stop_at(deadline));
    const double          wait_s   = std::chrono::duration<double>(wait_cap).count();
    return run_on_main_thread([&]() -> nlohmann::json { return finish_boolean(call, plan, wait_s); });
}

} // namespace

void OrcaMCPServer::register_mesh_boolean_tools()
{
    register_tool({
        "mesh_boolean",
        ToolCategory::Models,
        "Union, subtract or intersect meshes",
        "Combine meshes as the Mesh Boolean tool (gizmo) does: union, difference or intersection, of one object's parts or of "
        "whole objects. Parts: object_id with volume_ids (get_object_info's volumes, any type but a painted modifier); the "
        "result replaces the first listed volume in its place, with its name plus \" - <operation>\", type and settings. "
        "Objects: object_ids, every instance wholly on one plate, none a piece of a cut; each object enters as the volume it "
        "prints (its parts over every instance, less its negative volumes), and the result is a new object, the last, with "
        "the first object's settings and first instance's place; modifiers and support blockers and enforcers are carried "
        "over. A union and an intersection take two or more in volume_ids / object_ids, the first being the source; a union "
        "always deletes the other inputs, an intersection only with delete_input. A difference subtracts tool_volume_ids / "
        "tool_object_ids from each entry of volume_ids / object_ids, each one replaced by its own result; the tools are "
        "deleted only with delete_input; a source the cut leaves nothing of stays as it was (unchanged_*_ids). The result is "
        "put on the bed. Painting is remapped onto the result with keep_painting (left out: the app's setting). One undo "
        "step, \"Mesh Boolean\". An open toolbar tool is closed first (closed_toolbar_tool). Nothing changes when the meshes "
        "do not overlap (intersection), when the boolean fails (check get_mesh_health; repair_mesh may help), or when it "
        "takes longer than this call may wait. Refused while an arrange, orient or bed fill runs. merge_parts is the object "
        "list's other Mesh boolean: every part of one object unioned, negative volumes subtracted.",
        {
            {"type", "object"},
            {"properties", {
                {"operation", {{"type", "string"}, {"enum", mesh_boolean_operation_names()},
                               {"description", "union: one mesh of all; difference: the tools cut from each source; intersection: "
                                               "the volume they all share"}}},
                {"object_id", {{"type", "integer"}, {"minimum", 0},
                               {"description", "Combine parts of this object (0-based). Give volume_ids with it. Instead of object_ids"}}},
                {"volume_ids", {{"type", "array"}, {"items", {{"type", "integer"}, {"minimum", 0}}},
                                {"description", "With object_id: the parts to combine, the source first (difference: the parts "
                                                "to subtract from)"}}},
                {"tool_volume_ids", {{"type", "array"}, {"items", {{"type", "integer"}, {"minimum", 0}}},
                                     {"description", "Difference with object_id: the parts to subtract"}}},
                {"object_ids", {{"type", "array"}, {"items", {{"type", "integer"}, {"minimum", 0}}},
                                {"description", "Combine whole objects, the source first (difference: the objects to subtract "
                                                "from). Instead of object_id"}}},
                {"tool_object_ids", {{"type", "array"}, {"items", {{"type", "integer"}, {"minimum", 0}}},
                                     {"description", "Difference with object_ids: the objects to subtract"}}},
                {"delete_input", {{"type", "boolean"},
                                  {"description", "Difference: delete the tools; intersection: delete the inputs but the "
                                                  "source. Default false. Not for a union, which always deletes them"}}},
                {"keep_painting", {{"type", "boolean"},
                                   {"description", "Remap the inputs' painting (colour, supports, seams, fuzzy skin) onto the "
                                                   "result instead of clearing it. Left out: the app's \"Keep painted feature "
                                                   "after mesh change\" setting, which keep_painting_from names"}}}
            }},
            {"required", {"operation"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json { return mesh_boolean_tool(params); }
    });
}
