#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "slic3r/GUI/OrcaMCP/OrcaMCPSliceEstimate.hpp"
#include "fff_print/test_helpers.hpp"
#include "mcp_slice_fixtures.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/Slicing.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <vector>

// get_print_estimate's arithmetic: the volume the slicer reports per extruder turned into the
// length, weight and cost an agent asks for. Mirrors DoExport::update_print_estimated_stats, which
// is what the G-code's own "total filament used" comments are computed from - the numbers here are
// the ones a caller compares against those comments.

using namespace Slic3r::GUI::OrcaMCP;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

// 1.75 mm filament, PETG-ish density and price.
const std::vector<float> k_diameters = {1.75f, 1.75f};
const std::vector<float> k_densities = {1.27f, 1.24f};
const std::vector<float> k_costs     = {24.99f, 19.99f};

double expected_length_mm(double volume_mm3, double diameter_mm)
{
    return volume_mm3 / (M_PI * (diameter_mm * 0.5) * (diameter_mm * 0.5));
}

} // namespace

TEST_CASE("A plate's estimated print time is its normal-mode time", "[orcamcp][estimate]")
{
    // get_print_estimate's estimated_time_seconds and send_to_printer's calibration gate read the same
    // number: the normal mode, never the silent one.
    Slic3r::PrintEstimatedStatistics statistics;
    statistics.modes[static_cast<size_t>(Slic3r::PrintEstimatedStatistics::ETimeMode::Normal)].time  = 5400.0f;
    statistics.modes[static_cast<size_t>(Slic3r::PrintEstimatedStatistics::ETimeMode::Stealth)].time = 7200.0f;
    CHECK_THAT(normal_mode_print_time_s(statistics), WithinAbs(5400.0, 1e-9));
}

TEST_CASE("compute_slice_estimate matches the G-code's own filament numbers", "[orcamcp][estimate]")
{
    // 13.71 g of PETG at 1.27 g/cm3 is 10795 mm3, the shape of the print that exposed this bug.
    const std::map<size_t, double> volumes = {{0, 10795.3}};

    const SliceEstimate estimate = compute_slice_estimate(volumes, k_diameters, k_densities, k_costs);

    REQUIRE(estimate.per_filament.size() == 1);
    CHECK(estimate.per_filament[0].filament_id == 0);
    CHECK_THAT(estimate.volume_mm3, WithinRel(10795.3, 1e-9));
    REQUIRE(estimate.weight_g.has_value());
    CHECK_THAT(*estimate.weight_g, WithinRel(13.71, 1e-3));
    REQUIRE(estimate.length_mm.has_value());
    CHECK_THAT(*estimate.length_mm, WithinRel(expected_length_mm(10795.3, 1.75), 1e-9));
    REQUIRE(estimate.cost.has_value());
    CHECK_THAT(*estimate.cost, WithinRel(13.71 * 24.99 * 0.001, 1e-3));
}

TEST_CASE("compute_slice_estimate totals every filament it was given", "[orcamcp][estimate]")
{
    const std::map<size_t, double> volumes = {{0, 1000.0}, {1, 2500.0}};

    const SliceEstimate estimate = compute_slice_estimate(volumes, k_diameters, k_densities, k_costs);

    REQUIRE(estimate.per_filament.size() == 2);
    CHECK(estimate.per_filament[1].filament_id == 1);
    CHECK_THAT(estimate.volume_mm3, WithinRel(3500.0, 1e-9));
    REQUIRE(estimate.weight_g.has_value());
    CHECK_THAT(*estimate.weight_g, WithinRel(1000.0 * 1.27 * 0.001 + 2500.0 * 1.24 * 0.001, 1e-6));
    REQUIRE(estimate.per_filament[0].weight_g.has_value());
    CHECK_THAT(*estimate.per_filament[0].weight_g, WithinRel(1.27, 1e-6));
}

TEST_CASE("compute_slice_estimate reports unknown properties as unknown, not zero", "[orcamcp][estimate]")
{
    const std::map<size_t, double> volumes = {{0, 1000.0}, {1, 2000.0}};

    SECTION("a filament past the end of the property vectors")
    {
        const SliceEstimate estimate = compute_slice_estimate(volumes, {1.75f}, {1.27f}, {24.99f});

        REQUIRE(estimate.per_filament.size() == 2);
        CHECK(estimate.per_filament[0].weight_g.has_value());
        CHECK_FALSE(estimate.per_filament[1].weight_g.has_value());
        CHECK_FALSE(estimate.per_filament[1].length_mm.has_value());
        // One unknown filament makes the totals unknown rather than short.
        CHECK_FALSE(estimate.weight_g.has_value());
        CHECK_FALSE(estimate.length_mm.has_value());
        CHECK_FALSE(estimate.cost.has_value());
        // The volume is always known: it comes from the result itself.
        CHECK_THAT(estimate.volume_mm3, WithinRel(3000.0, 1e-9));
    }

    SECTION("a zero or nonsense diameter/density")
    {
        const SliceEstimate estimate =
            compute_slice_estimate(volumes, {0.0f, 1.75f}, {-1.0f, 1.24f}, {24.99f, 19.99f});

        CHECK_FALSE(estimate.per_filament[0].length_mm.has_value());
        CHECK_FALSE(estimate.per_filament[0].weight_g.has_value());
        CHECK_FALSE(estimate.per_filament[0].cost.has_value());
        CHECK(estimate.per_filament[1].weight_g.has_value());
        CHECK_FALSE(estimate.weight_g.has_value());
    }

    SECTION("a known density but no cost still gives a weight")
    {
        const SliceEstimate estimate = compute_slice_estimate({{0, 1000.0}}, k_diameters, k_densities, {});

        REQUIRE(estimate.per_filament.size() == 1);
        CHECK(estimate.per_filament[0].weight_g.has_value());
        CHECK_FALSE(estimate.per_filament[0].cost.has_value());
        CHECK(estimate.weight_g.has_value());
        CHECK_FALSE(estimate.cost.has_value());
    }
}

TEST_CASE("compute_slice_estimate on an empty result", "[orcamcp][estimate]")
{
    const SliceEstimate estimate = compute_slice_estimate({}, k_diameters, k_densities, k_costs);

    CHECK(estimate.per_filament.empty());
    CHECK(estimate.volume_mm3 == 0.0);
    REQUIRE(estimate.weight_g.has_value());
    CHECK(*estimate.weight_g == 0.0);
}

// get_print_estimate's layer counts. It used to report the tallest object's total_layer_count(),
// which is layer_count() + support_layer_count() -- two counts of mostly the same heights added
// together (Print.hpp says as much: "not supposed to be compared"), so a 99 mm figurine at 0.12 mm
// came back as 1567 layers instead of about 825. The G-code counts distinct print heights instead.

TEST_CASE("count_distinct_heights merges heights closer than EPSILON", "[orcamcp][estimate]")
{
    CHECK(count_distinct_heights({}) == 0);
    CHECK(count_distinct_heights({0.2, 0.4, 0.6}) == 3);
    CHECK(count_distinct_heights({0.6, 0.2, 0.4, 0.2, 0.4}) == 3);        // duplicates, any order
    CHECK(count_distinct_heights({0.2, 0.2 + EPSILON / 10., 0.4}) == 2); // numerically equal
    CHECK(count_distinct_heights({0.2, 0.2 + 3 * EPSILON, 0.4}) == 3);   // genuinely different
}

namespace {

using mcp_test::supported_cap;

// The count the G-code itself states in its header, "; total layers count = N".
int gcode_layer_count(const std::string& gcode)
{
    std::smatch match;
    static const std::regex k_line("; total layers count = ([0-9]+)");
    return std::regex_search(gcode, match, k_line) ? std::stoi(match[1]) : -1;
}

} // namespace

TEST_CASE("printed layers are the G-code's layer count, not object plus support", "[orcamcp][estimate]")
{
    const bool independent = GENERATE(false, true);
    DYNAMIC_SECTION("independent_support_layer_height " << independent)
    {
        // 12 mm at 0.2 mm, first layer 0.2 mm: 60 object layers.
        Slic3r::Print print;
        Slic3r::Model model;
        Slic3r::Test::init_print({supported_cap()}, print, model, {
            {"enable_support", 1},
            {"layer_height", 0.2},
            {"initial_layer_print_height", 0.2},
            {"independent_support_layer_height", independent ? 1 : 0},
        });
        Slic3r::GCodeProcessorResult result;
        const std::string gcode = Slic3r::Test::gcode(print, &result);
        REQUIRE(print.objects().front()->support_layer_count() > 0);

        const LayerCounts counts = count_print_layers(print, result.moves);
        CHECK(counts.object == 60);
        CHECK(counts.support > 0);
        CHECK(int(counts.printed) == gcode_layer_count(gcode));
        // Distinct heights: never fewer than the object's own, never the doubled sum.
        CHECK(counts.printed >= counts.object);
        CHECK(counts.printed < counts.object + counts.support);
        if (!independent)
            CHECK(counts.printed == counts.object);  // support shares the object's heights
    }
}

TEST_CASE("printed layers of a by-object print add up every object and instance", "[orcamcp][estimate]")
{
    // Two 5 mm cubes at 0.25 mm, printed one after the other: 20 layers each, 40 in the G-code.
    Slic3r::Print print;
    Slic3r::Model model;
    Slic3r::Test::init_print({Slic3r::Test::cube(5), Slic3r::Test::cube(5)}, print, model, {
        {"print_sequence", "by object"},
        {"layer_height", 0.25},
        {"initial_layer_print_height", 0.25},
    });
    Slic3r::GCodeProcessorResult result;
    const std::string gcode = Slic3r::Test::gcode(print, &result);

    const LayerCounts counts = count_print_layers(print, result.moves);
    CHECK(counts.object == 40);
    CHECK(counts.support == 0);
    CHECK(counts.printed == 40);
    CHECK(int(counts.printed) == gcode_layer_count(gcode));
}

namespace {

// A move as the processor stores it: where it ends, on 0-based layer `layer_id`, in file order.
Slic3r::GCodeProcessorResult::MoveVertex move_on_layer(unsigned layer_id, double x)
{
    Slic3r::GCodeProcessorResult::MoveVertex move;
    move.layer_id       = layer_id;
    move.position       = Slic3r::Vec3f(float(x), 0.f, 0.2f * float(layer_id + 1));
    move.type           = Slic3r::EMoveType::Extrude;
    move.extrusion_role = Slic3r::erExternalPerimeter;
    return move;
}

} // namespace

TEST_CASE("printed_layer_count counts the layers the moves change to", "[orcamcp][estimate]")
{
    // Three moves on each of layers 1..5: the file changed layer five times over, layer 0 absent.
    std::vector<Slic3r::GCodeProcessorResult::MoveVertex> moves;
    for (unsigned layer = 1; layer <= 5; ++layer)
        for (double x : {0., 10., 20.})
            moves.push_back(move_on_layer(layer, x));
    CHECK(printed_layer_count(moves) == 5);
}

TEST_CASE("printed_layer_count counts moves that never change layer as the one layer they are on", "[orcamcp][estimate]")
{
    std::vector<Slic3r::GCodeProcessorResult::MoveVertex> moves;
    for (double x : {0., 10., 20., 30.})
        moves.push_back(move_on_layer(2, x));
    CHECK(printed_layer_count(moves) == 1);
}

TEST_CASE("printed_layer_count of no moves is zero", "[orcamcp][estimate]")
{
    CHECK(printed_layer_count({}) == 0);
}

// apply_adaptive_layer_height's estimated_layer_count: the layers the new profile is cut into.
// generate_object_layers asserts a non-empty profile, and with precise Z reads the last of its
// layers, so a profile with nothing to cut must be caught before it gets there.

namespace {

Slic3r::SlicingParameters cube_slicing_parameters(Slic3r::Model& model, double size)
{
    Slic3r::ModelObject* object = model.add_object();
    object->add_volume(Slic3r::TriangleMesh(Slic3r::its_make_cube(size, size, size)));
    object->add_instance();
    Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({{"layer_height", 0.2}, {"initial_layer_print_height", 0.2}});
    return Slic3r::PrintObject::slicing_parameters(config, *object, float(size), Slic3r::Vec3d::Ones());
}

} // namespace

TEST_CASE("an adaptive profile's layers are counted as the slicer cuts them", "[orcamcp][estimate]")
{
    // 10 mm at a constant 0.2 mm, first layer 0.2 mm: 50 layers, with or without precise Z.
    Slic3r::Model model;
    const Slic3r::SlicingParameters params = cube_slicing_parameters(model, 10.0);
    const std::vector<double> constant = {0.0, 0.2, 10.0, 0.2};
    CHECK(count_profile_layers(params, constant, false) == std::optional<size_t>(50));
    CHECK(count_profile_layers(params, constant, true) == std::optional<size_t>(50));
}

TEST_CASE("apply_adaptive_layer_height's quality runs from fastest at 0 to finest at 1", "[orcamcp][estimate]")
{
    // Orca's quality_factor runs the other way (0 finest, the GUI's "Quality / Speed" slider), and the
    // tool passed quality through unchanged: quality 1 sliced 147 layers, quality 0 324 (2026-12-18).
    CHECK(adaptive_quality_factor(1.0f) == 0.0f);
    CHECK(adaptive_quality_factor(0.0f) == 1.0f);
    CHECK(adaptive_quality_factor(0.25f) == 0.75f);
    CHECK(adaptive_quality_factor(2.0f) == 0.0f);
    CHECK(adaptive_quality_factor(-1.0f) == 1.0f);

    // On a sphere, whose slope changes with height, a higher quality cuts more layers.
    Slic3r::Model model;
    Slic3r::ModelObject* sphere = model.add_object();
    sphere->add_volume(Slic3r::TriangleMesh(Slic3r::its_make_sphere(10.0, 2.0 * PI / 64.0)));
    sphere->add_instance();
    sphere->ensure_on_bed();
    Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({{"layer_height", 0.2}, {"initial_layer_print_height", 0.2}});
    const Slic3r::SlicingParameters params =
        Slic3r::PrintObject::slicing_parameters(config, *sphere, float(sphere->max_z()), Slic3r::Vec3d::Ones());
    const auto layers = [&](float quality) {
        return count_profile_layers(params, Slic3r::layer_height_profile_adaptive(params, *sphere, adaptive_quality_factor(quality)), false)
            .value_or(0);
    };
    const size_t fastest = layers(0.0f), middle = layers(0.5f), finest = layers(1.0f);
    CHECK(fastest < middle);
    CHECK(middle < finest);
}

TEST_CASE("an adaptive profile with nothing to cut has no layer count", "[orcamcp][estimate]")
{
    Slic3r::Model model;
    const Slic3r::SlicingParameters params = cube_slicing_parameters(model, 10.0);
    CHECK_FALSE(count_profile_layers(params, {}, false).has_value());
    CHECK_FALSE(count_profile_layers(params, {}, true).has_value());
    CHECK_FALSE(count_profile_layers(params, {0.0, 0.2}, true).has_value());
}

TEST_CASE("the estimate's layer fields keep layer_count an integer", "[orcamcp][estimate]")
{
    // layer_count was always an integer; it stays one, now the printed count, 0 when there is none.
    const nlohmann::json sliced = layer_counts_json(LayerCounts{350, 350, 299});
    CHECK(sliced["printed_layers"] == 350);
    CHECK(sliced["object_layers"] == 350);
    CHECK(sliced["support_layers"] == 299);
    CHECK(sliced["layer_count"] == 350);

    const nlohmann::json unsliced = layer_counts_json(std::nullopt);
    CHECK(unsliced["printed_layers"].is_null());
    CHECK(unsliced["object_layers"].is_null());
    CHECK(unsliced["support_layers"].is_null());
    CHECK(unsliced["layer_count"].is_number_integer());
    CHECK(unsliced["layer_count"] == 0);
}

// ==================== time_by_feature ====================
//
// An estimate that moved from 17h20m to 17h32m could not be explained: the tool had no breakdown.
// time_by_feature splits the total by feature, from the per-move times the preview legend sums, and
// its parts add up to the total, so two slices compare key by key.

namespace {

using Slic3r::EMoveType;
using Move = Slic3r::GCodeProcessorResult::MoveVertex;
constexpr auto k_normal  = Slic3r::PrintEstimatedStatistics::ETimeMode::Normal;
constexpr auto k_stealth = Slic3r::PrintEstimatedStatistics::ETimeMode::Stealth;

Move move(EMoveType type, Slic3r::ExtrusionRole role, float normal_s, float stealth_s = 0.0f)
{
    Move m;
    m.type           = type;
    m.extrusion_role = role;
    m.time           = {normal_s, stealth_s};
    return m;
}

Move extrusion(Slic3r::ExtrusionRole role, float seconds) { return move(EMoveType::Extrude, role, seconds); }

const std::vector<std::string> k_feature_keys = {"outer_wall", "inner_wall",   "overhang_wall", "gap_fill", "infill", "ironing",
                                                 "support",    "support_interface", "brim",    "skirt",    "prime_tower",
                                                 "travel",     "tool_changes", "other",         "unattributed"};

} // namespace

TEST_CASE("time_by_feature names every feature, at zero when a plate has none of it", "[orcamcp][estimate]")
{
    const nlohmann::json     json = time_by_feature_json(compute_time_by_feature({}, k_normal, /*total_seconds=*/0.0));
    std::vector<std::string> keys;
    for (const auto& [key, seconds] : json.items()) {
        keys.push_back(key);
        CHECK_THAT(seconds.get<double>(), WithinAbs(0.0, 1e-12));
    }
    std::vector<std::string> expected = k_feature_keys;
    std::sort(expected.begin(), expected.end());
    CHECK(keys == expected);
}

TEST_CASE("the walls are split into outer, inner, overhang and gap fill", "[orcamcp][estimate]")
{
    const std::vector<Move> moves = {extrusion(Slic3r::erExternalPerimeter, 10.0f), extrusion(Slic3r::erPerimeter, 20.0f),
                                     extrusion(Slic3r::erOverhangPerimeter, 3.0f), extrusion(Slic3r::erGapFill, 1.0f)};
    const auto              times = compute_time_by_feature(moves, k_normal, 34.0);
    CHECK_THAT(times.at(TimeFeature::outer_wall), WithinRel(10.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::inner_wall), WithinRel(20.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::overhang_wall), WithinRel(3.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::gap_fill), WithinRel(1.0, 1e-6));
}

TEST_CASE("sparse, solid, surface and bridge time count as infill, ironing on its own", "[orcamcp][estimate]")
{
    const std::vector<Move> moves = {extrusion(Slic3r::erInternalInfill, 1.0f), extrusion(Slic3r::erSolidInfill, 1.0f),
                                     extrusion(Slic3r::erTopSolidInfill, 1.0f), extrusion(Slic3r::erBottomSurface, 1.0f),
                                     extrusion(Slic3r::erBridgeInfill, 1.0f),   extrusion(Slic3r::erInternalBridgeInfill, 1.0f),
                                     extrusion(Slic3r::erIroning, 60.0f)};
    const auto times = compute_time_by_feature(moves, k_normal, 66.0);
    CHECK_THAT(times.at(TimeFeature::infill), WithinRel(6.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::ironing), WithinRel(60.0, 1e-6));
}

TEST_CASE("support, its interface, the prime tower, brim and skirt each have their own time", "[orcamcp][estimate]")
{
    const std::vector<Move> moves = {extrusion(Slic3r::erSupportMaterial, 5.0f), extrusion(Slic3r::erSupportTransition, 1.0f),
                                     extrusion(Slic3r::erSupportMaterialInterface, 2.0f), extrusion(Slic3r::erWipeTower, 4.0f),
                                     extrusion(Slic3r::erBrim, 1.5f), extrusion(Slic3r::erSkirt, 0.5f)};
    const auto              times = compute_time_by_feature(moves, k_normal, 14.0);
    CHECK_THAT(times.at(TimeFeature::support), WithinRel(6.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::support_interface), WithinRel(2.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::prime_tower), WithinRel(4.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::brim), WithinRel(1.5, 1e-6));
    CHECK_THAT(times.at(TimeFeature::skirt), WithinRel(0.5, 1e-6));
}

TEST_CASE("travel and tool changes are timed apart, and everything else is other", "[orcamcp][estimate]")
{
    const std::vector<Move> moves = {move(EMoveType::Travel, Slic3r::erNone, 8.0f), move(EMoveType::Tool_change, Slic3r::erNone, 30.0f),
                                     move(EMoveType::Retract, Slic3r::erNone, 0.5f), move(EMoveType::Wipe, Slic3r::erNone, 0.25f),
                                     move(EMoveType::Custom_GCode, Slic3r::erNone, 2.0f), extrusion(Slic3r::erCustom, 0.25f)};
    const auto              times = compute_time_by_feature(moves, k_normal, 41.0);
    CHECK_THAT(times.at(TimeFeature::travel), WithinRel(8.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::tool_changes), WithinRel(30.0, 1e-6));
    CHECK_THAT(times.at(TimeFeature::other), WithinRel(3.0, 1e-6));
}

TEST_CASE("the parts add up to the total, with the processor's unattributed remainder", "[orcamcp][estimate]")
{
    const std::vector<Move> moves = {extrusion(Slic3r::erExternalPerimeter, 100.0f), extrusion(Slic3r::erInternalInfill, 250.0f),
                                     move(EMoveType::Travel, Slic3r::erNone, 40.0f)};
    const double            total = 400.0; // 10 s the processor added to the total without a move
    const auto              times = compute_time_by_feature(moves, k_normal, total);
    double                  sum   = 0.0;
    for (double seconds : times.seconds)
        sum += seconds;
    CHECK_THAT(sum, WithinRel(total, 1e-9));
    CHECK_THAT(times.at(TimeFeature::unattributed), WithinAbs(10.0, 1e-6));
}

TEST_CASE("the breakdown reads the time mode it is asked for", "[orcamcp][estimate]")
{
    const std::vector<Move> moves = {move(EMoveType::Extrude, Slic3r::erPerimeter, /*normal_s=*/10.0f, /*stealth_s=*/25.0f)};
    CHECK_THAT(compute_time_by_feature(moves, k_stealth, 25.0).at(TimeFeature::inner_wall), WithinRel(25.0, 1e-6));
}

TEST_CASE("the breakdown is reported to a tenth of a second", "[orcamcp][estimate]")
{
    FeatureTimes times;
    times.seconds[size_t(TimeFeature::inner_wall)] = 12.3456;
    times.seconds[size_t(TimeFeature::travel)]     = 0.04;
    const nlohmann::json json                      = time_by_feature_json(times);
    CHECK_THAT(json.at("inner_wall").get<double>(), WithinAbs(12.3, 1e-9));
    CHECK_THAT(json.at("travel").get<double>(), WithinAbs(0.0, 1e-9));
}

TEST_CASE("a remainder that rounds to nothing is reported as 0, not -0", "[orcamcp][estimate]")
{
    FeatureTimes times;
    times.seconds[size_t(TimeFeature::unattributed)] = -0.004;
    CHECK(time_by_feature_json(times).at("unattributed").dump() == "0.0");
}

// Hidden ([.]): a timing, not a check. get_print_estimate runs the breakdown on the GUI thread over
// every move of the plate's G-code, so its cost per move matters; run it by its tag to measure.
TEST_CASE("time_by_feature over five million moves", "[.][Benchmark][orcamcp][estimate]")
{
    const std::vector<Slic3r::ExtrusionRole> roles = {Slic3r::erExternalPerimeter, Slic3r::erPerimeter, Slic3r::erInternalInfill,
                                                      Slic3r::erSupportMaterialInterface, Slic3r::erWipeTower, Slic3r::erSolidInfill};
    std::vector<Move>                        moves;
    moves.reserve(5'000'000);
    for (size_t i = 0; moves.size() < 5'000'000; ++i) {
        moves.push_back(extrusion(roles[i % roles.size()], 0.01f));
        moves.push_back(move(i % 7 == 0 ? EMoveType::Retract : EMoveType::Travel, Slic3r::erNone, 0.005f));
    }
    const auto           started = std::chrono::steady_clock::now();
    const auto           times   = compute_time_by_feature(moves, k_normal, 40000.0);
    const nlohmann::json json    = time_by_feature_json(times);
    const auto           elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    WARN("compute_time_by_feature + time_by_feature_json over " << moves.size() << " moves: " << elapsed << " ms");
    CHECK(json.size() == k_feature_keys.size());
}
