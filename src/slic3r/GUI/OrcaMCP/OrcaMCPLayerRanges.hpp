// src/slic3r/GUI/OrcaMCP/OrcaMCPLayerRanges.hpp
#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace Slic3r {
class DynamicPrintConfig;
namespace GUI { namespace OrcaMCP {

// The filament that prints a range, 1-based: the range's own "extruder", else the object's, else the
// first. 0 in either means "the one above": the object's for a range, the first for an object.
int layer_range_filament(int range_extruder, int object_extruder);

// The layer heights the printer can print with the nozzle `filament` (1-based) prints from, as the
// object list's range editor bounds them (GUI_ObjectList.cpp, get_min_layer_height and
// get_max_layer_height): min_layer_height and max_layer_height, a zero maximum meaning three quarters
// of the nozzle. The per-extruder values are indexed by filament, as the slicer indexes them
// (Slicing.cpp, min_layer_height_from_nozzle): one per tool on a toolchanger, the first for a
// filament beyond them.
struct LayerHeightLimits
{
    double min = 0.;
    double max = 0.;
};
LayerHeightLimits layer_height_limits(const DynamicPrintConfig& printer, int filament);

// Why a range cannot print at `layer_height`, or nullopt when it can: it must be above 0 and within
// the limits.
std::optional<std::string> layer_range_height_error(double layer_height, const LayerHeightLimits& limits);

// Which key of a set_object_layer_range call to refuse, and why, when the range as it would be
// stored has a `layer_height` its extruder's nozzle cannot print (`limits`, for the extruder that
// prints the range): the height when the call set it, else the extruder when the call set that, else
// none -- a height stored before is not this call's to refuse. nullopt: the range can print.
struct LayerRangeRejection
{
    std::string key;
    std::string reason;
};
std::optional<LayerRangeRejection> layer_range_rejection(double layer_height, const LayerHeightLimits& limits,
                                                         bool wrote_layer_height, bool wrote_extruder);

// The settings a range's spiral vase needs (ConfigManipulation's height-range rule, upstream d3fe91aa87): one
// wall, no top or bottom shell, no sparse infill, no alternate extra wall. The GUI's height-range page writes
// them as soon as the range's spiral vase is on and the print's own is off; set_object_layer_range writes them
// into the range the same way. `effective` is the range as it would print: the preset, the object's settings,
// the range's own. Each key returned with the value it takes; none when the rule does not apply or every one is
// already so.
std::vector<std::pair<std::string, std::string>> range_spiral_settings(const DynamicPrintConfig& effective);

// set_object_layer_range's status for a call that gave `given` settings and wrote `applied` of them:
// success when it wrote them all, partial when some, error when none -- a call that gave none too,
// with a message saying so: it used to write nothing and say success.
struct LayerRangeWriteStatus
{
    const char* status = "error";
    std::string message; // for a call that gave no settings
};
LayerRangeWriteStatus layer_range_write_status(size_t given, size_t applied);

}} // namespace GUI::OrcaMCP
} // namespace Slic3r
