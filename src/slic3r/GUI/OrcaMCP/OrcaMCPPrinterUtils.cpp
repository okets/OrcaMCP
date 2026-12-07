// src/slic3r/GUI/OrcaMCP/OrcaMCPPrinterUtils.cpp
#include "OrcaMCPPrinterUtils.hpp"
#include "OrcaMCPCommon.hpp"
#include "OrcaMCPFilamentUtils.hpp" // color_delta_e_hex -- the one colour metric in this codebase
#include "OrcaMCPPresetConfigUtils.hpp"
#include "OrcaMCPPrinterControl.hpp"

#include "libslic3r/Format/bbs_3mf.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/ProjectTask.hpp"
#include "slic3r/GUI/FlashforgeConsoleHandler.hpp" // console_raw_detail: the one allowlist of the printer's own fields
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/PartPlate.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/PrintHostDialogs.hpp"
#include "slic3r/GUI/Tab.hpp"
#include "slic3r/Utils/ObicoLink.hpp"
#include "slic3r/Utils/PrintHost.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <boost/algorithm/string/join.hpp>

namespace Slic3r { namespace GUI { namespace OrcaMCP {

namespace {

std::string config_string(const DynamicPrintConfig& config, const std::string& key)
{
    return config.has(key) ? config.opt_string(key) : std::string();
}

const DynamicPrintConfig& edited_printer_config()
{
    return wxGetApp().preset_bundle->printers.get_edited_preset().config;
}

// The preset's effective config: the selected preset may carry unsaved print host edits.
const DynamicPrintConfig& live_printer_config(const Preset& preset)
{
    const PrinterPresetCollection& printers = wxGetApp().preset_bundle->printers;
    return preset.name == printers.get_edited_preset().name ? edited_printer_config() : preset.config;
}

nlohmann::json temperature_json(double current, double target)
{
    return {{"current", current}, {"target", target}};
}

// The credentials a host type actually uses, so has_credentials is not Flashforge-only.
bool has_print_host_credentials(const DynamicPrintConfig& config)
{
    if (print_host_type_name(config) == "flashforge")
        return !config_string(config, "flashforge_serial_number").empty() &&
               !config_string(config, "printhost_apikey").empty();
    if (config.has("printhost_authorization_type") && config.opt_serialize("printhost_authorization_type") == "user")
        return !config_string(config, "printhost_user").empty() && !config_string(config, "printhost_password").empty();
    return !config_string(config, "printhost_apikey").empty();
}

// SavePresetDialog::Item::update's name rules. Tab::save_preset(from_input=true) bypasses that dialog's
// validation and save_current_preset then returns silently, so we must reject the same names it does.
std::string invalid_preset_name_reason(const PrinterPresetCollection& printers, const std::string& name)
{
    static const std::string illegal_characters = "<>[]:/\\|?*\"";

    if (name.empty())
        return "Preset name must not be empty";
    if (name.find_first_of(illegal_characters) != std::string::npos)
        return "Preset name '" + name + "' contains illegal characters: " + illegal_characters;
    if (name.find(PresetCollection::get_suffix_modified()) != std::string::npos)
        return "Preset name '" + name + "' must not contain '" + PresetCollection::get_suffix_modified() + "'";
    if (name.front() == ' ' || name.back() == ' ')
        return "Preset name '" + name + "' must not start or end with a space";
    if (name == "Default Setting" || name == "Default Printer" || name == PresetBundle::ORCA_DEFAULT_FILAMENT_PLACEHOLDER)
        return "Preset name '" + name + "' is reserved";
    if (printers.get_preset_name_by_alias(name) != name)
        return "Preset name '" + name + "' is a preset alias";

    const Preset* existing = printers.find_preset(name, false);
    if (existing != nullptr && !existing->can_overwrite())
        return "Cannot overwrite the system preset '" + name + "'";
    return {};
}

// Selecting a preset discards unsaved edits in every collection, so refuse to switch while any is dirty.
std::string dirty_preset_collections()
{
    const PresetBundle* bundle = wxGetApp().preset_bundle;
    const std::vector<std::pair<std::string, const PresetCollection*>> collections = {
        {"print", &bundle->prints}, {"filament", &bundle->filaments}, {"printer", &bundle->printers}};

    std::vector<std::string> dirty;
    for (const auto& [label, presets] : collections)
        if (presets->current_is_dirty())
            dirty.push_back(label);
    return boost::algorithm::join(dirty, ", ");
}

// A project filament's tool id, or -1 when the entry does not carry a usable one. The single reader of
// the field: resolve_material_mappings rejects a -1 before anything is built from it.
int filament_tool_id(const nlohmann::json& filament)
{
    const auto it = filament.find("tool_id");
    return it != filament.end() && it->is_number_integer() ? it->get<int>() : -1;
}

const FlashforgeApi::MaterialSlot* find_slot(const std::vector<FlashforgeApi::MaterialSlot>& slots, int slot_id)
{
    const auto it = std::find_if(slots.begin(), slots.end(),
                                 [&](const FlashforgeApi::MaterialSlot& s) { return s.slot_id == slot_id; });
    return it == slots.end() ? nullptr : &*it;
}

// The project filament a mapping's toolId names, or null. Only ever a handful of entries, so a scan.
const nlohmann::json* find_project_filament(const nlohmann::json& project_filaments, int tool_id)
{
    for (const auto& filament : project_filaments)
        if (filament_tool_id(filament) == tool_id)
            return &filament;
    return nullptr;
}

// Builds the {toolId, slotId, materialName, toolMaterialColor, slotMaterialColor} entries the Flashforge
// local API expects. The choice of slot is auto_map_tools_to_slots' -- same material family as
// FlashforgePrintHostSendDialog::auto_assign_mappings, and now its colour tie-break too.
nlohmann::json auto_material_mappings(const nlohmann::json& project_filaments, const std::vector<FlashforgeApi::MaterialSlot>& slots)
{
    std::vector<ProjectFilamentTool> tools;
    tools.reserve(project_filaments.size());
    for (const auto& filament : project_filaments)
        tools.push_back({filament_tool_id(filament), filament.value("type", std::string()),
                         filament.value("color", std::string())});

    nlohmann::json mappings = nlohmann::json::array();
    for (const AutoMaterialMapping& chosen : auto_map_tools_to_slots(tools, slots)) {
        const FlashforgeApi::MaterialSlot* slot     = find_slot(slots, chosen.slot_id);
        const nlohmann::json*              filament = find_project_filament(project_filaments, chosen.tool_id);
        mappings.push_back({{"toolId", chosen.tool_id},
                            {"slotId", chosen.slot_id},
                            {"materialName", slot != nullptr ? slot->material_name : std::string()},
                            {"toolMaterialColor", filament != nullptr ? filament->value("color", std::string()) : std::string()},
                            {"slotMaterialColor", slot != nullptr ? slot->material_color : std::string()}});
    }
    return mappings;
}

// The tool-facing echo of a built mapping payload: what went where, and how close the colours are.
// Scores from `project_filaments`/`slots` rather than from the payload it is echoing, so the report
// stays right whatever a future builder does or does not put in the payload's own colour fields.
nlohmann::json mapping_report(const nlohmann::json&                           mappings,
                              const std::vector<FlashforgeApi::MaterialSlot>& slots,
                              const nlohmann::json&                           project_filaments)
{
    nlohmann::json report = nlohmann::json::array();
    for (const auto& mapping : mappings) {
        const int                          tool_id  = mapping.value("toolId", -1);
        const int                          slot_id  = mapping.value("slotId", -1);
        const FlashforgeApi::MaterialSlot* slot     = find_slot(slots, slot_id);
        const nlohmann::json*              filament = find_project_filament(project_filaments, tool_id);

        const std::optional<double> delta =
            (slot != nullptr && filament != nullptr)
                ? material_color_delta_e(filament->value("color", std::string()), slot->material_color)
                : std::nullopt;

        report.push_back({{"tool_id", tool_id},
                          {"slot_id", slot_id},
                          {"color_delta_e", delta.has_value() ? nlohmann::json(*delta) : nlohmann::json(nullptr)}});
    }
    return report;
}

// Builds the same payload shape from caller-supplied {tool_id, slot_id} pairs, filling in the slot's
// reported material/colour so the printer sees a payload consistent with the auto-mapped one. Only
// checks the *shape* of each entry (both fields present and integers) -- validate_material_mappings is
// the single place that checks the slot actually exists/is loaded and every project tool got mapped.
bool build_explicit_material_mappings(const nlohmann::json&                           requested,
                                      const std::vector<FlashforgeApi::MaterialSlot>& slots,
                                      const nlohmann::json&                           project_filaments,
                                      nlohmann::json&                                 mappings_out,
                                      std::string&                                    error)
{
    mappings_out = nlohmann::json::array();
    for (const auto& entry : requested) {
        // parse_integer_param, not is_number_integer(): a client whose JSON layer widens numbers
        // sends 0 as 0.0 and a cached-schema client can send "0". Both name the tool and slot the
        // caller meant, and refusing them rejects a correctly formed call.
        int tool_id = 0;
        int slot_id = 0;
        if (!entry.is_object() || !entry.contains("tool_id") || !entry.contains("slot_id") ||
            !parse_integer_param(entry.at("tool_id"), tool_id) ||
            !parse_integer_param(entry.at("slot_id"), slot_id)) {
            error = "Each material_mappings entry requires integer 'tool_id' and 'slot_id'";
            return false;
        }

        const auto slot_it = std::find_if(slots.begin(), slots.end(),
                                          [&](const FlashforgeApi::MaterialSlot& s) { return s.slot_id == slot_id; });

        // The tool's own colour, looked up the way auto_material_mappings does. Leaving it empty
        // sent the printer a strictly less complete payload for a hand-picked pair than for an
        // auto-mapped one, for no reason other than that this branch never had the project to
        // hand.
        const nlohmann::json* filament = find_project_filament(project_filaments, tool_id);

        mappings_out.push_back({{"toolId", tool_id},
                                {"slotId", slot_id},
                                {"materialName", slot_it != slots.end() ? slot_it->material_name : std::string()},
                                {"toolMaterialColor", filament != nullptr ? filament->value("color", std::string()) : std::string()},
                                {"slotMaterialColor", slot_it != slots.end() ? slot_it->material_color : std::string()}});
    }
    return true;
}

// "[0,1]" -- tool ids as they read in a validation error.
std::string tool_id_list(const std::vector<int>& tool_ids)
{
    std::string list = "[";
    for (size_t i = 0; i < tool_ids.size(); ++i)
        list += (i == 0 ? "" : ",") + std::to_string(tool_ids[i]);
    return list + "]";
}

// The response shared by add_physical_printer and select_printer: whatever the edited preset now is.
nlohmann::json print_host_response(const std::string& name)
{
    return print_host_response_json(name, edited_printer_config());
}

} // namespace

std::string print_host_type_name(const DynamicPrintConfig& config)
{
    return config.has("host_type") ? config.opt_serialize("host_type") : std::string();
}

bool resolve_print_host_config(DynamicPrintConfig& out, std::string& host_type_name, std::string& error)
{
    PresetBundle* bundle = wxGetApp().preset_bundle;
    if (bundle == nullptr) {
        error = "Preset bundle not available";
        return false;
    }

    // Exactly what Plater::send_gcode_legacy uses.
    out = bundle->printers.get_edited_preset().config;
    if (config_string(out, "print_host").empty()) {
        error = "No print host configured. Use add_physical_printer first.";
        return false;
    }
    host_type_name = print_host_type_name(out);
    return true;
}

std::unique_ptr<PrintHost> make_print_host(const DynamicPrintConfig& cfg)
{
    return std::unique_ptr<PrintHost>(PrintHost::get_print_host(const_cast<DynamicPrintConfig*>(&cfg)));
}

nlohmann::json status_to_json(const FlashforgeApi::PrinterStatus& s)
{
    nlohmann::json nozzles = nlohmann::json::array();
    for (size_t i = 0; i < s.nozzles.size(); ++i)
        nozzles.push_back({{"tool", static_cast<int>(i)},
                           {"current", s.nozzles[i].current},
                           {"target", s.nozzles[i].target}});
    // Only the fields the Device page reads, never the printer's whole `detail`: that carries its
    // cloud register codes and whatever a later firmware adds, and a tool's answer ends up in
    // transcripts and logs.
    const nlohmann::json raw = console_raw_detail(s.raw);

    // A report whose job and control numbers are memory (implausible_telemetry) gives none of them.
    const bool     telemetry_valid = s.implausible_telemetry.empty();
    auto           reading         = [telemetry_valid](const nlohmann::json& value) {
        return telemetry_valid ? value : nlohmann::json(nullptr);
    };
    nlohmann::json controls = printer_controls_json(raw);
    for (nlohmann::json& control : controls)
        if (control.is_number())
            control = reading(control);

    return {
        {"state", s.state},
        {"print_file", s.print_file},
        {"telemetry_valid", telemetry_valid},
        {"implausible_telemetry", s.implausible_telemetry},
        {"progress", reading(s.progress)},
        {"duration_s", reading(s.duration_s)},
        // The layer printing and the layer count. For a print this app sliced and sent they are read off
        // its slice (progress_source "slice"): the printer's own printLayer ran two ahead on a Creator 5
        // Pro, and its progress is file bytes, not time.
        {"layer", s.layer >= 0 ? nlohmann::json(s.layer) : nlohmann::json(nullptr)},
        {"layers", s.layers > 0 ? nlohmann::json(s.layers) : nlohmann::json(nullptr)},
        // The share of the job's work done: the slicer's time done for a print this app sent, else
        // `progress` (how far the printer has read through the file).
        {"work_done", s.work_done >= 0 ? nlohmann::json(s.work_done) : nlohmann::json(nullptr)},
        {"progress_source", s.progress_source},
        // Projected from elapsed time and the share of the job done -- the slicer's time done for a
        // print this app sent, else the printer's file progress -- null until there is enough of it.
        // The firmware's own estimate is NOT remaining time (on 1.9.9 it tracked elapsed on one job and
        // held the whole job's estimate on another) and is
        // passed through separately so an agent never mistakes one for the other.
        {"remaining_s", s.remaining_s >= 0 ? nlohmann::json(s.remaining_s) : nlohmann::json(nullptr)},
        {"firmware_estimated_s", reading(s.firmware_estimated_s)},
        {"temperatures", {
            {"bed", temperature_json(s.bed_temp, s.bed_target)},
            {"chamber", temperature_json(s.chamber_temp, s.chamber_target)},
            {"nozzles", nozzles}
        }},
        {"light_on", s.light_on},
        {"door", s.door},
        {"error_code", s.error_code},
        {"name", s.name},
        {"model", s.model},
        {"firmware", s.firmware},
        // The product id decides which machine this is (40 Creator 5, 41 Creator 5 Pro) and therefore
        // which capabilities exist at all; `ip` is what the printer says its own address is.
        {"pid", s.pid},
        {"ip", s.ip},
        {"camera_stream_url", s.camera_stream_url},
        {"material_station", {{"present", s.has_material_station}, {"slots", material_slots_json(s.slots)}}},
        // What printer_control's set_* actions change, named as it takes them.
        {"controls", controls},
        {"raw", raw}
    };
}

nlohmann::json cached_station_json(const FlashforgeLocalApi::CachedStatus& cached)
{
    return {{"source", "cached"},
            {"age_s", cached.age_s},
            {"material_station",
             {{"present", cached.value.has_material_station}, {"slots", material_slots_json(cached.value.slots)}}}};
}

nlohmann::json print_start_json(const std::optional<FlashforgeLocalApi::RecordedPrintStart>& recorded)
{
    if (!recorded)
        return nullptr;

    const FlashforgeLocalApi::PrintStart& start    = recorded->value;
    nlohmann::json                        fed_from = nlohmann::json::array();
    for (const auto& mapping : start.material_mappings)
        if (mapping.is_object())
            fed_from.push_back({{"tool_id", mapping.value("toolId", -1)},
                                {"slot_id", mapping.value("slotId", -1)},
                                {"material", mapping.value("materialName", std::string())},
                                {"color", mapping.value("slotMaterialColor", std::string())}});

    return {{"file_name", start.file_name},
            {"age_s", recorded->age_s},
            {"leveling", start.options.leveling},
            {"flow_calibration", start.options.flow_calibration},
            {"time_lapse", start.options.time_lapse},
            {"fed_from", fed_from},
            {"obico_agent", start.obico_agent_took_table ? nlohmann::json{{"took_slice_table", *start.obico_agent_took_table},
                                                                          {"detail", start.obico_agent_detail}}
                                                         : nlohmann::json()}};
}

nlohmann::json print_host_preset_json(const std::string& name, const DynamicPrintConfig& config, bool is_selected)
{
    return {{"name", name},
            {"print_host", config_string(config, "print_host")},
            {"host_type", print_host_type_name(config)},
            {"has_credentials", has_print_host_credentials(config)},
            {"is_selected", is_selected}};
}

nlohmann::json print_host_response_json(const std::string& name, const DynamicPrintConfig& config)
{
    return {{"status", "success"},
            {"physical_printer", name},
            {"printer_preset", name},
            {"host_type", print_host_type_name(config)},
            {"print_host", config_string(config, "print_host")}};
}

nlohmann::json material_slots_json(const std::vector<FlashforgeApi::MaterialSlot>& slots)
{
    nlohmann::json slots_json = nlohmann::json::array();
    for (const FlashforgeApi::MaterialSlot& slot : slots)
        slots_json.push_back({{"slot_id", slot.slot_id},
                              {"has_filament", slot.has_filament},
                              {"material", slot.material_name},
                              {"color", slot.material_color}});
    return slots_json;
}

std::optional<double> material_color_delta_e(const std::string& a, const std::string& b)
{
    if (!is_hex_color(a, /*allow_alpha=*/true) || !is_hex_color(b, /*allow_alpha=*/true))
        return std::nullopt;

    const double delta = color_delta_e_hex(a, b);
    if (!std::isfinite(delta) || delta >= std::numeric_limits<double>::max())
        return std::nullopt; // color_delta_e_hex's "incomparable" sentinel; is_hex_color should have caught it
    return delta;
}

std::vector<AutoMaterialMapping> auto_map_tools_to_slots(const std::vector<ProjectFilamentTool>&         tools,
                                                        const std::vector<FlashforgeApi::MaterialSlot>& slots)
{
    std::vector<AutoMaterialMapping> chosen;
    std::vector<bool>                slot_used(slots.size(), false);

    for (const ProjectFilamentTool& tool : tools) {
        const std::string family = flashforge_normalize_material(tool.material);
        if (family.empty())
            continue;

        size_t                best_index = slots.size();
        std::optional<double> best_delta;

        for (size_t i = 0; i < slots.size(); ++i) {
            if (slot_used[i] || !slots[i].has_filament)
                continue;
            if (flashforge_normalize_material(slots[i].material_name) != family)
                continue;

            const std::optional<double> delta = material_color_delta_e(tool.color, slots[i].material_color);

            // First candidate wins by default -- that alone is the old first-free rule, which is
            // still what happens when no candidate's colour can be scored.
            if (best_index == slots.size()) {
                best_index = i;
                best_delta = delta;
                continue;
            }
            if (!delta.has_value())
                continue; // an unscorable candidate never displaces one already chosen
            if (!best_delta.has_value() || *delta < *best_delta - 1e-9 ||
                (std::abs(*delta - *best_delta) <= 1e-9 && slots[i].slot_id < slots[best_index].slot_id)) {
                best_index = i;
                best_delta = delta;
            }
        }

        if (best_index == slots.size())
            continue;

        slot_used[best_index] = true;
        chosen.push_back({tool.tool_id, slots[best_index].slot_id, best_delta});
    }
    return chosen;
}

bool validate_material_mappings(const nlohmann::json&                           mappings,
                                const std::vector<FlashforgeApi::MaterialSlot>& slots,
                                const std::vector<int>&                         project_tool_ids,
                                std::string&                                    error,
                                std::vector<int>&                               unmapped_tools)
{
    unmapped_tools.clear();
    std::vector<bool> tool_mapped(project_tool_ids.size(), false);

    for (const auto& mapping : mappings) {
        // Slot validity first: a caller-supplied slot_id that does not exist (or is not currently
        // loaded) on the printer must never reach print_gcode_file, regardless of the tool_id it names.
        const int  slot_id = mapping.value("slotId", -1);
        const auto slot_it = std::find_if(slots.begin(), slots.end(),
                                          [&](const FlashforgeApi::MaterialSlot& s) { return s.slot_id == slot_id; });
        if (slot_it == slots.end() || !slot_it->has_filament) {
            error = "Slot " + std::to_string(slot_id) + " is not present/loaded on the printer";
            return false;
        }

        const int  tool_id = mapping.value("toolId", -1);
        const auto tool_it = std::find(project_tool_ids.begin(), project_tool_ids.end(), tool_id);
        if (tool_it == project_tool_ids.end()) {
            error = "Mapping references tool " + std::to_string(tool_id) + ", which is not one of the project's " +
                    tool_id_list(project_tool_ids) + " filament(s)";
            return false;
        }

        tool_mapped[std::distance(project_tool_ids.begin(), tool_it)] = true;
    }

    for (size_t i = 0; i < project_tool_ids.size(); ++i)
        if (!tool_mapped[i])
            unmapped_tools.push_back(project_tool_ids[i]);

    if (!unmapped_tools.empty()) {
        error = "Could not map tools " + tool_id_list(unmapped_tools) +
                " to material station slots by material type; pass material_mappings explicitly";
        return false;
    }

    return true;
}

nlohmann::json material_mismatches(const nlohmann::json&                           mappings,
                                   const std::vector<FlashforgeApi::MaterialSlot>& slots,
                                   const nlohmann::json&                           filaments)
{
    nlohmann::json mismatches = nlohmann::json::array();
    for (const auto& mapping : mappings) {
        const int                          tool_id  = mapping.value("toolId", -1);
        const FlashforgeApi::MaterialSlot* slot     = find_slot(slots, mapping.value("slotId", -1));
        const nlohmann::json*              filament = find_project_filament(filaments, tool_id);
        if (slot == nullptr || filament == nullptr)
            continue; // validate_material_mappings' to refuse
        const std::string material = filament->value("type", std::string());
        if (material.empty() || flashforge_normalize_material(material) == flashforge_normalize_material(slot->material_name))
            continue;
        mismatches.push_back({{"tool_id", tool_id}, {"material", material}, {"slot_id", slot->slot_id}, {"slot_material", slot->material_name}});
    }
    return mismatches;
}

std::optional<std::string> printer_busy_refusal(const FlashforgeApi::PrinterStatus& status)
{
    // 2.0.0 answers an upload with "Printer is busy" while it shows an error, which only its screen dismisses:
    // a print it refused (E0169) left it there, and the send went out and failed after the call had answered.
    if (status.state == "error")
        return "Nothing was sent: the printer shows " + (status.error_code.empty() ? std::string("an error") : "error " + status.error_code) +
               " on its screen and refuses new work as busy until it is dismissed there. Ask the user to dismiss it on the "
               "printer's screen, then try again.";
    if (FlashforgeApi::awaiting_confirmation(status.state))
        return "Nothing was sent: the printer's last print (" + (status.print_file.empty() ? std::string("its last job") : status.print_file) +
               ") is " + status.state + " and waits to be confirmed on the printer's screen, with the bed cleared; until then "
               "the printer refuses new work as busy. Ask the user to clear the bed and confirm it, then try again.";
    if (FlashforgeApi::job_running(status.state, status.print_file))
        return "Nothing was sent: the printer is running " + status.print_file + " (" + status.state + ").";
    return std::nullopt;
}

bool resolve_material_mappings(const nlohmann::json&                           requested,
                               const std::vector<FlashforgeApi::MaterialSlot>& slots,
                               const nlohmann::json&                           project_filaments,
                               nlohmann::json&                                 mappings_out,
                               nlohmann::json&                                 error_out,
                               nlohmann::json*                                 report_out,
                               bool                                            allow_material_mismatch)
{
    mappings_out = nlohmann::json::array();
    if (report_out != nullptr)
        *report_out = nlohmann::json::array();

    // Only the tools the sliced plate actually uses; their ids need not be contiguous (an object
    // printed with filament 2 alone yields the single tool id 1).
    std::vector<int> project_tool_ids;
    for (const auto& filament : project_filaments) {
        const int tool_id = filament_tool_id(filament);
        if (tool_id < 0) {
            error_out = {{"status", "error"}, {"message", "A project filament has no tool_id; cannot map materials"}};
            return false;
        }
        project_tool_ids.push_back(tool_id);
    }

    if (!requested.empty()) {
        std::string build_error;
        if (!build_explicit_material_mappings(requested, slots, project_filaments, mappings_out, build_error)) {
            error_out = {{"status", "error"}, {"message", build_error}};
            return false;
        }
    } else {
        mappings_out = auto_material_mappings(project_filaments, slots);
    }

    // Single gate for both tools: every mapping's slot must exist and be loaded, and every project
    // tool must end up mapped -- a partial mapping (auto or explicit) never reaches the printer.
    std::string      validation_error;
    std::vector<int> unmapped_tools;
    if (!validate_material_mappings(mappings_out, slots, project_tool_ids, validation_error, unmapped_tools)) {
        error_out = {{"status", "error"}, {"message", validation_error}};
        if (!unmapped_tools.empty()) {
            error_out["unmapped_tools"] = unmapped_tools;
            error_out["slots"]          = material_slots_json(slots);
        }
        return false;
    }

    if (const nlohmann::json mismatches = material_mismatches(mappings_out, slots, project_filaments);
        !allow_material_mismatch && !mismatches.empty()) {
        std::string pairs;
        for (const auto& m : mismatches)
            pairs += (pairs.empty() ? "" : "; ") + std::string("tool ") + std::to_string(m["tool_id"].get<int>()) + " (" +
                     m["material"].get<std::string>() + ") from slot " + std::to_string(m["slot_id"].get<int>()) + ", which holds " +
                     (m["slot_material"].get<std::string>().empty() ? std::string("an unnamed material") : m["slot_material"].get<std::string>());
        error_out = {{"status", "error"},
                     {"message", "Nothing was sent: " + pairs + ". The printer does not check, and prints the file's material "
                                 "settings on whatever the slot holds. Load the right filament, map another slot, or pass "
                                 "allow_material_mismatch: true when it is meant."},
                     {"material_mismatches", mismatches},
                     {"slots", material_slots_json(slots)}};
        return false;
    }

    if (report_out != nullptr)
        *report_out = mapping_report(mappings_out, slots, project_filaments);
    return true;
}

nlohmann::json gather_project_filaments(std::string& error)
{
    nlohmann::json result = nlohmann::json::array();

    Plater*       plater = wxGetApp().plater();
    PresetBundle* bundle = wxGetApp().preset_bundle;
    if (plater == nullptr || bundle == nullptr) {
        error = "Plater not available";
        return result;
    }

    PartPlateList& plate_list = plater->get_partplate_list();
    const int      plate_idx  = plate_list.get_curr_plate_index();
    PartPlate*     plate      = plate_list.get_curr_plate();
    if (plate == nullptr) {
        error = "No current plate";
        return result;
    }

    // Plater::send_gcode_legacy's own source of truth: a store_to_3mf_structure snapshot runs
    // PlateData::parse_filament_info on the plate's live slice result, which is what actually has data
    // for a plate sliced in this session. PartPlate::slice_filaments_info (the plain member) is only
    // ever populated by reloading a previously-sliced 3MF, so it is checked second, as a fallback.
    std::vector<FilamentInfo> project_filaments;
    PlateDataPtrs             plate_data_list;
    plate_list.store_to_3mf_structure(plate_data_list, true, plate_idx);
    PlateData* selected_plate_data =
        (plate_idx >= 0 && plate_idx < static_cast<int>(plate_data_list.size())) ? plate_data_list[plate_idx] : nullptr;
    if (selected_plate_data == nullptr && !plate_data_list.empty())
        selected_plate_data = plate_data_list.front();
    if (selected_plate_data != nullptr)
        project_filaments = selected_plate_data->slice_filaments_info;
    release_PlateData_list(plate_data_list);

    if (project_filaments.empty())
        project_filaments = plate->get_slice_filaments_info();

    if (project_filaments.empty()) {
        // Both sources come up empty for an unsliced plate; a plate that has actually been sliced does
        // carry at least one filament in practice, so treat this as "not sliced" rather than "0 tools".
        if (!plate->is_slice_result_valid())
            error = "Plate is not sliced; run slice_all first";
        return result;
    }

    // Same enrichment as Plater::send_gcode_legacy's enrich_project_filaments: type/colour always come
    // from the *current* config, not whatever (possibly stale) values FilamentInfo itself carries.
    DynamicPrintConfig cfg            = bundle->full_config();
    const auto*        filament_color = dynamic_cast<const ConfigOptionStrings*>(cfg.option("filament_colour"));
    for (const FilamentInfo& filament : project_filaments) {
        if (filament.id < 0)
            continue;

        std::string display_type, type;
        try {
            type = cfg.get_filament_type(display_type, filament.id);
        } catch (...) {
        }
        if (type.empty())
            type = display_type;
        if (type.empty())
            type = "Unknown";

        std::string color = filament_color != nullptr ? filament_color->get_at(static_cast<size_t>(filament.id)) : std::string();
        if (color.empty())
            color = "#FFFFFF";

        result.push_back({{"tool_id", filament.id}, {"type", type}, {"color", color}});
    }
    return result;
}

nlohmann::json print_host_presets_json()
{
    const PrinterPresetCollection& printers      = wxGetApp().preset_bundle->printers;
    const std::string&             selected_name = printers.get_edited_preset().name;

    nlohmann::json presets = nlohmann::json::array();
    for (const Preset& preset : printers) {
        const DynamicPrintConfig& config = live_printer_config(preset);
        if (config_string(config, "print_host").empty())
            continue;
        presets.push_back(print_host_preset_json(preset.name, config, preset.name == selected_name));
    }
    return presets;
}

nlohmann::json selected_print_host_preset_json()
{
    const PrinterPresetCollection& printers = wxGetApp().preset_bundle->printers;
    if (config_string(edited_printer_config(), "print_host").empty())
        return nullptr;
    return printers.get_edited_preset().name;
}

nlohmann::json select_print_host_preset(const std::string& name)
{
    PrinterPresetCollection& printers = wxGetApp().preset_bundle->printers;

    const Preset* preset = printers.find_preset(name, false);
    if (preset == nullptr)
        return {{"status", "error"}, {"message", "No printer preset named '" + name + "'"}};
    if (config_string(live_printer_config(*preset), "print_host").empty())
        return {{"status", "error"}, {"message", "Preset " + name + " has no print host configured"}};

    nlohmann::json switched;
    if (printers.get_edited_preset().name != name) {
        switched = OrcaMCPPresetConfigUtils::SelectPrinterPreset(name);
        if (switched["status"] != "success")
            return switched;
    }

    nlohmann::json response = print_host_response(name);
    // What the switch did to the slot colours, exactly as select_preset {type: printer} reports it.
    if (switched.is_object()) {
        response["colors_source"] = switched["colors_source"];
        response["filaments"]     = switched["filaments"];
    }
    return response;
}

std::string save_print_host_preset(const std::string&                name,
                                   const std::string&                host,
                                   const std::string&                host_type,
                                   const std::optional<std::string>& serial_number,
                                   const std::optional<std::string>& api_key,
                                   const std::string&                printer_preset,
                                   const std::optional<std::string>& obico_url,
                                   const std::optional<std::string>& obico_token)
{
    PrinterPresetCollection& printers = wxGetApp().preset_bundle->printers;

    const std::string name_error = invalid_preset_name_reason(printers, name);
    if (!name_error.empty())
        return name_error;

    const std::string base_name = printer_preset.empty() ? printers.get_edited_preset().name : printer_preset;
    if (printers.find_preset(base_name, false) == nullptr)
        return "No printer preset named '" + base_name + "'";
    if (printers.get_edited_preset().name != base_name) {
        const std::string dirty = dirty_preset_collections();
        if (!dirty.empty())
            return "Unsaved preset changes in: " + dirty +
                   ". Save or reset them first (save_preset / reset_preset).";
        OrcaMCPPresetConfigUtils::SelectPreset("printer", base_name);
        if (printers.get_edited_preset().name != base_name)
            return "Failed to select printer preset '" + base_name + "'";
    }

    // Same settings PhysicalPrinterDialog writes into the edited printer config, through the shared
    // validation path. Credentials are written only when supplied, so updating the host of an existing
    // printer does not blank them.
    nlohmann::json settings = {
        {"print_host", host},
        {"host_type", host_type},
        {"printhost_authorization_type", "key"}
    };
    if (serial_number.has_value())
        settings["flashforge_serial_number"] = *serial_number;
    if (api_key.has_value())
        settings["printhost_apikey"] = *api_key;
    if (obico_url.has_value())
        settings[OBICO_URL_KEY] = *obico_url;
    if (obico_token.has_value())
        settings[OBICO_TOKEN_KEY] = *obico_token;

    const ApplyConfigResult applied = OrcaMCPPresetConfigUtils::ApplyConfig({{"type", "printer"}, {"settings", settings}});
    if (!applied.error.empty())
        return applied.error;
    if (!applied.invalid.empty())
        return "Failed to apply print host settings: " + boost::algorithm::join(applied.invalid, ", ");
    OrcaMCPPresetConfigUtils::UpdatePresetTabs();

    // PhysicalPrinterDialog::OnOK: save the edited printer preset under the entered name.
    Tab* tab = wxGetApp().get_tab(Preset::TYPE_PRINTER);
    if (tab == nullptr)
        return "Printer settings tab not available";
    tab->save_preset("", false, false, true, name);

    // save_current_preset returns silently when it refuses, so check the stored preset, not just the name.
    const Preset* saved = printers.find_preset(name, false);
    if (saved == nullptr || saved->is_system || config_string(saved->config, "print_host") != host)
        return "Saving printer preset '" + name + "' did not take effect";
    return {};
}

}}} // namespace Slic3r::GUI::OrcaMCP
