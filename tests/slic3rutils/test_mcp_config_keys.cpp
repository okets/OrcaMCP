#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "slic3r/GUI/OrcaMCP/OrcaMCPConfigKeys.hpp"
#include "libslic3r/PrintConfig.hpp"

// The key sets get_valid_config_keys answers from are name lists an agent acts on, so every name
// must be a key print_config_def actually defines. The per-object list once carried wall_filament,
// sparse_infill_filament and solid_infill_filament: PrintConfigDef::handle_legacy renames those on
// load, so the category never matched them and an agent was told the feature filaments an object
// prints with do not exist.

using namespace Slic3r;
using namespace Slic3r::GUI::OrcaMCP;

namespace {

void every_name_is_a_defined_key(const std::string& set_name, const std::set<std::string>& keys)
{
    for (const std::string& key : keys) {
        INFO(set_name + " names \"" + key + "\", which print_config_def does not define");
        CHECK(print_config_def.get(key) != nullptr);
    }
}

} // namespace

TEST_CASE("every per-object key get_valid_config_keys lists is a key the app defines", "[orcamcp][config_keys]")
{
    every_name_is_a_defined_key("per_object_keys", per_object_keys);
}

TEST_CASE("the per-object list gives the feature filaments by the keys that exist", "[orcamcp][config_keys]")
{
    // The keys PrintConfigDef renames to: what a config and a 3MF hold after load.
    for (const char* key : {"outer_wall_filament_id", "inner_wall_filament_id", "sparse_infill_filament_id",
                            "internal_solid_filament_id", "top_surface_filament_id", "bottom_surface_filament_id",
                            "support_filament", "support_interface_filament", "extruder"})
        CHECK(per_object_keys.count(key) == 1);
    // The legacy names handle_legacy renames away, and the retired keys it ignores: never listed.
    for (const char* key : {"wall_filament", "sparse_infill_filament", "solid_infill_filament", "wall_infill_order",
                            "fuzzy_skin_point_dist", "internal_bridge_support_thickness", "adaptive_layer_height"})
        CHECK(per_object_keys.count(key) == 0);
}

TEST_CASE("every toolchanger key get_valid_config_keys lists is a key the app defines", "[orcamcp][config_keys]")
{
    every_name_is_a_defined_key("toolchanger_keys", toolchanger_keys);
}

TEST_CASE("every project key get_valid_config_keys lists is a key the app defines", "[orcamcp][config_keys]")
{
    every_name_is_a_defined_key("project_keys", project_keys);
}
