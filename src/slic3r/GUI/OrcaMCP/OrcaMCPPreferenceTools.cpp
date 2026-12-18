// src/slic3r/GUI/OrcaMCP/OrcaMCPPreferenceTools.cpp
//
// get_preferences and set_preferences: the Preferences dialog's preferences, read and written through upstream's one
// table of them (Ops::preferences(), GUI/Operations/PreferenceOps), which the dialog builds its rows from and upstream's
// own MCP server reads and writes through: the colour-blind colour sets, the 12-hour clock and every other row.
#include "OrcaMCPServer.hpp"
#include "OrcaMCPCommon.hpp"
#include "OrcaMCPNextSteps.hpp"

#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/Mcp/McpTools.hpp"
#include "slic3r/GUI/Operations/PreferenceOps.hpp"
#include "libslic3r/AppConfig.hpp"

#include <map>
#include <string>
#include <vector>

using namespace Slic3r;
using namespace Slic3r::GUI;
using namespace Slic3r::GUI::OrcaMCP;

namespace {

const std::vector<std::string>& preference_tabs()
{
    static const std::vector<std::string> tabs = {"general", "files", "behaviour", "control", "graphics", "online", "developer"};
    return tabs;
}

// The refusal in words an agent acts on: what is wrong, and the names that help (similar keys, a choice's values, a
// range).
nlohmann::json refusal_response(const Ops::Refusal& refusal)
{
    nlohmann::json answer = error_response(refusal.english());
    answer["code"]        = refusal.code;
    if (!refusal.names.empty()) {
        const std::string code = refusal.code;
        answer[code == "not_a_preference" ? "similar" : code == "no_such_choice" ? "choices" : code == "out_of_range" ? "range" : "keys"] =
            refusal.names;
    }
    add_next_steps(answer, preference_refusal_next_steps(refusal.code));
    return answer;
}

nlohmann::json changes_json(const Ops::PreferenceChanges& changes, const std::vector<Ops::Preference>& table)
{
    nlohmann::json changed = nlohmann::json::array();
    bool           restart = false;
    for (const Ops::PreferenceChange& c : changes.changed) {
        const Ops::Preference& p    = *Ops::find_preference(table, c.key);
        nlohmann::json         item = {{"key", c.key}, {"before", Ops::preference_value(p, c.before)}, {"after", Ops::preference_value(p, c.after)}};
        if (!c.stored_before)
            item["stored_before"] = false;
        if (p.restart_needed) {
            item["restart_needed"] = true;
            restart                = true;
        }
        changed.push_back(std::move(item));
    }
    nlohmann::json answer = {{"status", "success"}, {"changed", std::move(changed)}, {"unchanged", changes.unchanged}};
    if (restart)
        answer["note"] = "the preferences marked restart_needed are saved and take effect when OrcaMCP next starts";
    return answer;
}

nlohmann::json get_preferences_on_main_thread(const nlohmann::json& params)
{
    if (params.contains("tab")) {
        const nlohmann::json& tab  = params.at("tab");
        const auto&           tabs = preference_tabs();
        if (!tab.is_string() || std::find(tabs.begin(), tabs.end(), tab.get<std::string>()) == tabs.end())
            return error_response("tab must be one of general, files, behaviour, control, graphics, online, developer");
    }
    if (params.contains("keys")) {
        const nlohmann::json& keys = params.at("keys");
        if (!keys.is_array() || std::any_of(keys.begin(), keys.end(), [](const nlohmann::json& k) { return !k.is_string(); }))
            return error_response("keys must be a list of preference keys, e.g. [\"ui_color_set\"]");
    }
    nlohmann::json args = nlohmann::json::object();
    for (const char* key : {"tab", "keys"})
        if (params.contains(key))
            args[key] = params.at(key);
    nlohmann::json answer = Mcp::preferences_settings(*wxGetApp().app_config, Ops::shown_preferences(), args, Ops::shown_texts());
    answer["status"]      = "success";
    return answer;
}

nlohmann::json set_preferences_on_main_thread(const nlohmann::json& params)
{
    const nlohmann::json& values = params.at("values");
    if (!values.is_object() || values.empty())
        return error_response("values must name one or more preferences, {key: value}, e.g. {\"ui_color_set\": \"deutan\"}");
    std::map<std::string, nlohmann::json> asked;
    for (const auto& [key, value] : values.items())
        asked[key] = value;
    McpDialogSuppressionGuard                  guard;
    const std::vector<Ops::Preference>         table = Ops::shown_preferences();
    const Ops::Outcome<Ops::PreferenceChanges> done  = Ops::set_preferences(asked);
    if (!done)
        return refusal_response(done.refusal());
    return guard.report(changes_json(done.value(), table));
}

} // namespace

void OrcaMCPServer::register_preference_tools()
{
    register_tool({
        "get_preferences",
        ToolCategory::Config,
        "Read the app's preferences",
        "Read the app's preferences as the Preferences dialog shows them (not print, filament or printer settings: "
        "get_config_values reads those). With no argument, every preference it shows, tab by tab in its order, each with "
        "key, tab, section and label (the row's title, in English), kind (checkbox, choice, number or text), value (what "
        "the dialog shows: true or false for a checkbox, a number for a number field), a choice's choices ({value, label}; "
        "set_preferences takes the value), a number's min and max, stored: false where nothing is stored and the value is "
        "the one the dialog shows then, restart_needed: true for one read at the next start, and refused, the reason, for "
        "one set_preferences does not write. Among them: ui_color_set (the colour-blind friendly colour sets of the "
        "preview's scales and the painting, measure and cut tools), use_12h_time_format, the theme, units, behaviour on "
        "load. keys and tab narrow the list; a named key the dialog does not show is read as the app's configuration "
        "stores it, and one that is neither is listed under unknown_keys.",
        {
            {"type", "object"},
            {"properties", {
                {"keys", {{"type", "array"}, {"items", {{"type", "string"}}},
                          {"description", "Preference keys, e.g. [\"ui_color_set\", \"use_12h_time_format\"]"}}},
                {"tab", {{"type", "string"}, {"enum", preference_tabs()}, {"description", "The Preferences dialog's tab"}}}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([&params]() -> nlohmann::json { return get_preferences_on_main_thread(params); });
        }
    });

    register_tool({
        "set_preferences",
        ToolCategory::Config,
        "Change the app's preferences",
        "Change the app's preferences as their controls in the Preferences dialog do: values {key: value}, a checkbox as "
        "true or false, a choice as one of its values, a number within its range, as get_preferences lists them (e.g. "
        "{\"ui_color_set\": \"deutan\"} for the green-weak colour-blind set, {\"use_12h_time_format\": true}). All are "
        "checked first and written together, so nothing changes if one is refused; then each does what its control does "
        "(the preview redrawn in the new colours, the sidebar's lists, the theme, ...), and those get_preferences marks "
        "restart_needed are saved and take effect at the next start. A key already at the value given is left as it is "
        "(unchanged). Refused, with the reason: a key the dialog does not show, and those get_preferences marks refused "
        "(their control opens a dialog, restarts the app, signs out or reaches outside it: the language, the login region, "
        "the network plug-in, file associations, the MCP server's switch and port). Not in the undo history. The answer: "
        "changed, [{key, before, after}] typed as get_preferences gives them, and unchanged, the keys already so.",
        {
            {"type", "object"},
            {"properties", {
                {"values", {{"type", "object"},
                            {"description", "{key: value}, e.g. {\"ui_color_set\": \"protan\", \"use_12h_time_format\": true}"}}}
            }},
            {"required", {"values"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([&params]() -> nlohmann::json { return set_preferences_on_main_thread(params); });
        }
    });
}
