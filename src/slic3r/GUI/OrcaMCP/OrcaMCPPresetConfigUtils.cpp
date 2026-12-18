#include "OrcaMCPPresetConfigUtils.hpp"
#include "OrcaMCPCommon.hpp"
#include "OrcaMCPConfigValues.hpp"
#include "OrcaMCPFilamentUtils.hpp"
#include "OrcaMCPPlateSettings.hpp"
#include "OrcaMCPNextSteps.hpp"
#include "OrcaMCPPresetInstall.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/MainFrame.hpp"
#include "slic3r/GUI/Tab.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/PresetComboBoxes.hpp"
#include "slic3r/GUI/PartPlate.hpp"
#include "slic3r/GUI/ColorPickerDialog.hpp" // COLOR_PICKER_MAX_GRADIENT_COLORS, the picker's colour-block limit
#include "slic3r/GUI/Jobs/OrientJob.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/AppConfig.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/Utils.hpp"

#include <algorithm>
#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/split.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <cctype>
#include <memory>
#include <set>
#include <sstream>

namespace Slic3r { namespace GUI {

namespace OrcaMCP {

WrittenValues::WrittenValues(const DynamicPrintConfig& config, const std::vector<std::string>& keys)
{
    m_before.reserve(keys.size());
    for (const std::string& key : keys) {
        const ConfigOption* option = config.option(key);
        m_before.emplace_back(key, option != nullptr ? std::unique_ptr<ConfigOption>(option->clone()) : nullptr);
    }
}

bool WrittenValues::changed_in(const DynamicPrintConfig& config) const
{
    return std::any_of(m_before.begin(), m_before.end(), [&config](const auto& before) {
        const ConfigOption* now = config.option(before.first);
        if (now == nullptr || before.second == nullptr)
            return (now == nullptr) != (before.second == nullptr);
        return !(*now == *before.second);
    });
}

std::vector<size_t> WrittenValues::changed_slots(const DynamicPrintConfig& config, const std::vector<std::string>& keys) const
{
    std::set<size_t> slots;
    for (const auto& [key, before] : m_before) {
        if (std::find(keys.begin(), keys.end(), key) == keys.end())
            continue;
        const auto* now = dynamic_cast<const ConfigOptionVectorBase*>(config.option(key));
        if (now == nullptr)
            continue;
        const auto*                    old_vector = dynamic_cast<const ConfigOptionVectorBase*>(before.get());
        const std::vector<std::string> now_values = now->vserialize();
        const std::vector<std::string> old_values = old_vector ? old_vector->vserialize() : std::vector<std::string>{};
        for (size_t i = 0; i < now_values.size(); ++i)
            if (i >= old_values.size() || now_values[i] != old_values[i])
                slots.insert(i);
    }
    return {slots.begin(), slots.end()};
}

const std::vector<std::string>& filament_colour_keys()
{
    static const std::vector<std::string> keys = {"filament_colour", "filament_multi_colour", "filament_colour_type"};
    return keys;
}

namespace {

// filament_multi_colour holds a slot's colours joined with single spaces, the way the picker's
// sync_colour_config writes them. Empty fields between them carry no colour.
std::vector<std::string> split_multi_colour(const std::string& joined)
{
    std::vector<std::string> colors;
    std::istringstream       stream(joined);
    for (std::string color; stream >> color;)
        colors.push_back(color);
    return colors;
}

} // namespace

std::string filament_color_kind(const ProjectFilamentColor& color)
{
    if (color.colors.size() < 2)
        return "solid";
    return color.type == "0" ? "gradient" : "coextruded";
}

ProjectFilamentColor read_project_filament_color(const DynamicPrintConfig& project, size_t config_index)
{
    ProjectFilamentColor slot;
    if (const auto* head = project.option<ConfigOptionStrings>("filament_colour"); head && config_index < head->values.size())
        slot.head = head->values[config_index];
    if (const auto* multi = project.option<ConfigOptionStrings>("filament_multi_colour"); multi && config_index < multi->values.size())
        slot.colors = split_multi_colour(multi->values[config_index]);
    // The picker's reader treats an empty multi entry as the head colour alone (filament_color_picker_value).
    if (slot.colors.empty() && !slot.head.empty())
        slot.colors.push_back(slot.head);
    if (const auto* type = project.option<ConfigOptionStrings>("filament_colour_type"); type && config_index < type->values.size())
        slot.type = type->values[config_index];
    return slot;
}

bool plan_project_filament_color(const ProjectFilamentColor&     current,
                                 const std::vector<std::string>& colors,
                                 bool                            gradient,
                                 const std::string&              argument,
                                 ProjectFilamentColor&           next,
                                 bool&                           flattened,
                                 std::string&                    error)
{
    flattened = false;
    const bool single = argument == "color";
    if (single ? colors.size() != 1 : colors.size() < 2) {
        error = single ? "color takes exactly one colour: for two or more colours send colors"
                       : "colors needs two or more colours: send color for one flat colour";
        return false;
    }
    if (!single && colors.size() > COLOR_PICKER_MAX_GRADIENT_COLORS) {
        error = "colors takes at most " + std::to_string(COLOR_PICKER_MAX_GRADIENT_COLORS) +
                " colours, as the colour picker allows; " + std::to_string(colors.size()) + " were sent";
        return false;
    }
    std::vector<std::string> upper;
    upper.reserve(colors.size());
    for (size_t i = 0; i < colors.size(); ++i) {
        if (!is_hex_color(colors[i], /*allow_alpha=*/true)) {
            error = single ? argument + " must be #RRGGBB or #RRGGBBAA"
                           : argument + "[" + std::to_string(i) + "] must be #RRGGBB or #RRGGBBAA; got \"" + colors[i] + "\"";
            return false;
        }
        std::string up = colors[i];
        for (char& c : up)
            c = char(std::toupper(static_cast<unsigned char>(c)));
        upper.push_back(std::move(up));
    }
    if (gradient && upper.size() < 2) {
        error = "a gradient blends between two or more colours: send two or more colours in colors";
        return false;
    }
    // The picker's encoding (PlaterPresetComboBox::sync_colour_config): head first, colours joined
    // with a single space, filament_colour_type "0" for a gradient and "1" otherwise -- which covers
    // both a solid and a co-extruded strand; the colour count tells them apart.
    next.head   = upper.front();
    next.colors = std::move(upper);
    next.type   = gradient ? "0" : "1";
    // A slot that showed two or more colours and is left with one lost its strand: say so.
    flattened = current.colors.size() > 1 && next.colors.size() < 2;
    return true;
}

} // namespace OrcaMCP

namespace {
// Defined below, next to WriteProjectFilamentColor, which is its other caller.
bool sync_filament_color_keys(size_t config_index, const std::string& color, bool& flattened, std::string& error);
bool sync_filament_color_keys(size_t config_index, const std::vector<std::string>& colors, bool gradient,
                              const std::string& argument, bool& flattened, std::string& error);

// Every value of a colour-typed option must be a real "#RRGGBB" (or "#RRGGBBAA"); an empty value
// means "no colour assigned" and is allowed, as extruder_colour's own default is empty.
bool color_option_is_valid(const ConfigOption* option, std::string& bad_value)
{
    if (option == nullptr)
        return true;
    std::vector<std::string> values;
    if (const auto* strings = dynamic_cast<const ConfigOptionStrings*>(option))
        values = strings->values;
    else if (const auto* single = dynamic_cast<const ConfigOptionString*>(option))
        values.push_back(single->value);
    else
        return true; // not a string-shaped colour; nothing to check

    for (const std::string& value : values)
        if (!value.empty() && !OrcaMCP::is_hex_color(value, /*allow_alpha=*/true)) {
            bad_value = value;
            return false;
        }
    return true;
}
}

namespace {

std::string to_lower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

// A preset's vendor: the vendor profile it came from for a system preset, and for filaments the
// filament_vendor config key, which is what a user preset derived from a vendor profile keeps.
std::string preset_vendor(const Preset* preset)
{
    if (preset->vendor != nullptr && !preset->vendor->name.empty())
        return preset->vendor->name;
    if (const auto* opt = preset->config.option<ConfigOptionStrings>("filament_vendor"))
        if (!opt->values.empty())
            return opt->values.front();
    return std::string();
}

// One config value, or "" when this preset type does not have that key.
std::string preset_config_string(const Preset* preset, const std::string& key)
{
    if (!preset->config.has(key))
        return std::string();
    return preset->config.opt_serialize(key);
}

} // namespace

bool preset_query_matches(const std::string& name, const std::string& vendor, const PresetQuery& query)
{
    if (!query.vendor.empty() && to_lower(vendor).find(to_lower(query.vendor)) == std::string::npos)
        return false;
    if (!query.name_contains.empty() && to_lower(name).find(to_lower(query.name_contains)) == std::string::npos)
        return false;
    return true;
}

int preset_query_effective_limit(int requested_limit, bool summary)
{
    if (requested_limit >= 0)
        return requested_limit;
    return summary ? 25 : 5;
}

std::string preset_truncation_hint(const std::map<std::string, PresetListCount>& counts)
{
    std::string truncated;
    for (const auto& [name, count] : counts) {
        if (count.returned >= count.matched)
            continue;
        if (!truncated.empty())
            truncated += ", ";
        truncated += std::to_string(count.returned) + " of " + std::to_string(count.matched) + " " + name;
    }
    if (truncated.empty())
        return {};
    return "Showing " + truncated + ". Narrow it with type, vendor or name_contains, "
           "raise limit, or pass limit: 0 for the whole list.";
}

bool preset_list_truncated(const std::map<std::string, PresetListCount>& counts)
{
    for (const auto& [name, count] : counts)
        if (count.returned < count.matched)
            return true;
    return false;
}

std::string parse_preset_limit_param(const nlohmann::json& params, int& limit)
{
    limit = -1;
    if (!params.contains("limit"))
        return {};
    if (!OrcaMCP::parse_integer_param(params["limit"], limit))
        return "limit must be an integer";
    if (limit < 0)
        return "limit must be 0 or more; 0 means no cap";
    return {};
}

namespace {

// The text form of one array element. Booleans become "1"/"0" because ConfigOptionBools accepts
// nothing else without a forward-compatibility substitution (Config.hpp:1975).
bool json_scalar_to_text(const nlohmann::json& value, std::string& out)
{
    if (value.is_string()) {
        out = value.get<std::string>();
        return true;
    }
    if (value.is_boolean()) {
        out = value.get<bool>() ? "1" : "0";
        return true;
    }
    if (value.is_number()) {
        out = value.dump();
        return true;
    }
    return false;
}

} // namespace

std::string config_value_expected_shape(ConfigOptionType type)
{
    switch (type) {
    case coStrings:            return "a string, or an array of strings";
    case coFloats:
    case coPercents:
    case coFloatsOrPercents:   return "a number, or an array of numbers";
    case coInts:
    case coEnums:              return "a whole number, or an array of whole numbers";
    case coBools:              return "true or false, or an array of them";
    case coPoints:             return "\"XxY\", or an array of them";
    case coBool:               return "true or false";
    case coFloat:
    case coPercent:
    case coFloatOrPercent:     return "a number";
    case coInt:
    case coEnum:               return "a whole number";
    default:                   return "a string";
    }
}

ConfigValueText config_value_to_string(const nlohmann::json& value, ConfigOptionType type)
{
    const bool is_list = (int(type) & int(coVectorType)) != 0;

    std::string scalar_text;
    if (json_scalar_to_text(value, scalar_text))
        return {true, scalar_text, {}};

    if (!value.is_array())
        return {false, {}, value.is_null() ? "null is not a setting value"
                                           : "an object is not a setting value"};

    if (!is_list)
        return {false, {}, "an array was given for a key that is not a list"};

    // "" means "one empty value" to ConfigOptionFloats (Config.hpp:916 pushes 0), never "no
    // values", so an empty array has no honest text form. Say so instead of writing a zero.
    if (value.empty())
        return {false, {}, "an empty array cannot be expressed; omit the key instead"};

    std::vector<std::string> elements;
    elements.reserve(value.size());
    for (const auto& element : value) {
        std::string text;
        if (!json_scalar_to_text(element, text))
            return {false, {}, "an array element was itself an array, an object or null"};
        elements.push_back(std::move(text));
    }

    // ConfigOptionStrings is the only vector type that reads ';', and escape_strings_cstyle
    // (Config.cpp:75) is what writes that form -- it quotes only the elements that need it, so a
    // value containing ';' survives instead of splitting in two.
    if (type == coStrings)
        return {true, escape_strings_cstyle(elements), {}};

    std::string joined;
    for (size_t i = 0; i < elements.size(); ++i) {
        if (i > 0)
            joined += ',';
        joined += elements[i];
    }
    return {true, joined, {}};
}

nlohmann::json OrcaMCPPresetConfigUtils::PresetsToJson(const std::vector<std::pair<const Preset*, bool>>& presets,
                                                       const PresetQuery& query, PresetListCount& count)
{
    const int limit = preset_query_effective_limit(query.limit, query.summary);
    nlohmann::json j_array = nlohmann::json::array();
    count = {};
    for (const auto& [preset, is_selected] : presets) {
        if (!preset_query_matches(preset->name, preset_vendor(preset), query))
            continue;
        // Every match is counted, whether or not it fits: a caller that is only told what it got
        // back cannot tell "that is all of them" from "that is the first page".
        ++count.matched;
        if (limit > 0 && count.returned >= limit)
            continue;
        ++count.returned;
        j_array.push_back(PresetToJson(preset, is_selected, query));
    }
    return j_array;
}

nlohmann::json OrcaMCPPresetConfigUtils::PresetToJson(const Preset* preset, bool is_selected, const PresetQuery& query)
{
    nlohmann::json j;
    j["name"] = preset->name;
    j["is_default"] = preset->is_default;
    j["is_selected"] = is_selected;
    j["is_system"] = preset->is_system;
    j["vendor"] = preset_vendor(preset);
    j["version"] = preset->version.to_string();

    // The few keys that identify what a preset *is*, so "a PETG profile for this printer" can be
    // answered without the caller downloading every config key of every preset.
    const std::string filament_type = preset_config_string(preset, "filament_type");
    if (!filament_type.empty())
        j["filament_type"] = filament_type;
    const std::string printer_model = preset_config_string(preset, "printer_model");
    if (!printer_model.empty())
        j["printer_model"] = printer_model;

    if (!query.summary) {
        // Serialize config keys and values
        nlohmann::json config_json = nlohmann::json::object();
        const DynamicPrintConfig& config = preset->config;
        for (const std::string& key : config.keys())
            config_json[key] = OrcaMCP::reported_config_value(config, key); // a credential is never shown
        j["config"] = config_json;
    }
    return j;
}

nlohmann::json OrcaMCPPresetConfigUtils::GetPresetsJson(Preset::Type type, const PresetQuery& query,
                                                        PresetListCount& count) {
    count = {};
    Tab* tab = wxGetApp().get_tab(type);
    if (!tab) {
        return nlohmann::json::array();
    }

    TabPresetComboBox* combo = tab->get_combo_box();
    std::vector<std::pair<const Preset*, bool>> presets;

    for (unsigned int i = 0; i < combo->GetCount(); i++) {
        std::string preset_name = combo->GetString(i).ToUTF8().data();

        if (preset_name.substr(0, 5) == "-----") continue;   // Skip separator

        // Orca Slicer adds "* " to the preset name to indicate that it has been modified
        if (preset_name.substr(0, 2) == "* ") {
            preset_name = preset_name.substr(2);
        }

        const Preset* preset = tab->m_presets->find_preset(preset_name, false);
        if (preset) {
            presets.push_back({preset, combo->GetSelection() == i});
        }
    }

    return PresetsToJson(presets, query, count);
}

nlohmann::json OrcaMCPPresetConfigUtils::GetEditedPresetJson(Preset::Type type) {
    Tab* tab = wxGetApp().get_tab(type);
    if (!tab) {
        return nlohmann::json::array();
    }
    PresetCollection* presets = tab->get_presets();
    if (!presets) {
        return nlohmann::json::array();
    }

    // The edited preset is one preset, and the caller asked about its values: always the full config.
    PresetQuery full;
    full.summary = false;
    nlohmann::json j = PresetToJson(&presets->get_edited_preset(), true, full); // is_selected is true because it is the edited preset

    const bool deep_compare = (type == Preset::TYPE_PRINTER || type == Preset::TYPE_SLA_MATERIAL);
    j["dirty_options"] = presets->current_dirty_options(deep_compare);

    return j;
}


nlohmann::json OrcaMCPPresetConfigUtils::GetAllPresetJson(const PresetQuery& query,
                                                          std::map<std::string, PresetListCount>& counts) {
    nlohmann::json printerPresetsJson = GetPresetsJson(Preset::Type::TYPE_PRINTER, query, counts["printerPresets"]);
    nlohmann::json filamentPresetsJson = GetPresetsJson(Preset::Type::TYPE_FILAMENT, query, counts["filamentPresets"]);
    nlohmann::json printPresetsJson = GetPresetsJson(Preset::Type::TYPE_PRINT, query, counts["printProcessPresets"]);

    return {
        {"printerPresets", printerPresetsJson},
        {"filamentPresets", filamentPresetsJson},
        {"printProcessPresets", printPresetsJson}
    };
}

nlohmann::json OrcaMCPPresetConfigUtils::GetAllEditedPresetJson() {
    nlohmann::json editedPrinterPresetJson = GetEditedPresetJson(Preset::Type::TYPE_PRINTER);
    nlohmann::json editedFilamentPresetJson = GetEditedPresetJson(Preset::Type::TYPE_FILAMENT);
    nlohmann::json editedPrintProcessPresetJson = GetEditedPresetJson(Preset::Type::TYPE_PRINT);

    return {
        {"editedPrinterPreset", editedPrinterPresetJson},
        {"editedFilamentPreset", editedFilamentPresetJson},
        {"editedPrintProcessPreset", editedPrintProcessPresetJson}
    };
}

void OrcaMCPPresetConfigUtils::DiscardCurrentPresetChanges() {
    PresetBundle* bundle = wxGetApp().preset_bundle;
    if (!bundle) {
        return;
    }
    bundle->printers.discard_current_changes();
    bundle->filaments.discard_current_changes();
    bundle->prints.discard_current_changes();
}

void OrcaMCPPresetConfigUtils::UpdatePresetTabs() {
    std::array<Preset::Type, 3> preset_types = {Preset::Type::TYPE_PRINT, Preset::Type::TYPE_FILAMENT, Preset::Type::TYPE_PRINTER};

    for (const auto& preset_type : preset_types) {
        if (Tab* tab = wxGetApp().get_tab(preset_type)) {
            tab->reload_config();
            tab->update();
            tab->update_dirty();
        }
    }
}

std::vector<ApplyConfigResult::RejectedValue> OrcaMCPPresetConfigUtils::ChangedAfterWrite(
    const std::string& type, const std::vector<std::pair<std::string, std::string>>& written)
{
    std::vector<ApplyConfigResult::RejectedValue> changed;
    if (written.empty()) // nothing written, or a type ApplyConfig refused
        return changed;
    Tab* tab = wxGetApp().get_tab(GetPresetTypeFromString(type));
    const DynamicPrintConfig* config = tab != nullptr ? tab->get_config() : nullptr;
    if (config == nullptr)
        return changed;
    for (const auto& [key, value] : written) {
        const std::string now = config->has(key) ? config->opt_serialize(key) : std::string();
        if (now != value)
            changed.push_back({key, "written, then the " + type + " settings' own rules set it to \"" + now +
                                        "\" (a value that does not go with the other settings as they are)",
                               "a value that goes with the other " + type + " settings, or those changed first"});
    }
    return changed;
}

namespace {

// Why apply_config cannot set the global bed type as `type` gives it, or nothing with `bed_type` set: it is
// the project's (type project), and one the sidebar's bed-type list offers, which it greys out on a printer
// with one bed type (Sidebar::update_presets: Bambu Lab printers and support_multi_bed_types offer several).
std::optional<ApplyConfigResult::RejectedValue> global_bed_type_refusal_for(const std::string& type, const std::string& value,
                                                                            std::optional<BedType>& bed_type)
{
    if (type != "project")
        return ApplyConfigResult::RejectedValue{"curr_bed_type", "curr_bed_type is the project's bed type, the sidebar's",
                                                "the same item with type \"project\""};
    PresetBundle&             bundle     = *wxGetApp().preset_bundle;
    const DynamicPrintConfig& printer    = bundle.printers.get_edited_preset().config;
    const bool                selectable = bundle.is_bbl_vendor() ||
                                           (printer.has("support_multi_bed_types") && printer.opt_bool("support_multi_bed_types"));
    const std::vector<BedType>& offered  = wxGetApp().sidebar().get_cur_combox_bed_types();
    const BedType               current  = bundle.project_config.opt_enum<BedType>("curr_bed_type");
    BedType                     parsed   = btDefault;
    if (const auto refusal = OrcaMCP::global_bed_type_refusal(value, offered, selectable, current, parsed))
        return ApplyConfigResult::RejectedValue{"curr_bed_type", *refusal,
                                                selectable ? "one of " + OrcaMCP::listed_bed_types(offered) : "\"" + OrcaMCP::bed_type_value(current) + "\""};
    bed_type = parsed;
    return std::nullopt;
}

// Why a print setting that names a filament slot must not take `value`, or nothing (OrcaMCP::filament_number_refusal).
// Throws what reading the value throws.
std::optional<std::string> print_filament_number_refusal(const std::string& type, const std::string& key, const std::string& value,
                                                         ConfigSubstitutionContext& context)
{
    if (type != "print" || !OrcaMCP::names_filament_slot(key))
        return std::nullopt;
    DynamicPrintConfig written;
    written.set_deserialize(key, value, context);
    const auto refused = OrcaMCP::refused_filament_numbers(OrcaMCP::filament_slots_state(), written);
    return refused.empty() ? std::nullopt : std::optional<std::string>(refused.front().second);
}

} // namespace

ApplyConfigResult OrcaMCPPresetConfigUtils::ApplyConfig(const nlohmann::json& item) {
    ApplyConfigResult result;
    const std::string type = item.value("type", "");
    DynamicPrintConfig* config = nullptr;

    if (type == "project") {
        config = &wxGetApp().preset_bundle->project_config;
    } else {
        Preset::Type preset_type;
        try {
            preset_type = GetPresetTypeFromString(type);
        } catch (const std::exception&) {
            result.error = "Unknown preset type: " + type;
            return result;
        }
        Tab* tab = wxGetApp().get_tab(preset_type);
        if (!tab) {
            result.error = "No tab for preset type: " + type;
            return result;
        }
        config = tab->get_config();
        if (!config) {
            result.error = "No config available for preset type: " + type;
            return result;
        }
    }

    // A caller writing filament_colour through apply_config gets the same three-key treatment the
    // colour picker gives -- but only for the slots whose colour actually moved, so a gradient set
    // deliberately on some other slot is not flattened as a side effect. "Moved" is decided by
    // OrcaMCP::color_changed, i.e. case-insensitively for hex: re-submitting a slot's own colour in
    // a different case is not a change, and treating it as one would flatten that slot's gradient.
    std::vector<std::string> colors_before;
    if (type == "project")
        if (const auto* opt = config->option<ConfigOptionStrings>("filament_colour"))
            colors_before = opt->values;
    // What a project write can change: the keys it names, and the colour keys a colour change syncs.
    // The global bed type is not among them: the sidebar's own path marks the plates it changes.
    std::vector<std::string> written_keys = OrcaMCP::filament_colour_keys();
    for (const auto& [key, value] : item.at("settings").items())
        if (key != "curr_bed_type")
            written_keys.push_back(key);
    const OrcaMCP::WrittenValues written(*config, type == "project" ? written_keys : std::vector<std::string>());
    std::optional<BedType>       bed_type;

    ConfigSubstitutionContext context(ForwardCompatibilitySubstitutionRule::Enable);
    for (auto& [key, value] : item.at("settings").items()) {
        const ConfigOptionDef* def = print_config_def.get(key);
        if (def == nullptr) {
            result.invalid.push_back(key);
            result.unknown.push_back(key);
            continue;
        }
        // A plugin manifest the app keeps itself: it records which plugins the preset needs, by
        // capability, as plugins are enabled and disabled. No value an agent could write belongs
        // here; whatever the call sends, the key keeps its current manifest.
        if (OrcaMCP::plugin_manifest_key(key)) {
            BOOST_LOG_TRIVIAL(warning) << "ApplyConfig: '" << key << "' refused: a plugin manifest the app keeps itself";
            result.invalid.push_back(key);
            result.rejected.push_back({key, "a plugin manifest the app keeps itself",
                                       "no value: the app writes this key as plugins are enabled and disabled"});
            continue;
        }
        // Not "can't blindly dump json to string" any more: the dump is decided from the option's
        // declared type, so an array reaches a list-typed key as a list and a shape that cannot
        // work is reported instead of stored. See config_value_to_string.
        const ConfigValueText shaped = config_value_to_string(value, def->type);
        if (!shaped.ok) {
            BOOST_LOG_TRIVIAL(error) << "ApplyConfig: '" << key << "' rejected: " << shaped.reason;
            result.invalid.push_back(key);
            result.rejected.push_back({key, shaped.reason, config_value_expected_shape(def->type)});
            continue;
        }
        const std::string& value_str = shaped.text;
        if (key == "curr_bed_type") {
            if (const auto refusal = global_bed_type_refusal_for(type, value_str, bed_type)) {
                result.invalid.push_back(key);
                result.rejected.push_back(*refusal);
            } else
                result.applied.push_back(key);
            continue;
        }
        // A colour key deserializes any string at all, and upstream then decodes an unparseable one
        // as black -- so "B17C38" (no '#') would be accepted here and show up as a black spool.
        // Keep the old value and report the key instead.
        const bool is_color = def->gui_type == ConfigOptionDef::GUIType::color;
        std::unique_ptr<ConfigOption> previous;
        if (is_color && config->option(key) != nullptr)
            previous.reset(config->option(key)->clone());
        try {
            // A filament slot the project does not have, or a mixed one for support and the wipe tower: the print
            // settings' lists never offer it, and their own check (ConfigManipulation) would put back the default
            // right after this reported it applied.
            if (const auto refusal = print_filament_number_refusal(type, key, value_str, context)) {
                result.invalid.push_back(key);
                result.rejected.push_back({key, *refusal, OrcaMCP::filament_number_expected()});
                continue;
            }
            // The settings field refuses a polygon whose edges cross, and so does this.
            if (key == "bed_exclude_area") {
                if (const auto refusal = OrcaMCP::bed_exclude_area_refusal(value_str)) {
                    result.invalid.push_back(key);
                    result.rejected.push_back({key, *refusal, "points x1xy1,x2xy2,... forming a simple polygon"});
                    continue;
                }
            }
            config->set_deserialize(key, value_str, context);
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "ApplyConfig: '" << key << ":" << value_str << "' failed: " << e.what();
            result.invalid.push_back(key);
            result.rejected.push_back({key, std::string("could not be read as a value: ") + e.what(),
                                       config_value_expected_shape(def->type)});
            continue;
        }
        std::string bad_color;
        if (is_color && !color_option_is_valid(config->option(key), bad_color)) {
            BOOST_LOG_TRIVIAL(error) << "ApplyConfig: '" << key << ":" << value_str << "' is not a #RRGGBB colour ("
                                     << bad_color << ")";
            if (previous)
                config->set_key_value(key, previous.release());
            result.invalid.push_back(key);
            // Only a list-typed colour key (filament_colour, extruder_colour) takes an array;
            // material_colour is coString, and offering it an array would name a shape
            // config_value_to_string refuses on the very next call.
            result.rejected.push_back({key, "not a #RRGGBB colour (" + bad_color + ")",
                                       def->type == coStrings
                                           ? "\"#RRGGBB\" or \"#RRGGBBAA\", or an array of them"
                                           : "\"#RRGGBB\" or \"#RRGGBBAA\""});
            continue;
        }
        result.applied.push_back(key);
        if (type != "project")
            result.written.emplace_back(key, config->opt_serialize(key));
    }

    if (type == "project") {
        // The sidebar's bed-type list, as the user picks from it (Plater::priv::on_select_bed_type): the
        // plates that follow the global bed type lose their slice, the bed is drawn anew, and the printer
        // remembers it (app config), which the refresh below saves.
        if (bed_type)
            wxGetApp().sidebar().set_bed_type_accord_combox(*bed_type);
        if (const auto* opt = config->option<ConfigOptionStrings>("filament_colour"))
            for (size_t i = 0; i < opt->values.size(); ++i) {
                // A slot the project did not have before is new, so it counts as changed.
                if (i < colors_before.size() && !OrcaMCP::color_changed(colors_before[i], opt->values[i]))
                    continue;
                bool        flattened = false;
                std::string sync_error;
                if (!sync_filament_color_keys(i, opt->values[i], flattened, sync_error))
                    result.color_errors.push_back(sync_error);
                else if (flattened)
                    result.flattened_slots.push_back(int(i) + 1);
            }
        RefreshAfterProjectConfigChange(written);
    }

    return result;
}

void OrcaMCPPresetConfigUtils::RefreshAfterProjectConfigChange(const OrcaMCP::WrittenValues& written, int only_plate) {
    Plater* plater = wxGetApp().plater();
    // The plater's own reaction to a colour change -- the 3D scene, the object list's colours, both
    // filament lists -- runs only for keys that differ from its config, so it comes first: the line
    // after it copies the colours into that config and would leave nothing to differ.
    DynamicPrintConfig colours;
    colours.apply_only(wxGetApp().preset_bundle->project_config, OrcaMCP::filament_colour_keys(), /*ignore_nonexistent=*/true);
    plater->on_config_change(colours);
    plater->update_filament_colors_in_full_config();
    // What the sidebar's colour picker and the printer sync (Sidebar::sync_ams_list) do after a slot's
    // colour changed, which on_config_change leaves out: the filament combos redraw their swatch, and
    // EVT_FILAMENT_COLOR_CHANGED recalculates that slot's flush volumes when auto-calculation is on.
    // Without it a printer sync showed the new colours in the 3D view and the old ones in the list.
    const std::vector<size_t> recoloured =
        written.changed_slots(wxGetApp().preset_bundle->project_config, OrcaMCP::filament_colour_keys());
    if (!recoloured.empty()) {
        for (PlaterPresetComboBox* combo : wxGetApp().sidebar().combos_filament())
            combo->update();
        for (const size_t slot : recoloured) {
            auto* evt = new wxCommandEvent(EVT_FILAMENT_COLOR_CHANGED);
            evt->SetInt(int(slot));
            wxQueueEvent(plater, evt);
        }
    }
    wxGetApp().sidebar().update_dynamic_filament_list();
    wxGetApp().sidebar().update_mixed_filament_list();
    plater->update_project_dirty_from_presets();
    // Several project_config keys survive a restart only through the per-printer app-config
    // snapshot; see the header. Without this, an MCP write of a filament colour or a flush volume
    // is forgotten the next time OrcaSlicer starts.
    PersistProjectSnapshot();
    // A write that left its values as they were changed nothing the plates were sliced with.
    const bool changed = written.changed_in(wxGetApp().preset_bundle->project_config);
    if (changed && only_plate >= 0)
        OrcaMCP::mark_plate_unsliced(plater->get_partplate_list(), only_plate);
    else if (changed)
        plater->get_partplate_list().invalid_all_slice_result();
    wxPostEvent(&wxGetApp().sidebar(), SimpleEvent(EVT_SCHEDULE_BACKGROUND_PROCESS, &wxGetApp().sidebar()));
}

void OrcaMCPPresetConfigUtils::PersistProjectSnapshot()
{
    wxGetApp().preset_bundle->export_selections(*wxGetApp().app_config);
}

namespace {

// filament_colour alone is only a third of a colour: filament_multi_colour is what the swatch and
// the sync paths read, and filament_colour_type says whether the slot is a gradient. Writing one
// without the others leaves the sidebar showing a different colour from the preview. The encoding
// and the refusals are plan_project_filament_color's; this only holds the config. No refresh
// here -- the callers each already do exactly one.
bool sync_filament_color_keys(size_t                      config_index,
                              const std::vector<std::string>& colors,
                              bool                        gradient,
                              const std::string&          argument,
                              bool&                       flattened,
                              std::string&                error)
{
    DynamicPrintConfig& project     = wxGetApp().preset_bundle->project_config;
    auto*               colour      = project.option<ConfigOptionStrings>("filament_colour");
    auto*               multi       = project.option<ConfigOptionStrings>("filament_multi_colour", true);
    auto*               colour_type = project.option<ConfigOptionStrings>("filament_colour_type", true);

    if (colour == nullptr || config_index >= colour->values.size()) {
        error = "Filament slot " + std::to_string(config_index + 1) + " has no colour entry in the project.";
        return false;
    }
    while (multi->values.size() <= config_index) multi->values.push_back(std::string());
    while (colour_type->values.size() <= config_index) colour_type->values.push_back("1");

    const OrcaMCP::ProjectFilamentColor current{colour->values[config_index],
                                                OrcaMCP::split_multi_colour(multi->values[config_index]),
                                                colour_type->values[config_index]};
    OrcaMCP::ProjectFilamentColor       next;
    if (!OrcaMCP::plan_project_filament_color(current, colors, gradient, argument, next, flattened, error))
        return false;

    std::string joined;
    for (const std::string& color : next.colors)
        joined += (joined.empty() ? "" : " ") + color;

    colour->values[config_index]      = next.head;
    multi->values[config_index]       = joined;
    colour_type->values[config_index] = next.type;
    return true;
}

// apply_config's per-slot follow-up for the `filament_colour` it just wrote. Its colour validator
// (color_option_is_valid) lets an empty value through as "no colour assigned", so an empty write
// takes the keys empty the way this write always did -- only set_filament_color's own `color`
// refuses a value that is not a colour.
bool sync_filament_color_keys(size_t config_index, const std::string& color, bool& flattened, std::string& error)
{
    if (!color.empty())
        return sync_filament_color_keys(config_index, std::vector<std::string>{color}, false, "color", flattened, error);

    DynamicPrintConfig& project     = wxGetApp().preset_bundle->project_config;
    auto*               colour      = project.option<ConfigOptionStrings>("filament_colour");
    auto*               multi       = project.option<ConfigOptionStrings>("filament_multi_colour", true);
    auto*               colour_type = project.option<ConfigOptionStrings>("filament_colour_type", true);
    if (colour == nullptr || config_index >= colour->values.size()) {
        error = "Filament slot " + std::to_string(config_index + 1) + " has no colour entry in the project.";
        return false;
    }
    while (multi->values.size() <= config_index) multi->values.push_back(std::string());
    while (colour_type->values.size() <= config_index) colour_type->values.push_back("1");

    // Clearing a slot that showed a strand leaves it with none: that is a flattening too.
    flattened = OrcaMCP::read_project_filament_color(project, config_index).colors.size() > 1;
    colour->values[config_index]      = std::string();
    multi->values[config_index]       = std::string();
    colour_type->values[config_index] = "1";
    return true;
}

} // namespace

bool OrcaMCPPresetConfigUtils::StageProjectFilamentColor(size_t             config_index,
                                                         const std::string& color,
                                                         bool&              flattened,
                                                         std::string&       error)
{
    return sync_filament_color_keys(config_index, color, flattened, error);
}

bool OrcaMCPPresetConfigUtils::StageProjectFilamentColor(size_t                      config_index,
                                                         const std::vector<std::string>& colors,
                                                         bool                        gradient,
                                                         const std::string&          argument,
                                                         bool&                       flattened,
                                                         std::string&                error)
{
    return sync_filament_color_keys(config_index, colors, gradient, argument, flattened, error);
}

bool OrcaMCPPresetConfigUtils::WriteProjectFilamentColor(size_t             config_index,
                                                         const std::string& color,
                                                         bool&              flattened,
                                                         std::string&       error)
{
    return WriteProjectFilamentColor(config_index, {color}, false, "color", flattened, error);
}

bool OrcaMCPPresetConfigUtils::WriteProjectFilamentColor(size_t                      config_index,
                                                         const std::vector<std::string>& colors,
                                                         bool                        gradient,
                                                         const std::string&          argument,
                                                         bool&                       flattened,
                                                         std::string&                error)
{
    const OrcaMCP::WrittenValues written(wxGetApp().preset_bundle->project_config, OrcaMCP::filament_colour_keys());
    if (!StageProjectFilamentColor(config_index, colors, gradient, argument, flattened, error))
        return false;
    RefreshAfterProjectConfigChange(written);
    return true;
}

namespace {

// upstream's colour for a slot update_selections has no saved colour for (PresetBundle.cpp).
constexpr const char* kPaddedFilamentColor = "#26A69A";

bool same_color(const std::vector<std::string>& colors, size_t i, const std::string& color)
{
    return i < colors.size() && boost::algorithm::iequals(colors[i], color);
}

// The plate's colour per slot, as project_config holds it.
std::vector<std::string> project_filament_colors()
{
    const auto* colors = wxGetApp().preset_bundle->project_config.option<ConfigOptionStrings>("filament_colour");
    return colors != nullptr ? colors->values : std::vector<std::string>();
}

// The colours last saved for `printer`, split the way PresetBundle::update_selections splits them.
std::vector<std::string> saved_filament_colors(const std::string& printer)
{
    const std::string joined = wxGetApp().app_config->get_printer_setting(printer, "filament_colors");
    std::vector<std::string> colors;
    if (!joined.empty())
        boost::algorithm::split(colors, joined, boost::algorithm::is_any_of(","));
    return colors;
}

} // namespace

std::vector<std::string> printer_switch_color_sources(const std::vector<std::string>& before,
                                                      const std::vector<std::string>& after,
                                                      const std::vector<std::string>& saved)
{
    std::vector<std::string> sources;
    for (size_t i = 0; i < after.size(); ++i) {
        if (same_color(before, i, after[i]))
            sources.emplace_back("unchanged");
        else if (same_color(saved, i, after[i]))
            sources.emplace_back("remembered");
        else if (i >= saved.size() && boost::algorithm::iequals(after[i], kPaddedFilamentColor))
            sources.emplace_back("default");
        else
            sources.emplace_back("other");
    }
    return sources;
}

std::string summarize_color_sources(const std::vector<std::string>& sources)
{
    std::string shared;
    for (const std::string& source : sources) {
        if (source == "unchanged")
            continue;
        if (!shared.empty() && shared != source)
            return "mixed";
        shared = source;
    }
    return shared.empty() ? "unchanged" : shared;
}

void OrcaMCPPresetConfigUtils::SelectPreset(const std::string& type, const std::string& presetName) {
    Preset::Type preset_type = GetPresetTypeFromString(type);

    DiscardCurrentPresetChanges(); // Selecting a printer will result in selecting a filament or print preset. So we need to discard changes for all presets in order not to have the "transfer or discard" dialog pop up

    Tab* tab = Slic3r::GUI::wxGetApp().get_tab(preset_type);
    if (tab != nullptr) {
        tab->select_preset(presetName, false, std::string(), false);
    }
}

nlohmann::json OrcaMCPPresetConfigUtils::SelectPrinterPreset(const std::string& name)
{
    PresetBundle* bundle = wxGetApp().preset_bundle;
    // find_preset follows a renamed preset to its current name, which is the one that ends up selected.
    const Preset* preset = bundle->printers.find_preset(name, false);
    if (preset == nullptr)
        return {{"status", "error"}, {"message", "No printer preset named '" + name + "'"}};
    const std::string target = preset->name;

    // Read before the switch: the colours it may replace, and the ones saved for the new printer
    // (a later export_selections overwrites the saved list with whatever the plate then shows).
    const std::vector<std::string> before = project_filament_colors();
    const std::vector<std::string> saved  = saved_filament_colors(target);

    SelectPreset("printer", target);
    if (bundle->printers.get_selected_preset_name() != target)
        return {{"status", "error"}, {"message", "Failed to select printer preset '" + target + "'"}};

    const std::vector<std::string> after   = project_filament_colors();
    const std::vector<std::string> sources = printer_switch_color_sources(before, after, saved);

    nlohmann::json filaments = OrcaMCP::describe_filaments()["filaments"];
    for (size_t i = 0; i < filaments.size() && i < sources.size(); ++i) {
        filaments[i]["color_source"] = sources[i];
        if (i < before.size())
            filaments[i]["previous_color"] = before[i];
    }
    return {{"status", "success"},
            {"printer", target},
            {"colors_source", summarize_color_sources(sources)},
            {"filaments", std::move(filaments)}};
}

std::vector<std::string> OrcaMCPPresetConfigUtils::UnsavedPresetChanges()
{
    PresetBundle&            bundle = *wxGetApp().preset_bundle;
    std::vector<std::string> unsaved;
    for (const auto& [what, presets] : {std::pair<const char*, PresetCollection*>{"print", &bundle.prints},
                                        {"filament", &bundle.filaments},
                                        {"printer", &bundle.printers}}) {
        if (!presets->current_is_dirty())
            continue;
        const std::vector<std::string> keys = presets->current_dirty_options(presets->type() == Preset::TYPE_PRINTER);
        std::string                    listed;
        for (size_t i = 0; i < keys.size() && i < 6; ++i)
            listed += (i == 0 ? "" : ", ") + keys[i];
        if (keys.size() > 6)
            listed += " and " + std::to_string(keys.size() - 6) + " more";
        unsaved.push_back(std::string("the ") + what + " preset '" + presets->get_edited_preset().name + "'" +
                          (listed.empty() ? std::string() : " (" + listed + ")"));
    }
    return unsaved;
}

std::vector<std::string> OrcaMCPPresetConfigUtils::ProjectEmbeddedPresets()
{
    return OrcaMCP::project_preset_names(*wxGetApp().preset_bundle);
}

nlohmann::json OrcaMCPPresetConfigUtils::InstallPresets(const OrcaMCP::PresetInstallPlan& plan)
{
    GUI_App&      app    = wxGetApp();
    PresetBundle& bundle = *app.preset_bundle;
    AppConfig&    config = *app.app_config;
    auto filament_section = [&config]() {
        return config.has_section(AppConfig::SECTION_FILAMENTS) ? config.get_section(AppConfig::SECTION_FILAMENTS)
                                                                : std::map<std::string, std::string>();
    };

    const auto selection = [&bundle]() {
        return OrcaMCP::PresetSelection{bundle.printers.get_selected_preset_name(), bundle.prints.get_selected_preset_name(),
                                        bundle.filament_presets};
    };
    const OrcaMCP::PresetSelection           selection_before = selection();
    const DynamicPrintConfig                 project_before   = bundle.project_config;
    const std::map<std::string, std::string> filaments_before = filament_section();
    std::vector<std::string>                 vendors_added;
    for (const auto& [vendor, models] : plan.vendors)
        if (!is_vendor_installed(vendor))
            vendors_added.push_back(vendor);

    // As the Setup Wizard does before it opens: the reload that ends the install restores the selections
    // from the app config.
    bundle.export_selections(config);
    if (!bundle.apply_vendor_config(plan.vendors, plan.filaments, &config, /*overwrite=*/false))
        return {{"status", "error"},
                {"message", "The app could not lay a vendor's profiles into its data folder (its log says why); nothing was installed"}};
    // The reload gave every slot extruder 1 (load_selections): the project's own maps go back.
    const std::vector<std::string> maps_restored = OrcaMCP::restore_filament_maps(project_before, bundle.project_config);
    // What the Setup Wizard's Finish runs after (GUI_App::run_wizard), and the save the cloud sync makes.
    app.load_current_presets();
    app.update_publish_status();
    app.mainframe->refresh_plugin_tips();
    config.save();

    nlohmann::json printers = nlohmann::json::array();
    for (const OrcaMCP::CatalogPrinter& printer : plan.printers) {
        OrcaMCP::CatalogPrinter now = printer;
        const Preset*           preset = bundle.printers.find_preset(printer.name, false);
        now.installed                  = preset != nullptr && preset->is_visible;
        printers.push_back(OrcaMCP::catalog_printer_json(now));
    }
    nlohmann::json filaments_enabled = nlohmann::json::array();
    for (const auto& [name, value] : filament_section())
        if (filaments_before.count(name) == 0)
            filaments_enabled.push_back(name);

    const nlohmann::json selection_changed = OrcaMCP::selection_changes(selection_before, selection());
    nlohmann::json answer = {{"status", "success"},
                             {"changed", true},
                             {"installed", {{"printers", printers}, {"filaments", plan.filament_names}}},
                             {"already_installed", plan.already_installed},
                             {"vendors_added", vendors_added},
                             {"filaments_enabled", filaments_enabled},
                             {"selected_printer", bundle.printers.get_selected_preset_name()},
                             {"selection_kept", selection_changed.empty()},
                             {"filament_maps_restored", maps_restored},
                             {"project_settings_changed", project_before.diff(bundle.project_config)},
                             {"filaments", OrcaMCP::describe_filaments()["filaments"]}};
    if (!selection_changed.empty())
        answer["selection_changed"] = selection_changed;
    std::vector<std::string> printer_names;
    for (const OrcaMCP::CatalogPrinter& printer : plan.printers)
        printer_names.push_back(printer.name);
    OrcaMCP::add_next_steps(answer, OrcaMCP::installed_printer_next_steps(printer_names));
    return answer;
}

std::string OrcaMCPPresetConfigUtils::FilamentSlotPresetError(const std::string& presetName)
{
    PresetBundle* bundle = wxGetApp().preset_bundle;
    // Looking the name up in the filaments collection is what makes it "a filament preset";
    // a print/printer preset name simply is not found here.
    const Preset* preset = bundle->filaments.find_preset(presetName, false);
    if (preset == nullptr)
        return "Filament preset '" + presetName + "' not found";
    if (!preset->is_compatible)
        return "Filament preset '" + presetName + "' is not compatible with the selected printer '" +
               bundle->printers.get_selected_preset_name() + "'";
    return std::string();
}

bool OrcaMCPPresetConfigUtils::SelectFilamentSlotPreset(int slot, const std::string& presetName, std::string& error)
{
    PresetBundle* bundle = wxGetApp().preset_bundle;
    const int slot_count = int(bundle->filament_presets.size());
    if (slot < 1 || slot > slot_count) {
        error = "slot " + std::to_string(slot) + " out of range 1.." + std::to_string(slot_count);
        return false;
    }
    error = FilamentSlotPresetError(presetName);
    if (!error.empty())
        return false;

    // Everything below mirrors the TYPE_FILAMENT branch of Plater::priv::on_select_preset(),
    // i.e. what picking the preset in the sidebar's filament combo does. Deliberately not the
    // filament tab: the tab edits whichever single slot it happens to be on.
    const size_t idx = size_t(slot - 1);
    Plater*  plater  = wxGetApp().plater();
    Sidebar& sidebar = wxGetApp().sidebar();

    bundle->set_filament_preset(idx, presetName);
    plater->update_project_dirty_from_presets();
    PersistProjectSnapshot();
    sidebar.update_dynamic_filament_list();
    plater->on_filament_change(idx);

    // combos_filament() holds only the physical slots, and each combo carries the project_config
    // index it edits -- so with a mixed slot present, position and index are not the same thing.
    for (PlaterPresetComboBox* combo : sidebar.combos_filament())
        if (combo != nullptr && combo->get_filament_idx() == int(idx)) {
            combo->update();
            break;
        }

    // A single-filament printer takes PresetBundle::full_fff_config()'s num_filaments <= 1
    // branch, which reads the filament tab's edited preset rather than filament_presets[0], so
    // there the tab has to follow the slot -- exactly what on_select_preset does when the
    // sidebar is not multi-filament.
    if (!sidebar.is_multifilament()) {
        if (Tab* tab = wxGetApp().get_tab(Preset::Type::TYPE_FILAMENT))
            tab->select_preset(presetName, false, std::string(), false);
    }

    // Pushes the new filament config into the plater and reschedules the background process.
    plater->on_config_change(bundle->full_config());

    if (wxGetApp().app_config->get("auto_calculate_flush") == "all")
        sidebar.auto_calc_flushing_volumes(int(idx));

    for (PartPlate* plate : plater->get_partplate_list().get_plate_list())
        plate->update_slice_result_valid_state(false);

    return true;
}

Preset::Type OrcaMCPPresetConfigUtils::GetPresetTypeFromString(const std::string& type) {
    if (type == "print") {
        return Preset::Type::TYPE_PRINT;
    } else if (type == "filament") {
        return Preset::Type::TYPE_FILAMENT;
    } else if (type == "printer") {
        return Preset::Type::TYPE_PRINTER;
    } else {
        BOOST_LOG_TRIVIAL(error) << "GetPresetTypeFromString: invalid type parameter: " << type;
        throw std::runtime_error("Invalid preset type: " + type + ". Must be 'print', 'filament', or 'printer'.");
    }
}

PresetCollection* OrcaMCPPresetConfigUtils::GetPresetCollection(Preset::Type type) {
    PresetBundle* bundle = wxGetApp().preset_bundle;
    if (!bundle) {
        throw std::runtime_error("Preset bundle not available");
    }

    switch (type) {
        case Preset::Type::TYPE_PRINT:
            return &bundle->prints;
        case Preset::Type::TYPE_FILAMENT:
            return &bundle->filaments;
        case Preset::Type::TYPE_PRINTER:
            return &bundle->printers;
        default:
            throw std::runtime_error("Unsupported preset type");
    }
}

void OrcaMCPPresetConfigUtils::ClonePreset(const std::string& type, const std::string& sourceName, const std::string& newName) {
    Preset::Type preset_type = GetPresetTypeFromString(type);
    PresetCollection* presets = GetPresetCollection(preset_type);

    // Find source preset
    const Preset* source = presets->find_preset(sourceName, false);
    if (!source) {
        throw std::runtime_error("Source preset '" + sourceName + "' not found");
    }

    // Check if target name already exists
    if (presets->find_preset(newName, false)) {
        throw std::runtime_error("Preset '" + newName + "' already exists");
    }

    // Clone the preset
    std::vector<Preset const*> to_clone = { source };
    std::vector<std::string> failures;

    bool success = presets->clone_presets(to_clone, failures,
        [&newName](Preset& p, Preset::Type& t) {
            p.name = newName;
        });

    if (!success || !failures.empty()) {
        std::string error_msg = "Failed to clone preset";
        if (!failures.empty()) {
            error_msg += ": " + failures[0];
        }
        throw std::runtime_error(error_msg);
    }

    UpdatePresetTabs();
}

std::string OrcaMCPPresetConfigUtils::SavePreset(const std::string& type, const std::string& name) {
    Preset::Type preset_type = GetPresetTypeFromString(type);
    Tab* tab = wxGetApp().get_tab(preset_type);
    if (!tab) {
        throw std::runtime_error("Tab not found for type: " + type);
    }

    PresetCollection* presets = tab->get_presets();
    if (!presets) {
        throw std::runtime_error("Preset collection not available");
    }

    const Preset& edited = presets->get_edited_preset();

    // Determine the name to save as
    std::string save_name = name.empty() ? edited.name : name;

    // Check if we're trying to overwrite a system preset
    const Preset* existing = presets->find_preset(save_name, false);
    if (existing && (existing->is_system || existing->is_default)) {
        throw std::runtime_error("Cannot overwrite system preset '" + save_name + "'. Use a different name.");
    }

    // The settings tab's own Save with the name given (no name dialog): what saving from the GUI does after
    // the file is written -- a filament preset saved from a system one made compatible with the selected
    // printer only, every filament slot on the old preset moved to the new name, the plater's selectors and
    // the dependent tabs refreshed. Writing the file alone left the slots on the old preset, which no longer
    // carried the change.
    const std::string before = edited.name;
    tab->save_preset(save_name);
    if (presets->find_preset(save_name, false) == nullptr || presets->get_edited_preset().name != save_name)
        throw std::runtime_error("The app did not save the " + type + " preset as '" + save_name + "'" +
                                 (before == save_name ? std::string() : " (still '" + before + "')"));
    return save_name;
}

void OrcaMCPPresetConfigUtils::DeletePreset(const std::string& type, const std::string& name) {
    Preset::Type preset_type = GetPresetTypeFromString(type);
    PresetCollection* presets = GetPresetCollection(preset_type);

    // Find the preset
    const Preset* preset = presets->find_preset(name, false);
    if (!preset) {
        throw std::runtime_error("Preset '" + name + "' not found");
    }

    // Cannot delete system or default presets
    if (preset->is_system || preset->is_default) {
        throw std::runtime_error("Cannot delete system preset '" + name + "'");
    }

    // Check if it's a base preset with dependent children
    bool has_dependents = false;
    for (const Preset& p : presets->get_presets()) {
        if (p.inherits() == name) {
            has_dependents = true;
            break;
        }
    }
    if (has_dependents) {
        throw std::runtime_error("Cannot delete preset '" + name + "' - it has dependent presets that inherit from it");
    }

    // Delete the preset
    bool success = presets->delete_preset(name);
    if (!success) {
        throw std::runtime_error("Failed to delete preset '" + name + "'");
    }

    UpdatePresetTabs();
}

void OrcaMCPPresetConfigUtils::ResetPreset(const std::string& type) {
    Preset::Type preset_type = GetPresetTypeFromString(type);
    Tab* tab = wxGetApp().get_tab(preset_type);
    if (!tab) {
        throw std::runtime_error("Tab not found for type: " + type);
    }

    PresetCollection* presets = tab->get_presets();
    if (!presets) {
        throw std::runtime_error("Preset collection not available");
    }

    // Check if there are unsaved changes
    const bool deep_compare = (preset_type == Preset::TYPE_PRINTER || preset_type == Preset::TYPE_SLA_MATERIAL);
    if (!presets->current_is_dirty()) {
        throw std::runtime_error("No unsaved changes to discard for " + type + " preset");
    }

    // Discard changes - revert to the selected preset's last saved state
    presets->discard_current_changes();

    // Update UI
    tab->reload_config();
    tab->update();
    tab->update_dirty();
}

}} // namespace Slic3r::GUI
