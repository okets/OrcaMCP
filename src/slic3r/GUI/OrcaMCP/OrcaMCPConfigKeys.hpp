// src/slic3r/GUI/OrcaMCP/OrcaMCPConfigKeys.hpp
//
// Shared config-key sets used by more than one MCP tool. Single source of truth so the
// same list is never copied into multiple .cpp files (see get_valid_config_keys and
// get_toolchanger_config in OrcaMCPServer.cpp / OrcaMCPFilamentTools.cpp).
#pragma once
#include <set>
#include <string>

namespace Slic3r { namespace GUI { namespace OrcaMCP {

// get_valid_config_keys {category: "per_object"}: the commonly used keys an object or part setting
// can take. Every name here is a key print_config_def defines -- the list once carried
// wall_filament, sparse_infill_filament and solid_infill_filament, which PrintConfigDef renames on
// load (handle_legacy), so the category never matched the feature filaments an object prints with
// (tests/slic3rutils/test_mcp_config_keys.cpp holds every set here to that rule).
inline const std::set<std::string> per_object_keys = {
    "layer_height", "initial_layer_print_height",
    "wall_loops", "top_shell_layers", "bottom_shell_layers",
    "sparse_infill_density", "sparse_infill_pattern",
    "enable_support", "support_type", "support_style",
    "brim_type", "brim_width",
    "seam_position", "xy_hole_compensation", "xy_contour_compensation",
    "ironing_type", "detect_thin_wall", "detect_overhang_wall",
    "wall_sequence", "bridge_no_support", "max_bridge_length",
    "thick_bridges",
    "fuzzy_skin", "fuzzy_skin_thickness", "fuzzy_skin_point_distance",
    "extruder",
    "outer_wall_filament_id", "inner_wall_filament_id", "sparse_infill_filament_id",
    "internal_solid_filament_id", "top_surface_filament_id", "bottom_surface_filament_id",
    "support_filament", "support_interface_filament"
};

// Toolchanger / multi-extruder settings, spanning printer preset + print preset keys.
inline const std::set<std::string> toolchanger_keys = {
    "nozzle_diameter", "extruder_offset", "extruder_colour", "extruder_type",
    "retract_length_toolchange", "retract_restart_extra_toolchange", "machine_tool_change_time",
    "change_filament_gcode", "single_extruder_multi_material", "manual_filament_change",
    "physical_extruder_map", "master_extruder_id", "printer_extruder_id",
    "purge_in_prime_tower", "wipe_tower_type", "enable_filament_ramming",
    "enable_prime_tower", "prime_tower_width", "prime_volume", "wipe_tower_filament", "toolchange_ordering",
    "prime_tower_brim_width", "prime_tower_skip_points", "wipe_tower_no_sparse_layers",
    "enable_mixed_color_sublayer", "filament_toolchange_delay", "filament_prime_volume", "filament_change_length"
};

// Keys that live in preset_bundle->project_config rather than a preset Tab.
inline const std::set<std::string> project_keys = {
    "filament_colour", "filament_map", "filament_map_mode", "filament_nozzle_map", "filament_volume_map",
    "flush_volumes_matrix", "flush_volumes_vector", "flush_multiplier", "flush_multiplier_fast", "prime_volume_mode",
    "wipe_tower_x", "wipe_tower_y",
    "filament_is_mixed", "filament_mixed_components", "filament_mixed_sublayer_ratios",
    "filament_mixed_gradient", "filament_mixed_gradient_range", "filament_mixed_gradient_curve", "filament_mixed_gradient_per_part"
};

}}} // namespace Slic3r::GUI::OrcaMCP
