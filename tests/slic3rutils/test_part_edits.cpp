#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "mesh_fixtures.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/ObjectDataViewModel.hpp"
#include "slic3r/GUI/OrcaMCP/OrcaMCPFilamentModel.hpp"
#include "slic3r/GUI/OrcaMCP/OrcaMCPPartEdits.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/TriangleSelector.hpp"

#include <algorithm>
#include <boost/filesystem.hpp>
#include <fstream>
#include <map>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

// The decisions of the part and mesh-edit tools (split_object, add_volume, set_volume_type, the
// volume_id forms of move/rotate/scale/mirror, delete, rename and the settings tools,
// assemble_objects, merge_parts): what the object list refuses or asks about, said before anything
// changes, and the plate-frame geometry of one volume's transform. The tools run the object list's own
// actions in the app; what is decided before them, and the volume transform, is checked here.

using namespace Slic3r;
using namespace Slic3r::GUI::OrcaMCP;
using Catch::Matchers::WithinAbs;

namespace {

TriangleMesh cube_at(double size, const Vec3d& min_corner)
{
    indexed_triangle_set its = its_make_cube(size, size, size);
    return TriangleMesh(mesh_fixtures::translated(its, min_corner.cast<float>()));
}

// A volume holding `mesh` as it is: no re-centring, so its coordinates are the object's.
ModelVolume* add_part(ModelObject& object, const TriangleMesh& mesh, ModelVolumeType type = ModelVolumeType::MODEL_PART)
{
    ModelVolume* volume = object.add_volume(mesh, false);
    volume->set_type(type);
    return volume;
}

// Two 10 mm cubes, part 0 at the origin and part 1 20 mm along the object's X; one instance at
// `offset`, turned `z_degrees` about the plate's Z.
ModelObject& two_part_object(Model& model, const Vec3d& offset = Vec3d(100, 100, 0), double z_degrees = 0.)
{
    ModelObject& object = *model.add_object();
    object.name         = "pair";
    add_part(object, cube_at(10., Vec3d::Zero()));
    add_part(object, cube_at(10., Vec3d(20., 0., 0.)));
    ModelInstance* instance = object.add_instance();
    instance->set_offset(offset);
    instance->set_rotation(Vec3d(0., 0., Geometry::deg2rad(z_degrees)));
    return object;
}

ModelObject& one_part_object(Model& model, const indexed_triangle_set& its)
{
    ModelObject& object = *model.add_object();
    add_part(object, TriangleMesh(its));
    object.add_instance();
    return object;
}

void check_vec(const Vec3d& actual, const Vec3d& expected, double tol = 1e-6)
{
    CHECK_THAT(actual.x(), WithinAbs(expected.x(), tol));
    CHECK_THAT(actual.y(), WithinAbs(expected.y(), tol));
    CHECK_THAT(actual.z(), WithinAbs(expected.z(), tol));
}

bool mentions(const std::optional<std::string>& message, const std::string& text)
{
    return message && message->find(text) != std::string::npos;
}

} // namespace

// ---- Volumes ----

TEST_CASE("move_object's center_on_plate takes no position", "[PartEdits][orcamcp]")
{
    CHECK(center_on_plate_refusal({{"object_id", 0}, {"center_on_plate", true}, {"volume_id", 1}}) == std::nullopt);
    for (const char* key : {"x", "y", "z", "relative"}) {
        INFO(key);
        const auto refusal = center_on_plate_refusal({{"object_id", 0}, {"center_on_plate", true}, {key, 0}});
        REQUIRE(refusal.has_value());
        CHECK(refusal->find(std::string("takes no ") + key) != std::string::npos);
    }
}

TEST_CASE("The part tools take the volume type names get_object_info reports", "[PartEdits][orcamcp]")
{
    CHECK(volume_type_names() == std::vector<std::string>{"part", "negative_volume", "modifier", "support_blocker", "support_enforcer"});
    CHECK(volume_type_from_name("part") == ModelVolumeType::MODEL_PART);
    CHECK(volume_type_from_name("negative_volume") == ModelVolumeType::NEGATIVE_VOLUME);
    CHECK(volume_type_from_name("modifier") == ModelVolumeType::PARAMETER_MODIFIER);
    CHECK(volume_type_from_name("support_blocker") == ModelVolumeType::SUPPORT_BLOCKER);
    CHECK(volume_type_from_name("support_enforcer") == ModelVolumeType::SUPPORT_ENFORCER);
    CHECK_FALSE(volume_type_from_name("negative_part"));
}

TEST_CASE("A painted modifier is refused where it follows its host part, and the refusal names the host", "[PartEdits][orcamcp]")
{
    // Upstream's painted modifier (db9968b9ee) shares its host part's mesh and placement.
    Model        model;
    ModelObject& object  = two_part_object(model);
    ModelVolume* host    = object.volumes[1];
    ModelVolume* painted = object.add_painted_modifier(*host);
    const int    painted_id = int(std::find(object.volumes.begin(), object.volumes.end(), painted) - object.volumes.begin());
    const int    host_id    = int(std::find(object.volumes.begin(), object.volumes.end(), host) - object.volumes.begin());
    const std::string host_text = "volume " + std::to_string(host_id) + ", the part it is painted on";

    CHECK(volume_type_name(ModelVolumeType::PAINTED_MODIFIER) == "painted_modifier");
    CHECK(mentions(volume_transform_refusal(0, object, painted_id, {}), host_text));
    CHECK(mentions(volume_type_change_refusal(0, object, painted_id, ModelVolumeType::PARAMETER_MODIFIER, {}), host_text));
    CHECK(mentions(painted_modifier_refusal(0, object, painted_id, "it is never repaired on its own"), "never repaired"));
    // It takes a modifier's settings, and nothing is refused for an ordinary part.
    CHECK_FALSE(volume_settings_refusal(0, painted_id, *painted));
    CHECK_FALSE(painted_modifier_refusal(0, object, host_id, "anything"));

    // A split to parts never runs on it: it shares a multi-shell host's mesh, but the list offers no Split for it.
    CHECK(mentions(split_refusal(0, object, SplitTarget::parts, painted_id, false, {}), host_text));
    // Deleting the host deletes it too: the delete names it.
    CHECK(painted_modifiers_on(object, host_id) == std::vector<int>{painted_id});
    CHECK(painted_modifiers_on(object, painted_id).empty());
    CHECK(painted_modifiers_on(object, 0).empty());
}

TEST_CASE("add_volume takes one type more than set_volume_type: painted_modifier", "[PartEdits][orcamcp]")
{
    CHECK(add_volume_type_names() == std::vector<std::string>{"part", "negative_volume", "modifier", "support_blocker", "support_enforcer",
                                                               "painted_modifier"});
    // The five names Change Type takes, in their order, and painted_modifier last: a Change Type menu never
    // adds a painted modifier, so volume_type_names and volume_type_from_name stay as the menu has them.
    CHECK(std::equal(volume_type_names().begin(), volume_type_names().end(), add_volume_type_names().begin()));
    CHECK(add_volume_type_names().back() == "painted_modifier");
    CHECK_FALSE(volume_type_from_name("painted_modifier"));
}

TEST_CASE("A painted modifier's volume row describes it, and its coverage comes only when asked", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object  = two_part_object(model);
    ModelVolume* host    = object.volumes[1];
    ModelVolume* painted = object.add_painted_modifier(*host);
    painted->painted_modifier_depth    = 1.5f;
    painted->config.set_key_value("wall_loops", new ConfigOptionInt(2));
    const int host_id = int(std::find(object.volumes.begin(), object.volumes.end(), host) - object.volumes.begin());
    const int pm_id   = int(std::find(object.volumes.begin(), object.volumes.end(), painted) - object.volumes.begin());

    const nlohmann::json rows = volume_rows_json(object);
    REQUIRE(rows.size() == 3);
    const nlohmann::json& row = rows[pm_id];
    CHECK(row["type"] == "painted_modifier");
    CHECK(row["host_volume_id"] == host_id);
    CHECK_THAT(row["depth_mm"].get<double>(), WithinAbs(1.5, 1e-5));
    CHECK(row["painted"] == false);
    CHECK(row["settings"] == nlohmann::json::array({"wall_loops"}));
    // The cheap row builds no selector: a fresh modifier's coverage comes only when the caller asks for it.
    CHECK_FALSE(row.contains("painted_facets"));
    CHECK_FALSE(row.contains("coverage_percent"));

    const nlohmann::json deep = volume_rows_json(object, true);
    CHECK(deep[pm_id]["painted_facets"] == 0); // painted nowhere: none of the host surface claimed
    CHECK_THAT(deep[pm_id]["coverage_percent"].get<double>(), WithinAbs(0., 1e-9));

    // A part's row carries none of these keys, with the flag or without.
    auto describes_nothing = [](const nlohmann::json& part_row) {
        for (const char* key : {"host_volume_id", "depth_mm", "painted", "settings", "painted_facets", "coverage_percent"})
            if (part_row.contains(key))
                return false;
        return true;
    };
    CHECK(describes_nothing(rows[0]));
    CHECK(describes_nothing(rows[host_id]));
    CHECK(describes_nothing(deep[0]));
    CHECK(describes_nothing(deep[host_id]));

    // Deleting one is the object list's own Delete: nothing refuses it.
    CHECK_FALSE(volume_delete_refusal(0, object, pm_id, {}));
}

TEST_CASE("A volume id names one of the object's volumes", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model);
    CHECK_FALSE(volume_id_error(0, object, 0));
    CHECK_FALSE(volume_id_error(0, object, 1));
    CHECK(mentions(volume_id_error(0, object, 2), "0 to 1"));
    CHECK(mentions(volume_id_error(0, object, -1), "0 to 1"));
}

TEST_CASE("A volume is reported by its box on instance 0, in plate millimetres", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model, Vec3d(100, 100, 0), 90.);
    // Turned 90 degrees about Z, the object's X runs along the plate's Y: part 1 sits at y 120..130.
    const nlohmann::json row = volume_row_json(object, 1);
    CHECK(row["volume_id"] == 1);
    CHECK(row["type"] == "part");
    CHECK_THAT(row["bounding_box"]["min"]["y"].get<double>(), WithinAbs(120., 1e-6));
    CHECK_THAT(row["bounding_box"]["max"]["y"].get<double>(), WithinAbs(130., 1e-6));
    CHECK_THAT(row["position"]["x"].get<double>(), WithinAbs(95., 1e-6));
    CHECK(volume_rows_json(object).size() == 2);
}

// ---- Cut objects ----

TEST_CASE("The pieces of one cut are kept together, and other objects are not", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& lower = two_part_object(model);
    ModelObject& upper = two_part_object(model);
    two_part_object(model);
    lower.cut_id.init();
    upper.cut_id.copy(lower.cut_id);
    CHECK(cut_siblings(model, 0) == std::vector<int>{0, 1});
    CHECK(cut_siblings(model, 1) == std::vector<int>{0, 1});
    CHECK(cut_siblings(model, 2).empty());
    CHECK(cut_refusal(1, {0, 1}, "its solid parts cannot be deleted").find("invalidate_cut_info") != std::string::npos);
}

// ---- split_object ----

TEST_CASE("A split to objects needs more than one piece", "[PartEdits][orcamcp]")
{
    Model model;
    CHECK_FALSE(splits_to_several_objects(one_part_object(model, its_make_cube(10., 10., 10.))));
    CHECK(splits_to_several_objects(one_part_object(model, mesh_fixtures::separate_cubes(2))));
    CHECK(splits_to_several_objects(two_part_object(model)));

    // One solid part and a modifier split into the part's shells (upstream 77dbd7dbdc counts model
    // parts only): the modifier is no piece, but it no longer keeps the object from splitting.
    ModelObject& shells_with_modifier = one_part_object(model, mesh_fixtures::separate_cubes(2));
    add_part(shells_with_modifier, cube_at(2., Vec3d(1., 1., 1.)), ModelVolumeType::PARAMETER_MODIFIER);
    CHECK(splits_to_several_objects(shells_with_modifier));
    CHECK_FALSE(split_refusal(3, shells_with_modifier, SplitTarget::objects, std::nullopt, false, {}));

    // With one shell the split still leaves one object, whatever else the object holds.
    ModelObject& cube_with_modifier = one_part_object(model, its_make_cube(10., 10., 10.));
    add_part(cube_with_modifier, cube_at(2., Vec3d(1., 1., 1.)), ModelVolumeType::PARAMETER_MODIFIER);
    CHECK_FALSE(splits_to_several_objects(cube_with_modifier));
    CHECK(mentions(split_refusal(4, cube_with_modifier, SplitTarget::objects, std::nullopt, false, {}), "one part with one shell"));
}

TEST_CASE("A split drops only a painted modifier no piece of its part holds", "[PartEdits][orcamcp]")
{
    const auto dropped = [](const ModelObject& o) { return painted_modifiers_dropped_by_split(split_volume_destinations(o), o); };
    Model model;
    // A 10 mm cube at the origin with a flat two-facet square beside it: ModelObject::split makes a
    // piece of the cube's shell only (the square's has fewer than 3 facets), so paint that lies on
    // the square reaches no piece. The cube holds facets 0..11, the square 12..13.
    ModelObject& object  = one_part_object(model, mesh_fixtures::cube_with(mesh_fixtures::flat_square()));
    ModelVolume* painted = object.add_painted_modifier(*object.volumes[0]);
    const int    painted_id = int(std::find(object.volumes.begin(), object.volumes.end(), painted) - object.volumes.begin());
    // The volumes a split carries: they stand in the object so the list below proves they never drop.
    add_part(object, cube_at(2., Vec3d(1., 1., 1.)), ModelVolumeType::PARAMETER_MODIFIER);
    add_part(object, cube_at(2., Vec3d(1., 1., 1.)), ModelVolumeType::NEGATIVE_VOLUME);
    add_part(object, cube_at(2., Vec3d(1., 1., 1.)), ModelVolumeType::SUPPORT_ENFORCER);

    auto paint = [](ModelVolume& volume, const std::vector<int>& facets) {
        TriangleSelector selector(volume.mesh());
        for (const int facet : facets)
            selector.set_facet(facet, EnforcerBlockerType(1));
        volume.painted_modifier_facets.set(selector);
    };

    // Painted nowhere: no piece holds any of its paint, so upstream copies it to none.
    CHECK(dropped(object) == std::vector<int>{painted_id});

    // Paint on the cube: its shell becomes a piece, and the modifier goes there.
    paint(*painted, {0});
    CHECK(dropped(object).empty());

    // Paint on the square only: the shell it belongs to gets no piece, so the modifier goes nowhere.
    paint(*painted, {12});
    CHECK(dropped(object) == std::vector<int>{painted_id});

    // A multi-part object gives the modifier the piece of its host part, whose mesh holds the paint.
    Model        pair_model;
    ModelObject& pair      = two_part_object(pair_model);
    ModelVolume* on_second = pair.add_painted_modifier(*pair.volumes[1]);
    CHECK(dropped(pair) ==
          std::vector<int>{int(std::find(pair.volumes.begin(), pair.volumes.end(), on_second) - pair.volumes.begin())}); // still unpainted
    paint(*on_second, {0});
    CHECK(dropped(pair).empty());
}

TEST_CASE("A split gives each modifier to the pieces it overlaps, however alike their names", "[PartEdits][orcamcp]")
{
    // Two 1 mm cubes, x 0..1 and 3..4, in one part; two modifiers of the same name and type, one
    // over each cube, and one away from both. Upstream's split gives each its own piece; the third
    // goes to the first piece.
    Model        model;
    ModelObject& object = one_part_object(model, mesh_fixtures::separate_cubes(2));
    for (const Vec3d& corner : {Vec3d(0.25, 0.25, 0.25), Vec3d(3.25, 0.25, 0.25), Vec3d(10., 10., 10.)})
        add_part(object, cube_at(0.5, corner), ModelVolumeType::PARAMETER_MODIFIER)->name = "Generic-Cube";

    const std::vector<std::vector<int>> destinations = split_volume_destinations(object);
    REQUIRE(destinations.size() == 4);
    CHECK(destinations[0].empty()); // the model part is the pieces themselves
    REQUIRE(destinations[1].size() == 1);
    REQUIRE(destinations[2].size() == 1);
    CHECK(destinations[1] != destinations[2]);
    CHECK(destinations[3] == std::vector<int>{0});
    CHECK(painted_modifiers_dropped_by_split(destinations, object).empty());
}

TEST_CASE("A split to parts splits the named volume, which needs several shells", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& shells = one_part_object(model, mesh_fixtures::separate_cubes(3));
    CHECK(split_volume_of(shells, std::nullopt) == 0);
    CHECK_FALSE(split_refusal(0, shells, SplitTarget::parts, std::nullopt, false, {}));

    // A multi-part object names the part, as the object list splits the selected part.
    ModelObject& pair = two_part_object(model);
    CHECK_FALSE(split_volume_of(pair, std::nullopt));
    CHECK(mentions(split_refusal(1, pair, SplitTarget::parts, std::nullopt, false, {}), "volume_id"));
    // Each of its parts is one shell: nothing to split.
    CHECK(mentions(split_refusal(1, pair, SplitTarget::parts, 1, false, {}), "one shell"));

    ModelObject& cube = one_part_object(model, its_make_cube(10., 10., 10.));
    CHECK(mentions(split_refusal(2, cube, SplitTarget::parts, std::nullopt, false, {}), "one shell"));
}

TEST_CASE("A split takes each argument only for the target it applies to", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& shells = one_part_object(model, mesh_fixtures::separate_cubes(2));
    // keep_height answers the floating-pieces prompt of a split to objects only.
    CHECK(mentions(split_refusal(0, shells, SplitTarget::parts, std::nullopt, /*keep_height_given=*/true, {}), "keep_height"));
    // A split to objects splits the whole object, as the object list's does.
    CHECK(mentions(split_refusal(0, shells, SplitTarget::objects, 0, false, {}), "volume_id"));
    CHECK_FALSE(split_refusal(0, shells, SplitTarget::objects, std::nullopt, true, {}));
}

// ---- set_volume_type ----

TEST_CASE("The last solid part keeps its type, and a text volume never becomes a support volume", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& pair = two_part_object(model);
    CHECK_FALSE(volume_type_change_refusal(0, pair, 1, ModelVolumeType::PARAMETER_MODIFIER, {}));
    pair.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    CHECK(mentions(volume_type_change_refusal(0, pair, 0, ModelVolumeType::NEGATIVE_VOLUME, {}), "last solid part"));
    // Back to a part is always allowed, and the same type changes nothing (not a refusal).
    CHECK_FALSE(volume_type_change_refusal(0, pair, 1, ModelVolumeType::MODEL_PART, {}));
    CHECK_FALSE(volume_type_change_refusal(0, pair, 0, ModelVolumeType::MODEL_PART, {}));

    pair.volumes[1]->text_configuration.emplace();
    CHECK(mentions(volume_type_change_refusal(0, pair, 1, ModelVolumeType::SUPPORT_BLOCKER, {}), "text"));
    CHECK(mentions(volume_type_change_refusal(0, pair, 1, ModelVolumeType::SUPPORT_ENFORCER, {}), "text"));
    CHECK_FALSE(volume_type_change_refusal(0, pair, 1, ModelVolumeType::NEGATIVE_VOLUME, {}));
}

// ---- delete_object with volume_id ----

TEST_CASE("The last solid part is not deleted, and a cut object's parts wait for invalidate_cut_info", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& pair = two_part_object(model);
    CHECK_FALSE(volume_delete_refusal(0, pair, 1, {}));
    pair.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    CHECK(mentions(volume_delete_refusal(0, pair, 0, {}), "delete_object without volume_id"));
    CHECK_FALSE(volume_delete_refusal(0, pair, 1, {}));

    ModelObject& cut = two_part_object(model);
    cut.cut_id.init();
    CHECK(mentions(volume_delete_refusal(1, cut, 1, {1, 2}), "invalidate_cut_info"));
    // A modifier of a cut object is deleted as any other.
    cut.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    CHECK_FALSE(volume_delete_refusal(1, cut, 1, {1, 2}));
}

TEST_CASE("Deleting down to one volume moves that volume's settings to the object", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& pair = two_part_object(model);
    pair.volumes[0]->config.set_key_value("wall_loops", new ConfigOptionInt(5));
    pair.volumes[1]->config.set_key_value("sparse_infill_density", new ConfigOptionPercent(40));
    CHECK(settings_moving_to_object(pair, 1) == std::vector<std::string>{"wall_loops"});
    CHECK(settings_moving_to_object(pair, 0) == std::vector<std::string>{"sparse_infill_density"});
    add_part(pair, cube_at(2., Vec3d(1, 1, 1)), ModelVolumeType::PARAMETER_MODIFIER);
    CHECK(settings_moving_to_object(pair, 1).empty()); // two volumes stay
}

// ---- Transforms of one volume ----

TEST_CASE("A part of a one-part object or of a cut is not transformed on its own", "[PartEdits][orcamcp]")
{
    Model model;
    CHECK(mentions(volume_transform_refusal(0, one_part_object(model, its_make_cube(10., 10., 10.)), 0, {}), "omit volume_id"));
    ModelObject& pair = two_part_object(model);
    CHECK_FALSE(volume_transform_refusal(1, pair, 1, {}));
    CHECK(mentions(volume_transform_refusal(1, pair, 1, {1, 2}), "invalidate_cut_info"));
    pair.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    CHECK_FALSE(volume_transform_refusal(1, pair, 1, {1, 2})); // a modifier of a cut object moves
}

TEST_CASE("A part moves along the plate's axes whatever the instance's rotation, and its sibling stays", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object      = two_part_object(model, Vec3d(100, 100, 0), 90.);
    const BoundingBoxf3 part = volume_world_box(object, 1);
    const BoundingBoxf3 other = volume_world_box(object, 0);
    translate_volume_in_plate_frame(object, 1, Vec3d(5., 0., 0.));
    check_vec(volume_world_box(object, 1).min, part.min + Vec3d(5., 0., 0.));
    check_vec(volume_world_box(object, 0).min, other.min);
}

TEST_CASE("A part turns about the plate's axis, about its own centre", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model, Vec3d(100, 100, 0), 90.);
    // A 10 x 10 x 20 part: turned 90 degrees about the plate's X, it lies 20 long along the plate's Y.
    object.volumes[1]->set_mesh(its_make_cube(10., 10., 20.));
    object.volumes[1]->set_offset(Vec3d(20., 0., 0.));
    const Vec3d centre = volume_world_box(object, 1).center();
    transform_volume_in_plate_frame(object, 1, Geometry::rotation_transform(Vec3d(Geometry::deg2rad(90.), 0., 0.)));
    const BoundingBoxf3 after = volume_world_box(object, 1);
    check_vec(after.center(), centre);
    CHECK_THAT(after.size().y(), WithinAbs(20., 1e-6));
    CHECK_THAT(after.size().z(), WithinAbs(10., 1e-6));
    check_vec(volume_world_box(object, 0).min, Vec3d(90., 100., 0.)); // the other part: turned instance, x -10..0
}

TEST_CASE("A part scales along the plate's axes about its own centre", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model, Vec3d(100, 100, 0), 90.);
    const Vec3d  centre = volume_world_box(object, 1).center();
    transform_volume_in_plate_frame(object, 1, Geometry::scale_transform(Vec3d(2., 1., 1.)));
    const BoundingBoxf3 after = volume_world_box(object, 1);
    check_vec(after.center(), centre);
    CHECK_THAT(after.size().x(), WithinAbs(20., 1e-6)); // the plate's X, the object's Y
    CHECK_THAT(after.size().y(), WithinAbs(10., 1e-6));
}

TEST_CASE("Every copy of the object shows a part's move in its own frame", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model);
    ModelInstance* turned = object.add_instance();
    turned->set_offset(Vec3d(200, 100, 0));
    turned->set_rotation(Vec3d(0., 0., Geometry::deg2rad(90.)));
    const BoundingBoxf3 on_turned = volume_world_box(object, 1, 1);
    translate_volume_in_plate_frame(object, 1, Vec3d(5., 0., 0.)); // the plate's X on instance 0
    // Instance 1 is turned 90 degrees: the object's X is its plate Y.
    check_vec(volume_world_box(object, 1, 1).min, on_turned.min + Vec3d(0., 5., 0.));
}

TEST_CASE("Moving the lowest part up drops the object back onto the bed, and a modifier's move does not", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model);
    object.volumes[1]->set_offset(Vec3d(0., 0., 5.)); // part 1 stands at z 5..15
    std::vector<double> before = instances_lowest_z(object);
    translate_volume_in_plate_frame(object, 0, Vec3d(0., 0., 10.)); // part 0 to z 10..20
    const std::vector<double> dropped = drop_after_volume_change(object, before, VolumeChange::move);
    CHECK_THAT(dropped[0], WithinAbs(5., 1e-6));
    CHECK_THAT(volume_world_box(object, 1).min.z(), WithinAbs(0., 1e-6));
    CHECK_THAT(volume_world_box(object, 0).min.z(), WithinAbs(5., 1e-6));

    // Modifiers are not what stands on the bed.
    ModelObject& with_modifier = two_part_object(model);
    with_modifier.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    before = instances_lowest_z(with_modifier);
    translate_volume_in_plate_frame(with_modifier, 1, Vec3d(0., 0., 30.));
    CHECK_THAT(drop_after_volume_change(with_modifier, before, VolumeChange::move)[0], WithinAbs(0., 1e-6));
    CHECK_THAT(volume_world_box(with_modifier, 1).min.z(), WithinAbs(30., 1e-6));
}

TEST_CASE("A sinking object stays sinking when a part moves, and auto_drop off keeps an object up", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& sinking = two_part_object(model, Vec3d(100, 100, -3));
    std::vector<double> before = instances_lowest_z(sinking);
    translate_volume_in_plate_frame(sinking, 0, Vec3d(0., 0., 1.));
    CHECK_THAT(drop_after_volume_change(sinking, before, VolumeChange::move)[0], WithinAbs(0., 1e-6));
    CHECK_THAT(instances_lowest_z(sinking)[0], WithinAbs(-3., 1e-6));

    ModelObject& held = two_part_object(model);
    held.auto_drop = false;
    before = instances_lowest_z(held);
    translate_volume_in_plate_frame(held, 0, Vec3d(0., 0., 4.));
    translate_volume_in_plate_frame(held, 1, Vec3d(0., 0., 4.));
    CHECK_THAT(drop_after_volume_change(held, before, VolumeChange::move)[0], WithinAbs(0., 1e-6));
    CHECK_THAT(instances_lowest_z(held)[0], WithinAbs(4., 1e-6));
}

TEST_CASE("A part turned off the bed comes back down, as the GUI drops a resting object", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model);
    object.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    object.volumes[0]->set_mesh(its_make_cube(10., 10., 20.)); // the only part, z 0..20
    const std::vector<double> before = instances_lowest_z(object);
    transform_volume_in_plate_frame(object, 0, Geometry::rotation_transform(Vec3d(Geometry::deg2rad(90.), 0., 0.)));
    // Lying down about its centre it spans z 5..15, then drops by 5.
    CHECK_THAT(drop_after_volume_change(object, before, VolumeChange::reshape)[0], WithinAbs(5., 1e-6));
    CHECK_THAT(volume_world_box(object, 0).min.z(), WithinAbs(0., 1e-6));
}

// ---- Settings on objects and parts ----

TEST_CASE("An object takes object and region settings, a part region settings only", "[PartEdits][orcamcp]")
{
    CHECK_FALSE(setting_key_refusal("wall_loops", SettingsHolder::object));
    CHECK_FALSE(setting_key_refusal("layer_height", SettingsHolder::object));
    CHECK_FALSE(setting_key_refusal("enable_support", SettingsHolder::object));
    CHECK_FALSE(setting_key_refusal("extruder", SettingsHolder::object));
    CHECK_FALSE(setting_key_refusal("wall_loops", SettingsHolder::part));
    CHECK_FALSE(setting_key_refusal("sparse_infill_density", SettingsHolder::part));

    CHECK(mentions(setting_key_refusal("layer_height", SettingsHolder::part), "omit volume_id"));
    CHECK(mentions(setting_key_refusal("extruder", SettingsHolder::part), "set_object_filament"));
    // Printer, filament and whole-print settings are never read per object or part.
    for (const char* key : {"nozzle_diameter", "nozzle_temperature", "skirt_loops"}) {
        INFO(key);
        CHECK(mentions(setting_key_refusal(key, SettingsHolder::object), "apply_config"));
        CHECK(mentions(setting_key_refusal(key, SettingsHolder::part), "apply_config"));
    }
}

TEST_CASE("A range spiral setting is taken by a height range only", "[PartEdits][orcamcp]")
{
    const std::string key = GENERATE("range_spiral_mode", "range_spiral_mode_smooth", "range_spiral_finishing_flow_ratio");
    INFO(key);
    CHECK(mentions(setting_key_refusal(key, SettingsHolder::object), "set_object_layer_range"));
    CHECK(mentions(setting_key_refusal(key, SettingsHolder::part), "set_object_layer_range"));
}

TEST_CASE("A negative volume, a blocker and an enforcer take no settings", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model);
    CHECK_FALSE(volume_settings_refusal(0, 1, *object.volumes[1]));
    object.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    CHECK_FALSE(volume_settings_refusal(0, 1, *object.volumes[1]));
    for (ModelVolumeType type : {ModelVolumeType::NEGATIVE_VOLUME, ModelVolumeType::SUPPORT_BLOCKER, ModelVolumeType::SUPPORT_ENFORCER}) {
        object.volumes[1]->set_type(type);
        CHECK(mentions(volume_settings_refusal(0, 1, *object.volumes[1]), "parts and modifiers"));
    }
}

// ---- assemble_objects and merge_parts ----

TEST_CASE("Assembling takes two or more objects, none of them part of a cut", "[PartEdits][orcamcp]")
{
    Model model;
    two_part_object(model);
    two_part_object(model);
    ModelObject& cut = two_part_object(model);
    CHECK_FALSE(assemble_refusal(model, {0, 1}));
    CHECK(mentions(assemble_refusal(model, {0}), "two or more"));
    CHECK(mentions(assemble_refusal(model, {0, 0}), "twice"));
    CHECK(mentions(assemble_refusal(model, {0, 7}), "7"));
    cut.cut_id.init();
    CHECK(mentions(assemble_refusal(model, {0, 2}), "invalidate_cut_info"));
}

TEST_CASE("Merging parts needs several volumes or several shells", "[PartEdits][orcamcp]")
{
    Model model;
    CHECK(mentions(merge_parts_refusal(0, one_part_object(model, its_make_cube(10., 10., 10.))), "one part"));
    CHECK_FALSE(merge_parts_refusal(1, one_part_object(model, mesh_fixtures::separate_cubes(2))));
    CHECK_FALSE(merge_parts_refusal(2, two_part_object(model)));
}

// ---- rename_object ----

TEST_CASE("A name is refused empty or with a character the object list refuses", "[PartEdits][orcamcp]")
{
    CHECK_FALSE(name_refusal("Bracket left"));
    CHECK(mentions(name_refusal(""), "empty"));
    for (const char* name : {"a/b", "a:b", "a*b", "a?b", "a\"b", "a<b", "a>b", "a|b", "a\\b"}) {
        INFO(name);
        CHECK(mentions(name_refusal(name), "not allowed"));
    }
}

// ---- add_volume's primitive: the object list moves the instance's transform into the volumes ----

// Adding a primitive part or modifier moves instance 0's rotation and scale into every volume
// (ObjectList::apply_object_instance_transfrom_to_all_volumes). Upstream then reset instance 0 alone and
// moved every instance by instance 0's offset: on 2026-09-28 a second copy of a 1.5x object jumped from
// (128, 112) to (256, 256), off the bed, and grew to 2.25x.
TEST_CASE("Moving the instance's transform into the volumes keeps every copy of the object where it was", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model, Vec3d(128, 144, 0), 30.);
    object.instances[0]->set_scaling_factor(Vec3d(1.5, 1.5, 1.5));
    ModelInstance* second = object.add_instance();
    second->set_offset(Vec3d(128, 80, 0));
    second->set_rotation(Vec3d(0., 0., Geometry::deg2rad(120.)));
    second->set_scaling_factor(Vec3d(1.5, 1.5, 1.5));
    std::vector<BoundingBoxf3> before;
    for (std::size_t i = 0; i < object.instances.size(); ++i)
        before.push_back(object.instance_bounding_box(i));

    Slic3r::GUI::bake_instance_transform_into_volumes(object, /*need_update_assemble_matrix=*/false);

    for (std::size_t i = 0; i < object.instances.size(); ++i) {
        INFO("instance " << i);
        check_vec(object.instance_bounding_box(i).min, before[i].min, 1e-4);
        check_vec(object.instance_bounding_box(i).max, before[i].max, 1e-4);
    }
    // Instance 0 keeps only its offset: its rotation and scale are in the volumes now.
    CHECK(object.instances[0]->get_matrix_no_offset().matrix().isApprox(Transform3d::Identity().matrix(), 1e-9));
    check_vec(object.instances[0]->get_offset(), Vec3d(128, 144, 0));
}

// ---- Round 2 (review): what reaches an edit, and what the object list holds ----

// A UI job (arrange, orient) finalizes through the objects it was started on: an edit that deletes one
// under it (cut_object's apply, the list's own delete) left it a freed ModelInstance.
TEST_CASE("An edit waits while an arrange or orient runs, naming the tool", "[PartEdits][orcamcp]")
{
    CHECK(mentions(edit_job_refusal(/*ui_job_running=*/true, "cut_object"), "cut_object"));
    CHECK(mentions(edit_job_refusal(true, "cut_object"), "get_slicing_status"));
    CHECK_FALSE(edit_job_refusal(false, "cut_object"));
}

// {"volume_id": null} on move_object dereferenced an empty value, and on delete_object deleted the whole
// object. A value given is read as what it is or refused, never as the whole object.
TEST_CASE("A volume_id given is a whole number 0 or more, never read as the whole object", "[PartEdits][orcamcp]")
{
    std::string error;
    CHECK_FALSE(read_volume_id(nlohmann::json::object(), error));
    CHECK(error.empty());
    CHECK(read_volume_id({{"volume_id", 2}}, error) == 2);
    CHECK(error.empty());
    // Every integer argument takes an exact whole number sent as text or 2.0 (parse_integer_param).
    CHECK(read_volume_id({{"volume_id", "2"}}, error) == 2);
    for (const nlohmann::json& bad : {nlohmann::json(nullptr), nlohmann::json("two"), nlohmann::json(1.5), nlohmann::json(-1),
                                      nlohmann::json::array({1})}) {
        INFO("volume_id " << bad.dump());
        error.clear();
        CHECK_FALSE(read_volume_id({{"volume_id", bad}}, error));
        CHECK(error.find("omit volume_id") != std::string::npos);
    }
}

TEST_CASE("A true or false argument given null, or as anything else, is refused rather than read as left out", "[PartEdits][orcamcp]")
{
    std::string error;
    CHECK_FALSE(read_flag(nlohmann::json::object(), "keep_height", error));
    CHECK(error.empty());
    CHECK(read_flag({{"keep_height", false}}, "keep_height", error) == false);
    for (const nlohmann::json& bad : {nlohmann::json(nullptr), nlohmann::json("maybe"), nlohmann::json(2)}) {
        INFO("keep_height " << bad.dump());
        error.clear();
        CHECK_FALSE(read_flag({{"keep_height", bad}}, "keep_height", error));
        CHECK(error.find("keep_height") != std::string::npos);
    }
}

TEST_CASE("A text argument given null, or as anything but text, is refused rather than read as left out", "[PartEdits][orcamcp]")
{
    std::string error;
    CHECK_FALSE(read_text(nlohmann::json::object(), "shape", error));
    CHECK(error.empty());
    CHECK(read_text({{"shape", "cube"}}, "shape", error) == std::string("cube"));
    for (const nlohmann::json& bad : {nlohmann::json(nullptr), nlohmann::json(3)}) {
        error.clear();
        CHECK_FALSE(read_text({{"shape", bad}}, "shape", error));
        CHECK(error.find("shape") != std::string::npos);
    }
}

// The object list hides a cut object's connectors, so its row of a volume is not the volume's index, and
// its own actions read the row two ways (set_volume_type maps it, split reads it as the index): a cut
// object's volumes are not retyped or split to parts on their own, as they are not moved or deleted.
TEST_CASE("A cut object's volumes keep their types and are not split to parts", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& cut = two_part_object(model);
    cut.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    cut.cut_id.init();
    CHECK(mentions(volume_type_change_refusal(0, cut, 1, ModelVolumeType::MODEL_PART, {0, 1}), "invalidate_cut_info"));
    CHECK(mentions(volume_type_change_refusal(0, cut, 0, ModelVolumeType::MODEL_PART, {0, 1}), "invalidate_cut_info"));

    ModelObject& shells = one_part_object(model, mesh_fixtures::separate_cubes(2));
    shells.cut_id.init();
    CHECK(mentions(split_refusal(1, shells, SplitTarget::parts, std::nullopt, false, {1, 2}), "invalidate_cut_info"));
}

TEST_CASE("The object list gives a volume a row of its own only in a multi-volume object, and never a cut object's connector",
          "[PartEdits][orcamcp]")
{
    Model model;
    CHECK_FALSE(volume_listed_in_object_list(one_part_object(model, its_make_cube(10., 10., 10.)), 0));
    ModelObject& pair = two_part_object(model);
    CHECK(volume_listed_in_object_list(pair, 0));
    CHECK(volume_listed_in_object_list(pair, 1));
    pair.cut_id.init();
    pair.volumes[1]->cut_info.is_connector = true;
    CHECK_FALSE(volume_listed_in_object_list(pair, 1));
    CHECK(volume_listed_in_object_list(pair, 0));
}

// The list keeps, per object index, which volume each of its rows stands for. Deleting an object left its
// map under its index, so the next object took it over: after deleting a cut object whose connectors were
// hidden, the list's Change Type on the object behind it retyped another volume, or none.
TEST_CASE("Deleting an object from the list drops its row map and moves the later objects' maps down", "[PartEdits][orcamcp]")
{
    std::map<int, std::map<int, int>> maps = {{0, {{0, 0}, {1, 2}}}, {1, {{0, 0}, {1, 1}}}, {3, {{0, 1}}}};
    Slic3r::GUI::erase_object_from_volume_maps(maps, 0);
    CHECK(maps == std::map<int, std::map<int, int>>{{0, {{0, 0}, {1, 1}}}, {2, {{0, 1}}}});
    Slic3r::GUI::erase_object_from_volume_maps(maps, 1); // an object with no map: the later ones still move
    CHECK(maps == std::map<int, std::map<int, int>>{{0, {{0, 0}, {1, 1}}}, {1, {{0, 1}}}});
}

TEST_CASE("Moving an object in the list moves its row map with it", "[PartEdits][orcamcp]")
{
    std::map<int, std::map<int, int>> maps = {{0, {{0, 0}}}, {1, {{0, 1}}}, {2, {{0, 2}}}};
    Slic3r::GUI::move_object_in_volume_maps(maps, 0, 2);
    CHECK(maps == std::map<int, std::map<int, int>>{{0, {{0, 1}}}, {1, {{0, 2}}}, {2, {{0, 0}}}});
    Slic3r::GUI::move_object_in_volume_maps(maps, 2, 0);
    CHECK(maps == std::map<int, std::map<int, int>>{{0, {{0, 0}}}, {1, {{0, 1}}}, {2, {{0, 2}}}});
}

// The Assemble view places each copy by its assemble transform; the bake gave every copy's instance its
// share of the change but only instance 0's assemble transform, so the view applied instance 0's rotation
// and scale twice to the others.
TEST_CASE("Moving the instance's transform into the volumes keeps every copy where the Assemble view shows it", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model, Vec3d(128, 144, 0), 30.);
    object.instances[0]->set_scaling_factor(Vec3d(1.5, 1.5, 1.5));
    ModelInstance* second = object.add_instance();
    second->set_offset(Vec3d(128, 80, 0));
    second->set_rotation(Vec3d(0., 0., Geometry::deg2rad(120.)));
    second->set_scaling_factor(Vec3d(1.5, 1.5, 1.5));
    for (ModelInstance* instance : object.instances)
        instance->set_assemble_transformation(instance->get_transformation());
    const auto assembled_box = [&object](std::size_t i) {
        BoundingBoxf3 box;
        for (const ModelVolume* volume : object.volumes)
            box.merge(volume->mesh().transformed_bounding_box(object.instances[i]->get_assemble_transformation().get_matrix() *
                                                               volume->get_matrix()));
        return box;
    };
    std::vector<BoundingBoxf3> before;
    for (std::size_t i = 0; i < object.instances.size(); ++i)
        before.push_back(assembled_box(i));

    Slic3r::GUI::bake_instance_transform_into_volumes(object, /*need_update_assemble_matrix=*/true);

    for (std::size_t i = 0; i < object.instances.size(); ++i) {
        INFO("instance " << i);
        check_vec(assembled_box(i).min, before[i].min, 1e-4);
        check_vec(assembled_box(i).max, before[i].max, 1e-4);
    }
}

// The object list's Load... records its undo step before it reads the file, so a file it cannot read
// left an undo step that changed nothing. add_volume reads the file first and refuses it.
TEST_CASE("A model file add_volume cannot read is refused before anything changes", "[PartEdits][orcamcp]")
{
    const std::string dir = std::string(TEST_DATA_DIR);
    const std::optional<std::string> good = model_file_load_error(dir + "/20mm_cube.obj", {});
    INFO(good.value_or(""));
    CHECK_FALSE(good);

    const boost::filesystem::path empty = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("empty-%%%%.stl");
    { std::ofstream(empty.string()); }
    CHECK(mentions(model_file_load_error(empty.string(), {}), "could not read"));
    boost::filesystem::remove(empty);

    const boost::filesystem::path text = boost::filesystem::temp_directory_path() / boost::filesystem::unique_path("notes-%%%%.txt");
    { std::ofstream(text.string()) << "not a model"; }
    CHECK(mentions(model_file_load_error(text.string(), {}), "could not read"));
    boost::filesystem::remove(text);
}

// ---- drop_to_bed ----

TEST_CASE("Drop takes a lowest point off the bed by more than a thousandth of a millimetre, above or below", "[PartEdits][orcamcp]")
{
    CHECK(can_drop_to_bed(5.));
    CHECK(can_drop_to_bed(-5.));
    CHECK_FALSE(can_drop_to_bed(0.));
    CHECK_FALSE(can_drop_to_bed(0.0005));
    CHECK_FALSE(can_drop_to_bed(-0.0005));
}

TEST_CASE("A floating object drops to Z=0 and a sinking one is lifted, whatever its auto drop", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& floating = two_part_object(model, Vec3d(100, 100, 7));
    const double min_z    = instances_drop_min_z(floating, {0});
    CHECK_THAT(min_z, WithinAbs(7., 1e-6));
    drop_instances_to_bed(floating, {0}, min_z);
    CHECK_THAT(instances_lowest_z(floating)[0], WithinAbs(0., 1e-6));

    ModelObject& sinking = two_part_object(model, Vec3d(100, 100, -3));
    sinking.auto_drop    = false;
    const double sunk    = instances_drop_min_z(sinking, {0});
    CHECK_THAT(sunk, WithinAbs(-3., 1e-6));
    drop_instances_to_bed(sinking, {0}, sunk);
    CHECK_THAT(instances_lowest_z(sinking)[0], WithinAbs(0., 1e-6));

    ModelObject& resting = two_part_object(model, Vec3d(100, 100, 0.0005));
    CHECK_FALSE(can_drop_to_bed(instances_drop_min_z(resting, {0})));
}

TEST_CASE("The whole object drops by its lowest instance, then a floating instance comes down unless auto drop is off", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model, Vec3d(100, 100, -2));
    object.add_instance()->set_offset(Vec3d(200, 100, 4));
    const double min_z = instances_drop_min_z(object, {0, 1});
    CHECK_THAT(min_z, WithinAbs(-2., 1e-6));
    const std::vector<double> changes = drop_instances_to_bed(object, {0, 1}, min_z);
    CHECK_THAT(instances_lowest_z(object)[0], WithinAbs(0., 1e-6));
    CHECK_THAT(instances_lowest_z(object)[1], WithinAbs(0., 1e-6));
    CHECK_THAT(changes[0], WithinAbs(2., 1e-6));
    CHECK_THAT(changes[1], WithinAbs(-4., 1e-6));

    ModelObject& held = two_part_object(model, Vec3d(100, 100, -2));
    held.add_instance()->set_offset(Vec3d(200, 100, 4));
    held.auto_drop = false;
    drop_instances_to_bed(held, {0, 1}, instances_drop_min_z(held, {0, 1}));
    CHECK_THAT(instances_lowest_z(held)[0], WithinAbs(0., 1e-6));
    CHECK_THAT(instances_lowest_z(held)[1], WithinAbs(6., 1e-6));
}

TEST_CASE("A drop of one instance moves that instance only", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model, Vec3d(100, 100, 5));
    object.add_instance()->set_offset(Vec3d(200, 100, 8));
    object.auto_drop = false;
    drop_instances_to_bed(object, {1}, instances_drop_min_z(object, {1}));
    CHECK_THAT(instances_lowest_z(object)[0], WithinAbs(5., 1e-6));
    CHECK_THAT(instances_lowest_z(object)[1], WithinAbs(0., 1e-6));
}

TEST_CASE("A modifier below the parts does not change an instance's lowest point, and a volume's drop reads its own", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& object = two_part_object(model);
    object.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    object.volumes[1]->set_offset(Vec3d(0., 0., -6.));
    CHECK_THAT(instances_drop_min_z(object, {0}), WithinAbs(0., 1e-6));
    CHECK_THAT(volume_drop_min_z(object, 1), WithinAbs(-6., 1e-6));

    // A raised part drops within the object; a modifier's drop leaves the object where it is.
    ModelObject& raised = two_part_object(model);
    raised.volumes[1]->set_offset(Vec3d(0., 0., 5.));
    const double part_min = volume_drop_min_z(raised, 1);
    CHECK_THAT(part_min, WithinAbs(5., 1e-6));
    const std::vector<double> before = instances_lowest_z(raised);
    translate_volume_in_plate_frame(raised, 1, Vec3d(0., 0., -part_min));
    drop_after_volume_change(raised, before, VolumeChange::move);
    CHECK_THAT(volume_world_box(raised, 1).min.z(), WithinAbs(0., 1e-6));

    // A modifier dropped to Z=0 does not move the parts; the object's own drop that follows any volume move then
    // brings a floating instance down, the modifier with it.
    ModelObject& floating = two_part_object(model, Vec3d(100, 100, 3));
    floating.volumes[1]->set_type(ModelVolumeType::PARAMETER_MODIFIER);
    floating.volumes[1]->set_offset(Vec3d(0., 0., -6.));
    CHECK_THAT(instances_lowest_z(floating)[0], WithinAbs(3., 1e-6));
    const double modifier_min = volume_drop_min_z(floating, 1);
    CHECK_THAT(modifier_min, WithinAbs(-3., 1e-6));
    const std::vector<double> lowest_before = instances_lowest_z(floating);
    translate_volume_in_plate_frame(floating, 1, Vec3d(0., 0., -modifier_min));
    CHECK_THAT(volume_world_box(floating, 1).min.z(), WithinAbs(0., 1e-6));
    CHECK_THAT(instances_lowest_z(floating)[0], WithinAbs(3., 1e-6)); // without the follow-up drop it floats
    drop_after_volume_change(floating, lowest_before, VolumeChange::move);
    CHECK_THAT(instances_lowest_z(floating)[0], WithinAbs(0., 1e-6));
    CHECK_THAT(volume_world_box(floating, 1).min.z(), WithinAbs(-3., 1e-6));
}

TEST_CASE("A drop is refused for a volume with an instance, a one-volume object, a cut's part and a missing instance", "[PartEdits][orcamcp]")
{
    Model        model;
    ModelObject& pair = two_part_object(model);
    CHECK(mentions(drop_refusal(0, pair, 1, 0, {}), "not both"));
    CHECK_FALSE(drop_refusal(0, pair, 1, std::nullopt, {}));
    CHECK_FALSE(drop_refusal(0, pair, std::nullopt, 0, {}));
    CHECK_FALSE(drop_refusal(0, pair, std::nullopt, std::nullopt, {}));
    CHECK(drop_refusal(0, pair, std::nullopt, 3, {}).has_value());

    ModelObject& one = one_part_object(model, its_make_cube(10., 10., 10.));
    CHECK(mentions(drop_refusal(1, one, 0, std::nullopt, {}), "one volume"));
    CHECK(mentions(drop_refusal(0, pair, 0, std::nullopt, {0, 5}), "cut"));
}

TEST_CASE("a cube's size is x, y, z in that order", "[PartEdits][orcamcp]")
{
    const PrimitiveSize size = primitive_size_values("cube", {{"z", 30}, {"x", 10}, {"y", 20}});
    CHECK(size.refusal.empty());
    CHECK(size.values == std::vector<double>{10., 20., 30.});
}

TEST_CASE("a torus's size is inner then tube diameter", "[PartEdits][orcamcp]")
{
    const PrimitiveSize size = primitive_size_values("torus", {{"tube_diameter", 4}, {"inner_diameter", 15}});
    CHECK(size.refusal.empty());
    CHECK(size.values == std::vector<double>{15., 4.});
    CHECK(primitive_size_values("disc", {{"height", 1}, {"diameter", 30}}).values == std::vector<double>{30., 1.});
    CHECK(primitive_size_values("sphere", {{"diameter", 12}}).values == std::vector<double>{12.});
}

TEST_CASE("a field of another shape is refused", "[PartEdits][orcamcp]")
{
    const PrimitiveSize size = primitive_size_values("cube", {{"diameter", 10}});
    CHECK(mentions(size.refusal, "x, y, z"));
    CHECK(size.values.empty());
}

TEST_CASE("a missing field is refused", "[PartEdits][orcamcp]")
{
    const PrimitiveSize size = primitive_size_values("cylinder", {{"diameter", 10}});
    CHECK(mentions(size.refusal, "height"));
    CHECK(size.values.empty());
    CHECK(!primitive_size_values("cube", nlohmann::json::array()).refusal.empty());
}

TEST_CASE("a size of 0 or 2000 is refused", "[PartEdits][orcamcp]")
{
    CHECK(mentions(primitive_size_values("sphere", {{"diameter", 0}}).refusal, "diameter"));
    CHECK(!primitive_size_values("sphere", {{"diameter", 2000}}).refusal.empty());
    CHECK(!primitive_size_values("sphere", {{"diameter", -1}}).refusal.empty());
    CHECK(!primitive_size_values("sphere", {{"diameter", "10"}}).refusal.empty());
    CHECK(primitive_size_values("sphere", {{"diameter", 1000}}).refusal.empty());
}

TEST_CASE("a size that is not an object is refused", "[PartEdits][orcamcp]")
{
    const PrimitiveSize size = primitive_size_values("cube", nlohmann::json(nullptr));
    CHECK(mentions(size.refusal, "size must be an object"));
    CHECK(size.values.empty());
}
