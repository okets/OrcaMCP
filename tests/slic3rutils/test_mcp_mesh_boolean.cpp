#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "mesh_fixtures.hpp"
#include "slic3r/GUI/MeshBooleanOps.hpp"
#include "slic3r/GUI/OrcaMCP/OrcaMCPMeshBoolean.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <optional>
#include <string>
#include <vector>

// mesh_boolean's decisions (the call read, its refusals) and the Mesh Boolean tool's capture, plan and applies-to
// check, which the gizmo and mesh_boolean share (MeshBooleanOps), on real meshes, with no app.

using namespace Slic3r;
using namespace Slic3r::GUI;
using namespace Slic3r::GUI::OrcaMCP;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using json = nlohmann::json;

namespace {

TriangleMesh cube_at(double size, const Vec3d& min_corner)
{
    indexed_triangle_set its = its_make_cube(size, size, size);
    return TriangleMesh(mesh_fixtures::translated(its, min_corner.cast<float>()));
}

// Two 10 mm cubes, the second 5 mm along X: they share a 5 x 10 x 10 block.
ModelObject& overlapping_parts(Model& model)
{
    ModelObject& object = *model.add_object();
    object.add_volume(cube_at(10., Vec3d::Zero()), false);
    object.add_volume(cube_at(10., Vec3d(5., 0., 0.)), false);
    object.add_instance()->set_offset(Vec3d(100., 100., 0.));
    return object;
}

ModelObject& cube_object(Model& model, const Vec3d& min_corner)
{
    ModelObject& object = *model.add_object();
    object.add_volume(cube_at(10., min_corner), false);
    object.add_instance();
    return object;
}

MeshBooleanRequest read(const json& params, std::string& error)
{
    error.clear();
    return read_mesh_boolean_request(params, error);
}

bool mentions(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
bool mentions(const std::optional<std::string>& text, const std::string& part) { return text && mentions(*text, part); }

std::optional<MeshBooleanInput> parts_input(const ModelObject& object, MeshBooleanOperation operation)
{
    return capture_mesh_boolean_parts(object, 0, {object.volumes[0]->id()}, operation == MeshBooleanOperation::Difference ?
                                                                                 std::vector<ObjectID>{object.volumes[1]->id()} :
                                                                                 std::vector<ObjectID>{},
                                      operation, false, false);
}

} // namespace

TEST_CASE("mesh_boolean reads one object's parts or whole objects", "[McpMeshBoolean][orcamcp]")
{
    std::string error;
    MeshBooleanRequest request = read({{"operation", "union"}, {"object_id", 2}, {"volume_ids", {0, 1, 3}}}, error);
    CHECK(error.empty());
    CHECK(request.target == MeshBooleanTarget::Part);
    CHECK(request.object_id == 2);
    CHECK(request.a == std::vector<int>{0, 1, 3});

    request = read({{"operation", "difference"}, {"object_ids", {4}}, {"tool_object_ids", {1, 2}}, {"delete_input", true}}, error);
    CHECK(error.empty());
    CHECK(request.target == MeshBooleanTarget::Object);
    CHECK(request.operation == MeshBooleanOperation::Difference);
    CHECK(request.a == std::vector<int>{4});
    CHECK(request.b == std::vector<int>{1, 2});
    CHECK(request.delete_input);

    request = read({{"operation", "intersection"}, {"object_ids", {0, 1}}}, error);
    CHECK(error.empty());
    CHECK_FALSE(request.delete_input);
}

TEST_CASE("mesh_boolean refuses a call it would read as something else", "[McpMeshBoolean][orcamcp]")
{
    std::string error;
    read({{"operation", "xor"}, {"object_ids", {0, 1}}}, error);
    CHECK(mentions(error, "union, difference or intersection"));
    read({{"operation", "union"}}, error);
    CHECK(mentions(error, "object_id with volume_ids"));
    read({{"operation", "union"}, {"object_id", 0}, {"volume_ids", {0, 1}}, {"object_ids", {0, 1}}}, error);
    CHECK(mentions(error, "not both"));
    read({{"operation", "union"}, {"object_id", 0}}, error);
    CHECK(mentions(error, "needs volume_ids"));
    read({{"operation", "union"}, {"object_id", 0}, {"volume_ids", {0, 1}}, {"tool_object_ids", {2}}}, error);
    CHECK(mentions(error, "tool_object_ids is for object_ids"));
    // Two or more for a union or an intersection; each listed once, in one list.
    read({{"operation", "union"}, {"object_ids", {3}}}, error);
    CHECK(mentions(error, "two or more objects"));
    read({{"operation", "intersection"}, {"object_ids", {3, 3}}}, error);
    CHECK(mentions(error, "lists 3 twice"));
    read({{"operation", "union"}, {"object_ids", {0, -1}}}, error);
    CHECK(mentions(error, "object_ids[1]"));
    // A tool list only with a difference, and a difference needs both lists.
    read({{"operation", "union"}, {"object_ids", {0, 1}}, {"tool_object_ids", {2}}}, error);
    CHECK(mentions(error, "for a difference only"));
    read({{"operation", "difference"}, {"object_ids", {0}}}, error);
    CHECK(mentions(error, "one or more to subtract in tool_object_ids"));
    read({{"operation", "difference"}, {"object_ids", {0, 1}}, {"tool_object_ids", {1}}}, error);
    CHECK(mentions(error, "in both object_ids and tool_object_ids"));
    // A union always deletes its other inputs.
    read({{"operation", "union"}, {"object_ids", {0, 1}}, {"delete_input", false}}, error);
    CHECK(mentions(error, "a union always replaces"));
    read({{"operation", "intersection"}, {"object_ids", {0, 1}}, {"delete_input", "yes"}}, error);
    CHECK_FALSE(error.empty());
}

TEST_CASE("mesh_boolean takes an object's own volumes, never a painted modifier", "[McpMeshBoolean][orcamcp]")
{
    Model        model;
    ModelObject& object = overlapping_parts(model);
    std::string  error;
    MeshBooleanRequest request = read({{"operation", "union"}, {"object_id", 0}, {"volume_ids", {0, 1}}}, error);
    CHECK_FALSE(mesh_boolean_parts_refusal(0, object, request));

    request = read({{"operation", "union"}, {"object_id", 0}, {"volume_ids", {0, 5}}}, error);
    CHECK(mesh_boolean_parts_refusal(0, object, request));

    object.add_painted_modifier(*object.volumes[0]);
    const int painted = int(object.volumes.size()) - 1;
    request = read({{"operation", "union"}, {"object_id", 0}, {"volume_ids", {0, painted}}}, error);
    CHECK(mentions(mesh_boolean_parts_refusal(0, object, request), "never combined"));
}

TEST_CASE("mesh_boolean combines whole objects only on one plate, none cut", "[McpMeshBoolean][orcamcp]")
{
    Model model;
    cube_object(model, Vec3d::Zero());
    cube_object(model, Vec3d(5., 0., 0.));
    cube_object(model, Vec3d(50., 0., 0.));
    std::string              error;
    const MeshBooleanRequest request    = read({{"operation", "union"}, {"object_ids", {0, 1, 2}}}, error);
    const auto               plate_zero = [](int, int) { return 0; };
    CHECK_FALSE(mesh_boolean_objects_refusal(model, request, plate_zero));

    CHECK(mentions(mesh_boolean_objects_refusal(model, request, [](int object, int) { return object == 2 ? 1 : 0; }), "on one plate"));
    CHECK(mentions(mesh_boolean_objects_refusal(model, request, [](int object, int) { return object == 1 ? -1 : 0; }),
                   "not wholly inside a plate"));

    model.objects[0]->cut_id.init();
    model.objects[2]->cut_id.copy(model.objects[0]->cut_id);
    CHECK(mentions(mesh_boolean_objects_refusal(model, request, plate_zero), "invalidate_cut_info"));
}

TEST_CASE("The Mesh Boolean tool's plan combines overlapping parts", "[McpMeshBoolean][orcamcp]")
{
    Model        model;
    ModelObject& object = overlapping_parts(model);
    const std::vector<ObjectID> both = {object.volumes[0]->id(), object.volumes[1]->id()};

    auto union_input = capture_mesh_boolean_parts(object, 0, both, {}, MeshBooleanOperation::Union, false, false);
    REQUIRE(union_input);
    MeshBooleanPlan plan = plan_mesh_boolean(*union_input);
    REQUIRE(plan.has_result());
    CHECK_THAT(plan.results.front()->volume(), WithinAbs(1500., 1.));

    auto intersection = capture_mesh_boolean_parts(object, 0, both, {}, MeshBooleanOperation::Intersection, false, false);
    plan              = plan_mesh_boolean(*intersection);
    REQUIRE(plan.has_result());
    CHECK_THAT(plan.results.front()->volume(), WithinAbs(500., 1.));

    auto difference = parts_input(object, MeshBooleanOperation::Difference);
    plan            = plan_mesh_boolean(*difference);
    REQUIRE(plan.has_result());
    REQUIRE(plan.results.size() == 1);
    CHECK_THAT(plan.results.front()->volume(), WithinAbs(500., 1.));

    // A cancel stops it, with nothing to apply.
    plan = plan_mesh_boolean(*union_input, [] { return true; });
    CHECK(plan.canceled);
    CHECK_FALSE(plan.has_result());
}

TEST_CASE("The Mesh Boolean tool's plan combines whole objects", "[McpMeshBoolean][orcamcp]")
{
    Model model;
    cube_object(model, Vec3d::Zero());
    cube_object(model, Vec3d(5., 0., 0.));
    cube_object(model, Vec3d(50., 0., 0.));
    const auto ids = [&model](std::vector<int> indices) {
        std::vector<ObjectID> result;
        for (const int i : indices)
            result.push_back(model.objects[std::size_t(i)]->id());
        return result;
    };

    auto input = capture_mesh_boolean_objects(model, ids({0, 1}), {}, MeshBooleanOperation::Intersection, false, false);
    REQUIRE(input);
    MeshBooleanPlan plan = plan_mesh_boolean(*input);
    REQUIRE(plan.has_result());
    CHECK_THAT(plan.results.front()->volume(), WithinAbs(500., 1.));

    input = capture_mesh_boolean_objects(model, ids({0}), ids({1}), MeshBooleanOperation::Difference, false, false);
    plan  = plan_mesh_boolean(*input);
    REQUIRE(plan.has_result());
    CHECK_THAT(plan.results.front()->volume(), WithinAbs(500., 1.));

    // Apart, they share nothing: an empty intersection, not a failure.
    input = capture_mesh_boolean_objects(model, ids({0, 2}), {}, MeshBooleanOperation::Intersection, false, false);
    plan  = plan_mesh_boolean(*input);
    CHECK_FALSE(plan.has_result());
    CHECK_FALSE(plan.failed);
    MeshBooleanRequest request;
    request.operation = MeshBooleanOperation::Intersection;
    request.target    = MeshBooleanTarget::Object;
    request.a         = {0, 2};
    CHECK(mentions(mesh_boolean_no_result_message(request, plan), "no overlapping volume"));

    // An id that names no object captures nothing.
    CHECK_FALSE(capture_mesh_boolean_objects(model, {ObjectID(size_t(999999))}, {}, MeshBooleanOperation::Union, false, false));
}

TEST_CASE("A Mesh Boolean plan applies only to inputs as they were captured", "[McpMeshBoolean][orcamcp]")
{
    Model        model;
    ModelObject& object = overlapping_parts(model);
    auto         input  = capture_mesh_boolean_parts(object, 0, {object.volumes[0]->id(), object.volumes[1]->id()}, {},
                                                     MeshBooleanOperation::Union, false, false);
    REQUIRE(input);
    CHECK(mesh_boolean_applies_to(model, *input));

    object.volumes[1]->set_offset(object.volumes[1]->get_offset() + Vec3d(1., 0., 0.));
    CHECK_FALSE(mesh_boolean_applies_to(model, *input));
    object.volumes[1]->set_offset(object.volumes[1]->get_offset() - Vec3d(1., 0., 0.));
    CHECK(mesh_boolean_applies_to(model, *input));

    object.instances[0]->set_offset(Vec3d(0., 0., 0.));
    CHECK_FALSE(mesh_boolean_applies_to(model, *input));

    Model        objects;
    cube_object(objects, Vec3d::Zero());
    cube_object(objects, Vec3d(5., 0., 0.));
    auto whole = capture_mesh_boolean_objects(objects, {objects.objects[0]->id(), objects.objects[1]->id()}, {},
                                              MeshBooleanOperation::Union, false, false);
    REQUIRE(whole);
    CHECK(mesh_boolean_applies_to(objects, *whole));
    objects.objects[1]->add_instance();
    CHECK_FALSE(mesh_boolean_applies_to(objects, *whole));
}

TEST_CASE("A difference of whole objects cuts primitives placed by their instances", "[McpMeshBoolean][orcamcp]")
{
    // Cubes centred on their own origin, as the canvas's Add Primitive makes them: a 20 mm one, and a 30 mm tool over its
    // right half.
    Model model;
    for (const auto& [size, x] : {std::pair{20., 100.}, std::pair{30., 115.}}) {
        ModelObject& object = *model.add_object();
        object.add_volume(cube_at(size, Vec3d(-size / 2., -size / 2., -size / 2.)), false);
        object.add_instance()->set_offset(Vec3d(x, 100., 10.));
    }
    auto input = capture_mesh_boolean_objects(model, {model.objects[0]->id()}, {model.objects[1]->id()}, MeshBooleanOperation::Difference,
                                              false, false);
    REQUIRE(input);
    MeshBooleanPlan plan = plan_mesh_boolean(*input);
    REQUIRE(plan.has_result());
    // The half outside the tool is left: x 90..100 of the 20 mm cube, placed by its instance. The volume is summed in
    // float from coordinates near 100 mm, which compilers round differently (0.05 % over on Windows): checked within 1 %.
    CHECK_THAT(plan.results.front()->volume(), WithinRel(10. * 20. * 20., 0.01));
    const BoundingBoxf3 box = plan.results.front()->bounding_box();
    CHECK_THAT(box.min.x(), WithinAbs(90., 0.01));
    CHECK_THAT(box.max.x(), WithinAbs(100., 0.01));
    CHECK_THAT(box.size().y(), WithinAbs(20., 0.01));
    CHECK_THAT(box.size().z(), WithinAbs(20., 0.01));
}
