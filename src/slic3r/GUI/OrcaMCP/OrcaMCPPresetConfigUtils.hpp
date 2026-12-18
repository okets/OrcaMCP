#ifndef slic3r_GUI_OrcaMCPPresetConfigUtils_hpp_
#define slic3r_GUI_OrcaMCPPresetConfigUtils_hpp_

#include <nlohmann/json.hpp>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "libslic3r/Preset.hpp"
#include "libslic3r/PrintConfig.hpp"

namespace Slic3r { namespace GUI {

namespace OrcaMCP {

// The values a call is about to write into a config, copied before it writes them, so it can tell
// afterwards whether it changed anything: a plain comparison of those keys, nothing else. A key the
// config lacks before and has after, or the other way round, counts as changed.
class WrittenValues
{
public:
    WrittenValues(const DynamicPrintConfig& config, const std::vector<std::string>& keys);
    bool changed_in(const DynamicPrintConfig& config) const;
    // The indices of the vector options among `keys` whose value in `config` differs from the one
    // recorded, or that `config` has and the record had not: for the filament colour keys, the slots
    // whose colour a write changed. Each index once, ascending.
    std::vector<size_t> changed_slots(const DynamicPrintConfig& config, const std::vector<std::string>& keys) const;

private:
    std::vector<std::pair<std::string, std::unique_ptr<ConfigOption>>> m_before;
};

// The keys one slot's colour is written through, together (the sidebar's colour picker,
// PlaterPresetComboBox::sync_colour_config).
const std::vector<std::string>& filament_colour_keys();

struct PresetInstallPlan;

// One filament slot's colour as project_config keeps it: the three keys the sidebar's colour picker
// writes together (PlaterPresetComboBox::sync_colour_config).
struct ProjectFilamentColor
{
    std::string head;                // filament_colour: the first colour, what the list and the swatch lead with
    std::vector<std::string> colors; // filament_multi_colour split on its spaces; one colour is a solid
    std::string type;                // filament_colour_type: "0" blends the colours (gradient), "1" prints them side by side
};

// The picker's own words for what a slot's colour is: "solid", "coextruded", "gradient". A slot is
// multi-colour only when it actually holds two or more colours, the way filament_color_picker_value
// (PresetComboBoxes.cpp) reads it -- filament_colour_type "1" covers both a solid and a co-extruded.
std::string filament_color_kind(const ProjectFilamentColor& color);

// One slot's three keys as they are now. An empty multi entry reads as the head colour alone, as
// the picker's reader does. Pure over a config; no app.
ProjectFilamentColor read_project_filament_color(const DynamicPrintConfig& project, size_t config_index);

// What the picker's write would make of a request {colors, gradient}, as of upstream #17541 (a slot
// takes one solid colour, two to COLOR_PICKER_MAX_GRADIENT_COLORS co-extruded colours side by side
// along the strand, or the same spread as a gradient blend): the head is the first colour, the
// colours join with a single space, and filament_colour_type is "0" for a gradient, "1" otherwise.
// Colours are validated (#RRGGBB or #RRGGBBAA) and upper-cased on the way in. `argument` names the
// caller's argument in a refusal: "color" asks for exactly one colour, "colors" for two or more.
// `flattened` says `current` held more than one colour and this write leaves the slot with one.
// Returns false with `error` naming what to send and `next` untouched. Pure; no app.
bool plan_project_filament_color(const ProjectFilamentColor&  current,
                                 const std::vector<std::string>& colors,
                                 bool                         gradient,
                                 const std::string&           argument,
                                 ProjectFilamentColor&        next,
                                 bool&                        flattened,
                                 std::string&                 error);

} // namespace OrcaMCP

// What get_presets was asked for. The full preset list with every config key is ~1.9 MB, which no
// MCP client can take in one response, so a query narrows it: `summary` (the default) drops the
// per-preset config blob and keeps the identifying fields, and the filters cut the list down to
// what the caller is actually looking for.
struct PresetQuery
{
    std::string vendor;        // case-insensitive substring of the preset's vendor, empty = any
    std::string name_contains; // case-insensitive substring of the preset name, empty = any
    bool        summary = true;
    // Presets returned per type. Even at summary: true the unfiltered response was ~54,600
    // characters -- over an MCP client's per-result limit, so the tool built to be answerable
    // still could not be answered. -1 means "the default for this summary"; 0 means no cap.
    int         limit = -1;
};

// Pure: the two text filters, applied the way a person means them (case-insensitive "contains").
// An empty filter matches everything, including a preset with no vendor at all.
bool preset_query_matches(const std::string& name, const std::string& vendor, const PresetQuery& query);

// Where each slot's colour came from in a switch of printer preset, observed by comparing the
// plate's colours `before` and `after` it against `saved`, the colours last saved for the new printer
// (app config, printer setting filament_colors). With Remember printer configuration on,
// Tab::select_preset runs PresetBundle::update_selections, which replaces the colours with `saved`
// and pads a slot it does not cover with #26A69A. Per slot: "unchanged" (the colour it had before),
// "remembered" (the saved one), "default" (the padding), or "other". Case-insensitive. Pure.
std::vector<std::string> printer_switch_color_sources(const std::vector<std::string>& before,
                                                      const std::vector<std::string>& after,
                                                      const std::vector<std::string>& saved);

// The switch as one word: "unchanged" when no slot changed, the one source every changed slot shares
// ("remembered", "default" or "other"), or "mixed". Pure.
std::string summarize_color_sources(const std::vector<std::string>& sources);

// How many presets of one type the query matched, and how many of them the response carries.
// They differ only when the cap truncated the list -- and the true total is the number a caller
// needs to know its filter was too wide, which is exactly what a truncated array cannot tell it.
struct PresetListCount
{
    int matched  = 0;
    int returned = 0;
};

// The per-type cap actually applied: the caller's `limit` when it gave one (0 = no cap), else 25
// summary rows or 5 full-config rows -- a full-config row is roughly 5.7 KB against a summary
// row's 164 characters, so the same count is not the same response size.
int preset_query_effective_limit(int requested_limit, bool summary);

// The one-line hint a truncated response carries, naming the filters that would narrow it.
// Empty when nothing was dropped.
std::string preset_truncation_hint(const std::map<std::string, PresetListCount>& counts);

// Whether the cap dropped anything from any type in `counts`. The response's `query.truncated`
// flag needs it as a bool; preset_truncation_hint asks the same question per type while building
// its text, and returns "" exactly when this returns false.
bool preset_list_truncated(const std::map<std::string, PresetListCount>& counts);

// Parses get_presets' `limit` argument out of the raw request params. Absent leaves `limit`
// at the -1 sentinel (this query's default for its `summary`) and returns success ("").
// Present values must be a non-negative integer; anything else is a request error, returned
// as the message to send back verbatim. Pure and free of the MCP dispatch machinery so the
// decision -- not just the arithmetic it feeds -- has a unit test.
std::string parse_preset_limit_param(const nlohmann::json& params, int& limit);

// One JSON value from a tool call, turned into the text ConfigOption::deserialize expects.
struct ConfigValueText
{
    bool        ok = false;
    std::string text;    // meaningful only when ok
    std::string reason;  // meaningful only when !ok
};

// get_valid_config_keys advertises list-typed keys as "strings" / "ints" / "bools" / "floats", so
// an array is the obvious thing for a caller to send -- but dumping the array and handing the
// literal text to deserialize does not fail loudly. ConfigOptionStrings stores the whole "[...]"
// as one string (Config.cpp:149 finds no ';'), and ConfigOptionFloats stores 0 for the element
// carrying the '[' and returns true anyway (Config.hpp:935). Both are silent corruption.
//
// So the shape is decided here, from the option's declared type, before anything is written. The
// separator is not one separator: ConfigOptionStrings splits on ';' (via unescape_strings_cstyle),
// while ConfigOptionInts (Config.hpp:1089), ConfigOptionFloats (Config.hpp:911) and
// ConfigOptionBools (Config.hpp:1959) split on ','.
ConfigValueText config_value_to_string(const nlohmann::json& value, ConfigOptionType type);

// What a caller should have sent for an option of this type, phrased for an error message.
std::string config_value_expected_shape(ConfigOptionType type);

// Result of applying a batch of settings for one {type, settings} item.
// `error` is non-empty only for a structural failure (unknown type / no tab);
// per-key failures are reported via `invalid` instead of aborting the whole item.
struct ApplyConfigResult {
    std::vector<std::string> applied;
    std::vector<std::string> invalid;
    std::string error;
    // Writing filament_colour gives each changed slot the colour picker's three-key treatment, and
    // that replaces a gradient with one flat colour. `flattened_slots` holds the 1-based slots that
    // happened to, so the caller can say what it did instead of the spool quietly losing its second
    // colour; `color_errors` holds the reason for any slot whose three keys could not be written.
    std::vector<int> flattened_slots;
    std::vector<std::string> color_errors;

    // "No such key" and "that value was not accepted" are different problems for a caller: one is
    // a typo, the other is a shape it can correct. `invalid` stays the union of the two, because
    // OrcaMCPPrinterUtils::save_physical_printer_preset already reads it as "anything that failed".
    struct RejectedValue
    {
        std::string key;
        std::string reason;    // what went wrong with this value
        std::string expected;  // the shape that would have been accepted
    };
    std::vector<std::string>   unknown;
    std::vector<RejectedValue> rejected;
    // Each key written into a preset (types print, filament, printer), with its value as written: the
    // settings' own rules (ConfigManipulation, run by UpdatePresetTabs) may change it right after.
    std::vector<std::pair<std::string, std::string>> written;
};

class OrcaMCPPresetConfigUtils {
public:
    static nlohmann::json PresetToJson(const Preset* preset, bool is_selected, const PresetQuery& query);
    static nlohmann::json PresetsToJson(const std::vector<std::pair<const Preset*, bool>>& presets,
                                        const PresetQuery& query, PresetListCount& count);
    // Only presets the tab's combo box lists, i.e. the visible ones compatible with the selected
    // printer, filtered by `query` and capped by its limit. `count` reports both totals.
    static nlohmann::json GetPresetsJson(Preset::Type type, const PresetQuery& query, PresetListCount& count);
    static nlohmann::json GetAllPresetJson(const PresetQuery& query,
                                           std::map<std::string, PresetListCount>& counts);
    static nlohmann::json GetAllEditedPresetJson();
    static nlohmann::json GetEditedPresetJson(Preset::Type type);
    static void DiscardCurrentPresetChanges();
    static void UpdatePresetTabs();
    // After UpdatePresetTabs: the keys of `written` (ApplyConfigResult::written) whose value the settings'
    // own rules changed since, each with what it is now. Main thread.
    static std::vector<ApplyConfigResult::RejectedValue> ChangedAfterWrite(const std::string& type,
                                                                            const std::vector<std::pair<std::string, std::string>>& written);
    // item = {"type": "print"|"filament"|"printer"|"project", "settings": {key: value, ...}}
    static ApplyConfigResult ApplyConfig(const nlohmann::json& item);
    // Refreshes derived UI/state after a direct write to preset_bundle->project_config
    // (filament colors, dynamic/mixed filament lists, project-dirty flag, background process) and
    // persists it with export_selections.
    //
    // The persistence is not optional bookkeeping. Several project_config keys -- filament_colour,
    // filament_multi_colour, filament_colour_type, flush_volumes_matrix/vector, flush_multiplier
    // and the mixed-filament metadata -- live *only* in the per-printer app-config snapshot between
    // sessions (PresetBundle::export_selections / load_selections). A write that skips it looks
    // right until the next restart and then silently reverts, which is exactly the kind of stale
    // project this whole area exists to prevent. Every GUI path that writes one of those keys
    // (the filament colour picker, the wipe-tower dialog, Sidebar::auto_calc_flushing_volumes)
    // calls export_selections, so every MCP path must too.
    //
    // The change reaches a plate's Print only when that plate is next applied, so the plates it
    // touches are marked not sliced (OrcaMCP::mark_object_plates_unsliced says why): every plate, or
    // only `only_plate` for a key that is one plate's own (its prime tower position). `written` holds
    // the values the call wrote as they were before: a write that left them as they were (the colour
    // or matrix a slot already had) marks no plate, so a call that changes nothing keeps every slice.
    static void RefreshAfterProjectConfigChange(const OrcaMCP::WrittenValues& written, int only_plate = -1);

    // Saves that per-printer snapshot (PresetBundle::export_selections) for the selected printer: the
    // one place every MCP write of those keys persists them. It is also where a printer switch takes
    // the plate's filament colours from when remember_printer_config is on (Tab::select_preset ->
    // PresetBundle::update_selections), so a colour written without it is replaced by the older
    // snapshot on the next switch back to this printer.
    static void PersistProjectSnapshot();


    // Sets one filament slot's colour the way the sidebar's own colour picker does
    // (PlaterPresetComboBox::sync_colour_config): filament_colour, filament_multi_colour and
    // filament_colour_type together, then RefreshAfterProjectConfigChange(). `config_index` is the
    // 0-based project_config index, NOT a position in combos_filament() -- that list holds only the
    // physical slots, so the two differ as soon as a mixed slot exists.
    // `flattened` comes back true when the slot held more than one colour (a gradient or a
    // co-extruded strand) that this replaced with one flat colour. Returns false with `error` set
    // and nothing written on a bad index or a request plan_project_filament_color refuses.
    static bool WriteProjectFilamentColor(size_t config_index, const std::string& color, bool& flattened,
                                          std::string& error);
    // The same write for a multi-colour request: `colors` become the slot's colours as the picker
    // writes them (a gradient blends, otherwise they print co-extruded), `argument` naming the
    // caller's argument in the refusals.
    static bool WriteProjectFilamentColor(size_t config_index, const std::vector<std::string>& colors, bool gradient,
                                          const std::string& argument, bool& flattened, std::string& error);
    // The same write, without the refresh, for a caller changing several slots at once: stage each
    // slot, then call RefreshAfterProjectConfigChange() exactly once. Matching a four-slot material
    // station otherwise rebuilt both filament lists, re-evaluated the project's dirty state and
    // rewrote the app config once per slot, for one user action.
    //
    // That final call is not optional. export_selections lives inside it and is the only thing that
    // makes any of these three keys survive a restart, so a batch that skips it looks right until
    // the next launch and then silently reverts.
    static bool StageProjectFilamentColor(size_t config_index, const std::string& color, bool& flattened,
                                          std::string& error);
    static bool StageProjectFilamentColor(size_t config_index, const std::vector<std::string>& colors, bool gradient,
                                          const std::string& argument, bool& flattened, std::string& error);
    static void SelectPreset(const std::string& type, const std::string& presetName);
    // Switches the printer preset as SelectPreset does and reports what the switch left in the plate's
    // filament slots, which upstream may have replaced (see printer_switch_color_sources):
    //   {"status": "success", "printer": <name>,
    //    "colors_source": "unchanged"|"remembered"|"default"|"other"|"mixed",
    //    "filaments": [{slot, preset, type, color, color_source, previous_color, ...}]}
    // or {"status": "error", "message": ...} when no printer preset has that name or it did not take.
    // Main thread only.
    static nlohmann::json SelectPrinterPreset(const std::string& name);
    // Sets one filament slot (1-based) to `presetName`, mirroring the sidebar filament combo
    // (Plater::priv::on_select_preset's TYPE_FILAMENT branch) instead of the filament tab, so a
    // multi-filament printer can have each slot targeted individually. Validates the slot range
    // and that the preset exists as a filament preset compatible with the selected printer;
    // returns false with `error` set and nothing changed otherwise. Main thread only.
    static bool SelectFilamentSlotPreset(int slot, const std::string& presetName, std::string& error);
    // The presets with unsaved changes, one line each: "the print preset '0.20mm Standard' (layer_height, ...)".
    static std::vector<std::string> UnsavedPresetChanges();
    // The presets the project carries of its own (a 3MF's), one line each: "the printer preset 'X'".
    static std::vector<std::string> ProjectEmbeddedPresets();
    // Installs `plan` as the Setup Wizard's Finish does (PresetBundle::apply_vendor_config, in the merge mode
    // the cloud sync uses, then what GUI_App::run_wizard runs after it) and answers install_presets. Call only
    // after install_refusal passed. Main thread.
    static nlohmann::json InstallPresets(const OrcaMCP::PresetInstallPlan& plan);
    // Why `presetName` cannot go in a filament slot: no filament preset of that name, or one the selected
    // printer does not take. Empty when it can.
    static std::string FilamentSlotPresetError(const std::string& presetName);

    // Preset management tools
    static void ClonePreset(const std::string& type, const std::string& sourceName, const std::string& newName);
    // Saves the edited preset of `type` as the settings tab's Save does, under `name` or its own; returns the
    // name it was saved as. Throws when it cannot.
    static std::string SavePreset(const std::string& type, const std::string& name = "");
    static void DeletePreset(const std::string& type, const std::string& name);
    static void ResetPreset(const std::string& type);

private:
    static Preset::Type GetPresetTypeFromString(const std::string& type);
    static PresetCollection* GetPresetCollection(Preset::Type type);
};

}} // namespace Slic3r::GUI

#endif