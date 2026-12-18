#include "OrcaMCPServer.hpp"
#include <algorithm>
#include <chrono>
#include <boost/format.hpp>
#include "OrcaMCPCommon.hpp"
#include "OrcaMCPMeshHealth.hpp"
#include "OrcaMCPPresetConfigUtils.hpp"
#include "OrcaMCPPlateUtils.hpp"
#include "OrcaMCPImageFiles.hpp"
#include "OrcaMCPInstanceRegistry.hpp"
#include "OrcaMCPPartEdits.hpp"
#include "OrcaMCPArrangeTools.hpp"
#include "OrcaMCPExports.hpp"
#include "OrcaMCPExportTools.hpp"
#include "OrcaMCPPartTools.hpp"
#include "OrcaMCPConfigKeys.hpp"
#include "OrcaMCPConfigValues.hpp"
#include "OrcaMCPFilamentUtils.hpp"
#include "OrcaMCPPresetInstall.hpp"
#include "slic3r/Utils/ThreadCancel.hpp"
#include "OrcaMCPGcodeCheck.hpp"
#include "OrcaMCPLayerRanges.hpp"
#include "OrcaMCPSliceEstimate.hpp"
#include "OrcaMCPNextSteps.hpp"
#include "OrcaMCPServerInfo.hpp"
#include "OrcaMCPGeometryImport.hpp"
#include "OrcaMCPModelLoad.hpp"
#include "OrcaMCPProtocolVersions.hpp"
#include "OrcaMCPRequestGuard.hpp"
#include "OrcaMCPQuit.hpp"
#include "OrcaMCPSliceCredit.hpp"
#include "OrcaMCPSliceProgress.hpp"
#include "OrcaMCPToolArguments.hpp"
#include "OrcaMCPTextureDisplacement.hpp"
#include "OrcaMCPTransport.hpp"
#include "OrcaMCPUiJob.hpp"
#include "slic3r/GUI/GUI.hpp"
#include "slic3r/GUI/GUI_App.hpp"
#include "slic3r/GUI/Plater.hpp"
#include "slic3r/GUI/BackgroundSlicingProcess.hpp"
#include "slic3r/GUI/MainFrame.hpp"
#include "slic3r/GUI/GUI_ObjectList.hpp"
#include "slic3r/GUI/Tab.hpp"
#include "slic3r/GUI/OptionStateRegistry.hpp"
#include <wx/base64.h>
#include <wx/mstream.h>
#include <wx/txtstrm.h>
#include "slic3r/GUI/DeviceManager.hpp"
#include "slic3r/GUI/DeviceCore/DevManager.h"
#include "slic3r/GUI/GLCanvas3D.hpp"
#include "slic3r/GUI/GLToolbar.hpp"
#include "slic3r/GUI/NotificationManager.hpp"
#include "slic3r/GUI/I18N.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/CutUtils.hpp"
#include "libslic3r/ExclusionVolumeGeometry.hpp"
#include "libslic3r/Geometry.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Slicing.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/Utils.hpp"
#include "libslic3r_version.h"

#include <boost/algorithm/string/predicate.hpp>
#include <boost/log/trivial.hpp>
#include <cmath>
#include <future>
#include <set>
#include <stdexcept>

namespace Slic3r { namespace GUI {

using namespace Slic3r::GUI::OrcaMCP;

// Static member initialization
std::map<std::string, OrcaMCPServer::ToolDefinition> OrcaMCPServer::s_tools;
bool OrcaMCPServer::s_tools_registered = false;

std::string RunOnce::run(const std::function<void()>& work)
{
    if (m_ran)
        return m_failure;
    m_ran = true;
    try {
        work();
    } catch (const std::exception& e) {
        m_failure = *e.what() != '\0' ? e.what() : "an exception with no message";
    } catch (...) {
        m_failure = "an exception that is not a std::exception";
    }
    return m_failure;
}

const std::vector<OrcaMCPServer::ToolCategory>& OrcaMCPServer::all_tool_categories()
{
    static const std::vector<ToolCategory> categories = {
        ToolCategory::Scene,     ToolCategory::Models,      ToolCategory::Transforms,      ToolCategory::Plates,
        ToolCategory::Config,    ToolCategory::PerObject,   ToolCategory::LayerRanges,     ToolCategory::FilamentsColour,
        ToolCategory::Painting,  ToolCategory::TextureDisplacement, ToolCategory::Slicing, ToolCategory::Visualization,
        ToolCategory::Printers,  ToolCategory::Adaptive,    ToolCategory::History,         ToolCategory::Info,
    };
    return categories;
}

const char* OrcaMCPServer::tool_category_name(ToolCategory category)
{
    switch (category) {
    case ToolCategory::Scene:           return "Scene";
    case ToolCategory::Models:          return "Models";
    case ToolCategory::Transforms:      return "Transforms";
    case ToolCategory::Plates:          return "Plates";
    case ToolCategory::Config:          return "Config";
    case ToolCategory::PerObject:       return "Per-Object";
    case ToolCategory::LayerRanges:     return "Layer Ranges";
    case ToolCategory::FilamentsColour: return "Filaments & colour";
    case ToolCategory::Painting:        return "Painting";
    case ToolCategory::TextureDisplacement: return "Texture displacement";
    case ToolCategory::Slicing:         return "Slicing";
    case ToolCategory::Visualization:   return "Visualization";
    case ToolCategory::Printers:        return "Printers";
    case ToolCategory::Adaptive:        return "Adaptive";
    case ToolCategory::History:         return "History";
    case ToolCategory::Info:            return "Info";
    }
    return "Unknown";
}

std::string OrcaMCPServer::init()
{
    static RunOnce once;
    return once.run([] {
        BOOST_LOG_TRIVIAL(info) << "OrcaMCPServer: Initializing MCP server";

        // Clean up the render and preview images of previous sessions
        OrcaMCPPlateUtils::CleanupTempImages();

        ensure_tools_registered();
    });
}

void OrcaMCPServer::ensure_tools_registered()
{
    if (s_tools_registered) return;
    try {
        register_builtin_tools();
    } catch (...) {
        // A half-filled table would make the next attempt report a duplicate of whichever tool
        // happened to register first, instead of the real fault.
        s_tools.clear();
        throw;
    }
    s_tools_registered = true;
}

const std::map<std::string, OrcaMCPServer::ToolDefinition>& OrcaMCPServer::registered_tools()
{
    ensure_tools_registered();
    return s_tools;
}

std::string OrcaMCPServer::version()
{
    return SoftFever_VERSION;
}

void OrcaMCPServer::register_tool(const ToolDefinition& tool)
{
    // Both are programming errors a unit test catches. A second registration used to replace the
    // first silently, so two tools could share a name and only one of them was reachable.
    if (s_tools.count(tool.name) != 0)
        throw std::logic_error("OrcaMCPServer: tool '" + tool.name + "' is registered twice");
    if (!tool.handler && !tool.bridge_only)
        throw std::logic_error("OrcaMCPServer: tool '" + tool.name + "' has no handler");
    s_tools.emplace(tool.name, tool);
    BOOST_LOG_TRIVIAL(debug) << "OrcaMCPServer: Registered tool '" << tool.name << "'";
}

namespace {

// Every tool handler dereferences wxGetApp().plater() / preset_bundle unconditionally -- a json
// type_error at best, a crash of the whole process at worst if either is missing -- so the check
// that they exist lives here, in one place.
//
// The window that actually matters is recreate_GUI() (a language or theme change): it destroys the
// main frame and builds a new one, and MainFrame::shutdown() -> GUI_App::shutdown() deliberately
// returns early without stopping the HTTP server, because the app is not exiting. Meanwhile
// recreate_GUI's ProgressDialog pumps the event loop, so work queued by run_on_main_thread() can
// run against a half-rebuilt frame and a preset bundle in the middle of load_current_presets().
// At startup there is no such window: the server is only started at the end of post_init(). The
// startup checks below are kept anyway -- they are two pointer reads, and they keep this honest if
// the server is ever started earlier.
//
// At quit there is one, and the main-thread gate covers it, not this. The main frame's close
// handler resets the plater and tears the frame down (MainFrame::shutdown) *before*
// GUI_App::shutdown() stops the server, so the server still accepts calls while the GUI goes away.
// The handler closes the gate first (OrcaMCPServer::shut_down): from then on a tool call is refused
// with -32002, and work already queued is not run.
//
// tools/list, initialize and ping are deliberately *not* gated: an MCP client sends them while
// connecting, and answering them early is harmless (the tool table is static).
bool mcp_gui_ready(std::string& reason)
{
    if (wxApp::GetInstance() == nullptr) {
        reason = "the application object does not exist yet";
        return false;
    }
    GUI_App& app = wxGetApp();
    if (!app.post_initialized()) {
        reason = "the GUI has not finished starting up";
        return false;
    }
    if (app.is_recreating_gui()) {
        reason = "the GUI is being rebuilt (language or theme change)";
        return false;
    }
    if (app.plater() == nullptr) {
        reason = "the plater is not available";
        return false;
    }
    if (app.preset_bundle == nullptr) {
        reason = "the preset bundle is not loaded";
        return false;
    }
    return true;
}

// The plate slice_all was asked to come back to, or -1 when nothing is pending.
//
// Slicing every plate walks the plate selection from the first plate to the last: upstream's own
// chaining selects the next plate each time one finishes (Plater::priv::on_process_completed). Every
// per-plate tool -- get_print_estimate, export_gcode, get_preview_base64 -- answers about the
// *selected* plate, so leaving the caller on a plate they never chose is how an agent ends up
// reading plate 4's estimate believing it is plate 1's. get_slicing_status puts the selection back
// when the run ends, and says so in its response.
//
// Kept as that plate's print index (PartPlateList's key, never reused), not its plate index: deleting
// a plate moves every later plate down, and the index then named another plate. Only ever read or
// written on the GUI thread, from inside run_on_main_thread.
int s_slice_all_restore_print_index = -1;

// What the last slice_all asked for, so get_slicing_status can judge the run once it is over and
// wait_for_slice knows when to stop: "all_plates" or "current_plate" ("" before the first call), and
// the print index of every plate it was to slice, for the same reason as above. GUI thread only.
std::string      s_slice_run_scope;
std::vector<int> s_slice_run_print_indexes;

// Records the slice_all run about to start: every plate, or only the one selected at the call.
void record_slice_run(PartPlateList& plate_list, bool every_plate, int plate_at_call)
{
    s_slice_run_scope = every_plate ? "all_plates" : "current_plate";
    s_slice_run_print_indexes.clear();
    const int first = every_plate ? 0 : plate_at_call;
    const int last  = every_plate ? plate_list.get_plate_count() - 1 : plate_at_call;
    for (int i = first; i <= last; ++i) {
        int print_index = -1;
        plate_list.get_plate(i)->get_print(nullptr, nullptr, &print_index);
        s_slice_run_print_indexes.push_back(print_index);
    }
}

// Starts a slice the way the GUI's buttons do. The per-plate chaining of Slice All lives behind
// Plater::priv::m_slice_all, which only on_action_slice_all sets, so the plate walk is driven by
// dispatching the event the Slice All button posts (MainFrame.cpp); one plate is sliced by the Slice
// Plate button's event, which clears that flag -- a bare reslice() left it set after a Slice All run.
// Dispatched rather than posted, so the kick-off happens inside the caller's dialog suppression. Both
// handlers switch the app to the G-code preview; a caller that was looking at the 3D scene is put
// back there, and one already in the preview is left alone.
void dispatch_slice(Plater& plater, bool every_plate)
{
    const bool was_preview_shown = plater.is_preview_shown();
    SimpleEvent slice_event(every_plate ? EVT_GLTOOLBAR_SLICE_ALL : EVT_GLTOOLBAR_SLICE_PLATE);
    plater.GetEventHandler()->ProcessEvent(slice_event);
    if (!was_preview_shown)
        plater.select_view_3D("3D");
}

// The last slice_all run's plates as they stand now.
std::vector<OrcaMCP::SliceRunPlate> slice_run_plates(PartPlateList& plate_list)
{
    std::vector<OrcaMCP::SliceRunPlate> plates;
    for (int print_index : s_slice_run_print_indexes) {
        const int  index = plate_list.find_plate_by_print_index(print_index);
        PartPlate* plate = index >= 0 ? plate_list.get_plate(index) : nullptr;
        OrcaMCP::SliceRunPlate state;
        state.exists    = plate != nullptr;
        state.printable = plate != nullptr && plate->has_printable_instances();
        state.sliced    = plate != nullptr && plate->is_slice_result_valid();
        state.index     = index;
        state.ready     = plate == nullptr || plate->can_slice();
        state.valid     = plate == nullptr || !plate->is_apply_result_invalid();
        state.selected  = plate != nullptr && index == plate_list.get_curr_plate_index();
        plates.push_back(state);
    }
    return plates;
}

// Why `target` cannot be where a project is saved, or nullopt: it must be a .3mf.
std::optional<std::string> project_path_refusal(const std::string& target)
{
    if (!boost::iends_with(target, ".3mf"))
        return "output_path must end in .3mf, got \"" + target + "\"";
    return std::nullopt;
}

// The GUI's Save As to `target`, less its file dialog (Plater::save_project_as): the 3MF written, the project named
// after it, its backup removed and it marked saved, as the GUI's Save leaves it. save_project and export_3mf both
// save through it. The project is named only once the file is written.
struct ProjectSaved
{
    bool saved   = false;
    bool renamed = false; // the project took target's name
};
ProjectSaved save_project_to(Plater& plater, const std::string& target)
{
    const std::string before = into_u8(plater.get_project_filename(".3mf"));
    const bool        saved  = plater.save_project_as(wxString::FromUTF8(target)) == wxID_YES;
    return {saved, saved && target != before};
}

// The app's words for why its own validation refused the selected plate, the one reslice() works on, or
// nullopt when it did not or has none now. The verdict is the plate's (PartPlate::is_apply_result_invalid,
// which update_background_process sets as it validates); the words are the app's validation of it, whose
// Print the process holds, formatted as the GUI's notification formats them. A verdict the Print no longer
// explains -- its object was left out of it since, as one the build volume finds too tall is -- has no
// words, and is judged as the run's other plates are, by the verdict alone (SliceRunPlate::valid).
std::optional<std::string> selected_plate_validation_failure(Plater& plater, PartPlateList& plate_list)
{
    const PartPlate* plate = plate_list.get_curr_plate();
    if (plate == nullptr || !plate->is_apply_result_invalid())
        return std::nullopt;
    StringObjectException error = plater.background_process().validate();
    plater.post_process_string_object_exception(error);
    if (!error.string.empty())
        return error.string;
    return std::nullopt;
}

// What the app shows right after slice_all dispatched its slice, for OrcaMCP::judge_slice_start.
OrcaMCP::SliceStartSignals slice_start_signals(Plater& plater, PartPlateList& plate_list)
{
    OrcaMCP::SliceStartSignals signals;
    signals.slicing          = plater.is_background_process_slicing();
    signals.ui_job_running   = !plater.get_ui_job_worker().is_idle();
    signals.validation_error      = selected_plate_validation_failure(plater, plate_list);
    signals.plugins_missing       = plater.plugins_block_slicing();
    signals.broken_mixed_filament = wxGetApp().sidebar().has_broken_mixed_filament();
    signals.last_slice_failed     = plater.last_error_blocks_reslice();
    signals.plates                = slice_run_plates(plate_list);
    return signals;
}

// How the last slice_all run stands (OrcaMCP::judge_slice_run), from its plates as they are now.
OrcaMCP::SliceRunJudgement judge_last_run(Plater& plater, PartPlateList& plate_list, bool slicing)
{
    const OrcaMCP::SliceAllEndedEarly* ended     = plater.slice_all_ended_early();
    const OrcaMCP::SliceCancelled*     cancelled = plater.slice_cancelled();
    std::vector<OrcaMCP::SliceRunPlate> plates   = slice_run_plates(plate_list);
    // Why the selected plate is not sliced, in the app's words where it has some: the process holds its Print.
    for (OrcaMCP::SliceRunPlate& plate : plates)
        if (plate.selected && !plate.sliced && !slicing) {
            if (!plate.valid)
                plate.validation_message = selected_plate_validation_failure(plater, plate_list);
            plate.slice_failed = plater.last_error_blocks_reslice();
        }
    return OrcaMCP::judge_slice_run(!s_slice_run_scope.empty(), slicing, plates,
                                    ended ? std::optional<std::string>(OrcaMCP::slice_all_ended_early_text(*ended)) : std::nullopt,
                                    cancelled ? std::optional<std::string>(OrcaMCP::slice_cancelled_text(*cancelled)) : std::nullopt);
}

// get_slicing_status's slice_run: how the last slice_all run stands (outcome, and why when it is
// not done), which plates it asked for and skipped as empty, and -- kept from before -- whether Slice
// All ended early.
nlohmann::json slice_run_json(Plater& plater, PartPlateList& plate_list, const OrcaMCP::SliceRunJudgement& judged)
{
    const OrcaMCP::SliceAllEndedEarly* ended = plater.slice_all_ended_early();
    nlohmann::json run = {{"ended_early", ended != nullptr}};
    if (ended != nullptr) {
        run["stopped_at_plate"] = ended->plate_index;
        run["reason"]           = ended->reason;
    }
    if (const OrcaMCP::SliceCancelled* cancelled = plater.slice_cancelled()) {
        run["cancelled_at_plate"] = cancelled->plate_index;
        run["cancelled_by"]       = cancelled->by_tool ? "cancel_slice" : "app";
    }
    run["scope"]   = s_slice_run_scope.empty() ? nlohmann::json(nullptr) : nlohmann::json(s_slice_run_scope);
    nlohmann::json indexes = nlohmann::json::array();
    for (const OrcaMCP::SliceRunPlate& plate : slice_run_plates(plate_list))
        if (plate.exists)
            indexes.push_back(plate.index);
    run["plates"]  = indexes;
    run["skipped"] = judged.skipped;
    run["outcome"] = judged.outcome == OrcaMCP::SliceRunOutcome::none ? nlohmann::json(nullptr)
                                                                      : nlohmann::json(OrcaMCP::slice_run_outcome_name(judged.outcome));
    if (!judged.message.empty())
        run["message"] = judged.message;
    return run;
}

// Plater::is_background_process_slicing() reports Plater::priv::m_is_slicing, which the plate walk holds
// true from the first plate to the last and clears only when the run finishes or stops. So once it is
// false the whole slice_all run is over, not merely one plate, and the plate selected at slice_all can be
// put back (s_slice_all_restore_print_index): `result` then says restored_selected_plate. Not under an
// arrange or bed fill, which applies its result to the current plate: a later call puts it back.
void restore_plate_selected_at_slice_all(Plater& plater, PartPlateList& plate_list, bool is_running, nlohmann::json& result)
{
    if (is_running || s_slice_all_restore_print_index < 0 || !plater.get_ui_job_worker().is_idle())
        return;
    const int restore_to            = plate_list.find_plate_by_print_index(s_slice_all_restore_print_index);
    s_slice_all_restore_print_index = -1;
    if (restore_to >= 0 && restore_to != plate_list.get_curr_plate_index()) {
        plater.select_plate(restore_to);
        result["restored_selected_plate"] = restore_to;
    }
}

// A plate whose slice result get_print_estimate can read: the selected one when it has one, else the
// first that does, or none.
std::optional<int> plate_with_result(PartPlateList& plate_list)
{
    const PartPlate* selected = plate_list.get_curr_plate();
    if (selected != nullptr && selected->is_slice_result_valid())
        return plate_list.get_curr_plate_index();
    for (int i = 0; i < plate_list.get_plate_count(); ++i)
        if (plate_list.get_plate(i)->is_slice_result_valid())
            return i;
    return std::nullopt;
}

// The selected plate, as OrcaMCP::slice_state reads it.
OrcaMCP::SliceRunPlate selected_plate_state(PartPlateList& plate_list)
{
    PartPlate* plate = plate_list.get_curr_plate();
    return {plate != nullptr, plate != nullptr && plate->has_printable_instances(), plate != nullptr && plate->is_slice_result_valid(),
            plate_list.get_curr_plate_index()};
}

// What load_model tells the agent about the multi-part question it answered for it: the other
// value of its multipart parameter, which is the only way to the other outcome.
std::string multipart_answer_note(int answer_id)
{
    return answer_id == wxID_YES ? "pass multipart: \"separate\" to keep them as separate objects"
                                 : "pass multipart: \"merge\" to load them as one object's parts";
}

// Whether a G-code or sliced-bundle load left the plater showing that file's preview.
// Plater::load_files returns true after load_gcode whatever happened, and a failed load leaves the
// preview empty (unreadable G-code) or the plater out of sliced-bundle mode.
bool preview_loaded(Plater& plater, LoadFileKind kind)
{
    if (kind == LoadFileKind::SlicedBundle)
        return plater.is_gcode_3mf();
    return plater.only_gcode_mode() && !plater.get_preview_canvas3D()->get_gcode_layers_zs().empty();
}

// What load_model reports as done, beyond loaded_objects, for a load that succeeded.
std::string load_success_message(LoadFileKind kind, const std::string& file_path)
{
    if (kind != LoadFileKind::Model)
        return "The scene is now a preview of this file's G-code: nothing can be edited or added. Call "
               "new_project to go back to an editable scene.";
    return boost::iends_with(file_path, ".3mf") ? threemf_import_message(threemf_carries_presets(file_path))
                                                : std::string();
}

// Why a load that did not throw still failed.
std::string load_failure_message(LoadFileKind kind, bool load_files_ok)
{
    if (kind != LoadFileKind::Model)
        return "The file did not load as a G-code preview; info_messages says why when the slicer did.";
    return load_files_ok ? "The file loaded, but added no objects to the scene; info_messages says why when the slicer did."
                         : "Failed to load model file";
}

// Importing geometry that uses more filaments than the scene has adds the missing filament slots,
// as the GUI's import does: that changes the project, so load_model reports it.
void report_filaments_added(nlohmann::json& response, std::vector<std::string>& info_messages, size_t before, size_t after)
{
    const size_t added          = after > before ? after - before : 0;
    response["filaments_added"] = added;
    if (added > 0)
        info_messages.push_back("The model uses more filaments than the scene had: " + std::to_string(added) +
                                " filament slot(s) were added, " + std::to_string(after) + " in all. get_filaments lists them.");
}

// A G-code preview names the project after the file; save_project then writes there, so say so.
void report_project_rename(nlohmann::json& response, std::vector<std::string>& info_messages,
                           const std::string& before, const std::string& after)
{
    if (after == before)
        return;
    response["project_renamed_to"] = after;
    info_messages.push_back("The project is now named " + after + ": save_project and the GUI's Save both write there from now on.");
}

// select_preset's work, success or failure alike; the caller adds what suppressed dialogs said.
// The printers of `vendors` (not installed) as shipped, read on this thread as the Setup Wizard reads them
// off the GUI thread; a vendor that cannot be read is left out, its error in `errors`.
std::vector<CatalogPrinter> shipped_printers_of(const std::vector<std::string>& vendors, std::vector<std::string>& errors)
{
    std::vector<CatalogPrinter> printers;
    for (const std::string& vendor : vendors) {
        if (this_thread_cancelled())
            break;
        std::string error;
        if (auto shipped = shipped_vendor_printers(vendor, error))
            printers.insert(printers.end(), shipped->begin(), shipped->end());
        else
            errors.push_back(error);
    }
    return printers;
}

// get_presets {installed: false}: what the Setup Wizard offers and install_presets installs.
nlohmann::json not_installed_presets(const nlohmann::json& params)
{
    PresetQuery query;
    query.vendor        = params.value("vendor", std::string());
    query.name_contains = params.value("name_contains", std::string());
    if (params.contains("summary") && !parse_boolean_param(params["summary"], query.summary))
        return error_response("summary must be a boolean");
    if (!query.summary)
        return error_response("summary: false lists the settings of installed presets; installed: false lists names only. "
                              "Install one first (install_presets), then read its settings");
    if (const std::string limit_error = parse_preset_limit_param(params, query.limit); !limit_error.empty())
        return error_response(limit_error);
    std::string type = params.value("type", std::string());
    if (type == "all")
        type.clear();
    if (!type.empty() && type != "printer" && type != "filament")
        return error_response("installed: false lists printers and filaments: type must be printer, filament or all");

    std::vector<CatalogPrinter>  printers;
    std::vector<CatalogFilament> filaments;
    run_on_main_thread([&printers, &filaments]() {
        printers  = catalog_printers(*wxGetApp().preset_bundle);
        filaments = catalog_filaments(*wxGetApp().preset_bundle);
        return nlohmann::json();
    });
    const std::vector<std::string> vendors = uninstalled_vendors();
    std::vector<std::string>       errors;
    if ((type.empty() || type == "printer") && !query.vendor.empty()) {
        const std::vector<CatalogPrinter> shipped = shipped_printers_of(vendors_to_search(vendors, query.vendor, {}), errors);
        printers.insert(printers.end(), shipped.begin(), shipped.end());
    }
    nlohmann::json result = not_installed_json(printers, filaments, vendors, type, query);
    result["status"]      = "success";
    if (!errors.empty())
        result["errors"] = errors;
    return result;
}

nlohmann::json select_preset_now(const std::string& type, const std::string& name, int slot, bool has_slot)
{
    // Without a slot, the Filament settings would switch alone: with several physical slots none of them
    // would print with it (Sidebar::update_presets changes a slot only while its settings are open).
    if (type == "filament" && !has_slot)
        if (const auto refusal = slot_needed_refusal(filament_slots_state(), "slot"))
            return {{"status", "error"}, {"message", *refusal + ". Nothing was selected."}};
    if (has_slot) {
        std::string error;
        if (!OrcaMCPPresetConfigUtils::SelectFilamentSlotPreset(slot, name, error))
            return {{"status", "error"}, {"message", error}};
        return {{"status", "success"}, {"slot", slot}, {"filaments", describe_filaments()["filaments"]}};
    }
    // A printer switch may replace every slot's colour (upstream's remembered per-printer
    // configuration); the response shows what it left.
    if (type == "printer")
        return OrcaMCPPresetConfigUtils::SelectPrinterPreset(name);
    OrcaMCPPresetConfigUtils::SelectPreset(type, name);
    return {{"status", "success"}};
}

// A plate-list change (delete_plate, undo, redo) that stopped a slice says so: `slice_cancelled` and an
// info_messages line telling the caller to slice again.
void add_slice_cancelled(nlohmann::json& response, const PlateListChangeDuringSlice& slice_change)
{
    if (const auto note = plate_list_change_note(slice_change)) {
        response["slice_cancelled"] = true;
        response["info_messages"].push_back(*note);
    }
}

// undo and redo: one step through the history, which rebuilds the plate list.
nlohmann::json step_through_history(bool undo, bool include_preview)
{
    Plater*                    plater = wxGetApp().plater();
    // The app's undo and redo do nothing while a job (an arrange, an orient, a bake) works on the model,
    // which it was queued against (Plater::priv::undo_redo_blocked_by_job): say so, rather than answer a
    // success for a step never taken.
    if (!plater->get_ui_job_worker().is_idle())
        return error_response(ui_job_busy_message(undo ? "undo" : "redo"));
    PlateListChangeDuringSlice slice_change;
    try {
        if (undo)
            plater->undo(&slice_change);
        else
            plater->redo(&slice_change);
    } catch (const std::exception& e) {
        // The snapshot load failed partway: the project may be inconsistent, and the message says to save
        // a copy and restart. Nothing here reads the scene, and no preview is made of it. The slice it
        // stopped before the jump is told too.
        nlohmann::json error = {{"status", "error"}, {"message", e.what()}};
        add_slice_cancelled(error, slice_change);
        return error;
    }
    nlohmann::json result = {{"status", "success"}, {"active_warnings", get_active_warnings_json(plater)}};
    add_slice_cancelled(result, slice_change);
    add_turntable_preview_if_requested(result, include_preview);
    return result;
}

} // namespace

void OrcaMCPServer::shut_down()
{
    if (main_thread_gate().close())
        BOOST_LOG_TRIVIAL(info) << "OrcaMCPServer: the app is quitting; tool calls are refused from now on";
    // A quitting instance is no longer one an agent can choose.
    instance_registry().withdraw();
}

bool OrcaMCPServer::defer_until_tool_call_returns(std::function<void()> task)
{
    return main_thread_gate().defer_until_work_ends(std::move(task));
}

std::shared_ptr<HttpServer::Response> OrcaMCPServer::handle_request(
    const std::string& method,
    const std::string& url,
    const std::string& body,
    const http_headers& headers)
{
    // Only handle /mcp endpoint
    if (!is_mcp_url(url)) {
        return nullptr;  // Not for us
    }

    // Ensure initialized. A malformed tool table fails every request with the same reason, rather
    // than escaping onto the HTTP worker thread or being rebuilt on each one.
    if (const std::string failure = init(); !failure.empty()) {
        BOOST_LOG_TRIVIAL(error) << "OrcaMCPServer: cannot start: " << failure;
        auto error = make_error_response(nlohmann::json(nullptr), -32603,
                                         "Internal error: the MCP server could not start: " + failure);
        return std::make_shared<HttpServer::ResponseJson>(error.dump(), 200);
    }

    BOOST_LOG_TRIVIAL(debug) << "OrcaMCPServer: Handling " << method << " " << url;

    // Handle GET /mcp for server info. A Streamable HTTP client's GET asks for a stream of the server's own
    // messages instead; this server sends none (OrcaMCPTransport.hpp).
    if (method == "GET") {
        if (asks_for_event_stream(headers.value("accept")))
            return method_not_allowed_response("OrcaMCP sends no event stream: POST each JSON-RPC message to /mcp.");
        nlohmann::json info = {
            {"name", "orca-slicer"},
            {"version", version()},
            {"protocol", "mcp"},
            {"description", "OrcaSlicer 3D Slicer MCP Server for Claude Code integration"}
        };
        // Who answers: the bridge confirms the instance it chose by this (OrcaMCPInstanceRegistry.hpp).
        // Answered here, on the HTTP thread, so it never waits for the main thread.
        if (const auto self = instance_registry().identity())
            info["instance"] = to_json(*self);
        return std::make_shared<HttpServer::ResponseJson>(info.dump());
    }

    // Handle POST /mcp for JSON-RPC requests
    if (method != "POST")
        return method_not_allowed_response("Method not allowed. Use POST for MCP requests.");

    // Parse JSON-RPC request
    nlohmann::json request;
    try {
        request = nlohmann::json::parse(body);
    } catch (const std::exception& e) {
        auto error = make_error_response(nlohmann::json(nullptr), -32700, std::string("Parse error: ") + e.what());
        return std::make_shared<HttpServer::ResponseJson>(error.dump(), 400);
    }

    // Get the id field (can be number, string, or null)
    nlohmann::json id = request.contains("id") ? request["id"] : nlohmann::json(nullptr);

    // Validate JSON-RPC structure
    if (!request.contains("jsonrpc") || request["jsonrpc"] != "2.0") {
        auto error = make_error_response(id, -32600, "Invalid JSON-RPC version");
        return std::make_shared<HttpServer::ResponseJson>(error.dump(), 400);
    }

    // Checked, not read as a string: anything thrown here, before the handlers' try, would leave the HTTP
    // thread and end the app.
    if (!request.contains("method") || !request["method"].is_string()) {
        auto error = make_error_response(id, -32600, "Missing method: a JSON-RPC message names its method as a string");
        return std::make_shared<HttpServer::ResponseJson>(error.dump(), 400);
    }

    const std::string rpc_method = request["method"];

    // Every request after initialize names the version initialize agreed on, over HTTP (OrcaMCPProtocolVersions.hpp).
    if (rpc_method != "initialize") {
        if (const auto refusal = protocol_version_header_refusal(headers.value("mcp-protocol-version"))) {
            auto error = make_error_response(id, -32600, *refusal);
            return std::make_shared<HttpServer::ResponseJson>(error.dump(), 400);
        }
    }

    // Accepted and never answered (OrcaMCPTransport.hpp).
    if (is_notification(request)) {
        BOOST_LOG_TRIVIAL(debug) << "OrcaMCPServer: notification " << rpc_method << " accepted";
        return std::make_shared<HttpServer::ResponseAccepted>();
    }

    nlohmann::json params = request.contains("params") ? request["params"] : nlohmann::json::object();

    BOOST_LOG_TRIVIAL(debug) << "OrcaMCPServer: RPC method: " << rpc_method;

    // Route to appropriate handler
    nlohmann::json result;
    try {
        if (rpc_method == "initialize") {
            result = handle_initialize(params);
        } else if (rpc_method == "tools/list") {
            result = handle_tools_list();
        } else if (rpc_method == "tools/call") {
            // First: a call meant for another instance must not be answered as this one's, not even
            // with "quitting" or "starting up".
            if (const auto refusal = wrong_instance_refusal(params, instance_registry().identity()))
                throw WrongInstance(*refusal);
            if (main_thread_gate().is_closed())
                throw McpShuttingDown();
            std::string not_ready_reason;
            if (!mcp_gui_ready(not_ready_reason)) {
                BOOST_LOG_TRIVIAL(warning) << "OrcaMCPServer: tools/call rejected, " << not_ready_reason;
                auto error = make_error_response(id, -32001, "OrcaMCP is starting up: " + not_ready_reason +
                                                             ". Retry in a few seconds.");
                return std::make_shared<HttpServer::ResponseJson>(error.dump(), 200);
            }
            result = handle_tools_call(params);
            request_project_refresh(); // the instance entry shows what the call did to the project at once
        } else if (rpc_method == "ping") {
            result = nlohmann::json::object();  // Empty response for ping
        } else {
            auto error = make_error_response(id, -32601, "Method not found: " + rpc_method);
            return std::make_shared<HttpServer::ResponseJson>(error.dump(), 400);
        }

        auto response = make_success_response(id, result);
        return std::make_shared<HttpServer::ResponseJson>(response.dump());

    } catch (const JsonRpcError& e) {
        auto error = make_error_response(id, e.code, e.what());
        return std::make_shared<HttpServer::ResponseJson>(error.dump(), 200);
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "OrcaMCPServer: Error handling " << rpc_method << ": " << e.what();
        auto error = make_error_response(id, -32603, std::string("Internal error: ") + e.what());
        // Return HTTP 200 with JSON-RPC error (per MCP protocol spec)
        // HTTP 500 causes clients to interpret this as a connection failure
        return std::make_shared<HttpServer::ResponseJson>(error.dump(), 200);
    } catch (...) {
        // Nothing may escape onto the HTTP worker thread: an unhandled exception there takes the
        // whole process down instead of failing one call.
        BOOST_LOG_TRIVIAL(error) << "OrcaMCPServer: Unknown error handling " << rpc_method;
        auto error = make_error_response(id, -32603, "Internal error: unknown exception in " + rpc_method);
        return std::make_shared<HttpServer::ResponseJson>(error.dump(), 200);
    }
}

nlohmann::json OrcaMCPServer::handle_initialize(const nlohmann::json& params)
{
    BOOST_LOG_TRIVIAL(info) << "OrcaMCPServer: Initialize handshake";

    return {
        {"protocolVersion", negotiated_protocol_version(params)},
        {"capabilities", {
            {"tools", nlohmann::json::object()}
        }},
        {"serverInfo", {
            {"name", "orca-slicer"},
            {"version", version()}
        }},
        {"instructions", server_instructions()}
    };
}

namespace {

// A tool's inputSchema as tools/list publishes it, and as tools/call holds its arguments to: a
// registration that leaves out additionalProperties takes no argument it does not declare.
nlohmann::json listed_input_schema(const nlohmann::json& input_schema)
{
    // Ensure schema is valid JSON Schema draft 2020-12
    nlohmann::json schema = input_schema;

    // Ensure additionalProperties is set (required for valid schema)
    if (!schema.contains("additionalProperties")) {
        schema["additionalProperties"] = false;
    }

    // Ensure required array exists
    if (!schema.contains("required")) {
        schema["required"] = nlohmann::json::array();
    }
    return schema;
}

// The values an argument takes one of: its schema's enum, and what its refusal lists.
const std::vector<std::string> k_cut_keep_values{"below", "above", "both"};
const std::vector<std::string> k_config_key_categories{"per_object", "print", "filament", "printer", "toolchanger", "project", "all"};

// The refusal of a value `values` does not hold, or nothing when it does.
std::optional<std::string> not_one_of(const char* name, const std::vector<std::string>& values, const std::string& given)
{
    if (std::find(values.begin(), values.end(), given) != values.end())
        return std::nullopt;
    std::string listed;
    for (const std::string& value : values)
        listed += (listed.empty() ? "" : ", ") + value;
    return std::string(name) + " must be one of " + listed + "; got \"" + given + "\"";
}

} // namespace

nlohmann::json OrcaMCPServer::tool_list_entry(const ToolDefinition& tool)
{
    return {
        {"name", tool.name},
        {"description", tool.description},
        {"inputSchema", listed_input_schema(tool.input_schema)}
    };
}

nlohmann::json OrcaMCPServer::handle_tools_list()
{
    nlohmann::json tools_array = nlohmann::json::array();
    for (const auto& [name, tool] : registered_tools()) {
        if (tool.bridge_only)
            continue;  // the bridge adds these itself
        tools_array.push_back(tool_list_entry(tool));
    }
    return {{"tools", tools_array}};
}

nlohmann::json OrcaMCPServer::tools_manifest()
{
    nlohmann::json server_tools = nlohmann::json::array();
    nlohmann::json bridge_tools = nlohmann::json::array();
    for (const auto& [name, tool] : registered_tools()) {  // a std::map, so sorted by name
        nlohmann::json entry = tool_list_entry(tool);
        entry["category"]    = tool_category_name(tool.category);
        entry["summary"]     = tool.summary;
        (tool.bridge_only ? bridge_tools : server_tools).push_back(entry);
    }
    return {
        {"generated_from", "The MCP tool registry in src/slic3r/GUI/OrcaMCP. Do not edit by hand: see CLAUDE.md, "
                           "\"Tool list\", for how to regenerate it."},
        {"instructions", server_instructions()},
        {"protocol_versions", supported_protocol_versions()},
        {"server_tools", server_tools},
        {"bridge_tools", bridge_tools}
    };
}

nlohmann::json OrcaMCPServer::handle_tools_call(const nlohmann::json& params)
{
    // Both are the caller's mistake, which MCP reports as invalid params, not an internal error.
    if (!params.contains("name") || !params.at("name").is_string()) {
        throw JsonRpcError(-32602, "Missing tool name");
    }

    std::string tool_name = params["name"];
    // Absent and null both mean no arguments.
    const nlohmann::json given     = params.value("arguments", nlohmann::json());
    const nlohmann::json arguments = given.is_null() ? nlohmann::json::object() : given;

    const auto& tools = registered_tools();
    auto it = tools.find(tool_name);
    if (it == tools.end()) {
        throw JsonRpcError(-32602, "Unknown tool: " + tool_name);
    }
    if (it->second.bridge_only) {
        throw JsonRpcError(-32602, tool_name + " is answered by the OrcaMCP bridge (orcamcp-bridge.py), not by the "
                                   "app. Call it through the bridge.");
    }
    // How long a tool may wait for a job it starts (arrange_objects, auto_orient, flatten_object,
    // clone_object): the cap the bridge sends in params._meta, for this call.
    const ScopedToolWaitCap wait_cap(params);
    // Held to the schema tools/list publishes, before the handler: an argument it does not take would
    // otherwise be ignored and the call report success, and a required one left out would reach a
    // handler that reads it unchecked.
    if (const auto refusal = tool_arguments_error(tool_name, listed_input_schema(it->second.input_schema), arguments)) {
        BOOST_LOG_TRIVIAL(warning) << "OrcaMCPServer: '" << tool_name << "' refused: " << *refusal;
        throw JsonRpcError(-32602, *refusal);
    }
    // After an undo or redo that failed partway only saving a copy and quitting are left.
    if (auto refusal = refusal_after_failed_jump(jump_failed_partway(), tool_name)) {
        BOOST_LOG_TRIVIAL(warning) << "OrcaMCPServer: '" << tool_name << "' refused: " << *refusal;
        return {{"content", {{{"type", "text"}, {"text", nlohmann::json{{"status", "error"}, {"message", *refusal}}.dump()}}}}};
    }

    BOOST_LOG_TRIVIAL(info) << "OrcaMCPServer: Calling tool '" << tool_name << "'";

    // Execute the tool handler. Every failure inside a handler is reported as a JSON-RPC error for
    // that one call, naming the tool, rather than propagating further up the HTTP thread.
    nlohmann::json tool_result;
    try {
        tool_result = it->second.handler(arguments);
    } catch (const JsonRpcError&) {
        throw; // its own code, e.g. McpShuttingDown's -32002: not "this tool failed"
    } catch (const std::exception& e) {
        throw std::runtime_error("Tool '" + tool_name + "' failed: " + e.what());
    } catch (...) {
        throw std::runtime_error("Tool '" + tool_name + "' failed with an unknown exception");
    }

    // Format as MCP tool result
    return {
        {"content", {{
            {"type", "text"},
            {"text", tool_result.dump()}
        }}}
    };
}

nlohmann::json OrcaMCPServer::make_success_response(const nlohmann::json& id, const nlohmann::json& result)
{
    return {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"result", result}
    };
}

nlohmann::json OrcaMCPServer::make_error_response(const nlohmann::json& id, int code, const std::string& message)
{
    return {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", {
            {"code", code},
            {"message", message}
        }}
    };
}

// Handler for get_preview_base64 tool - converts preview image to base64
nlohmann::json OrcaMCPServer::handle_get_preview_base64(const nlohmann::json& params)
{
    std::string path = params.at("path").get<std::string>();

    // Only the images this server wrote: a render or preview file directly inside the temp
    // directory. Checking that the path merely contained "orcamcp_render_" let
    // "<anywhere>/orcamcp_render_/../<file>" through.
    if (!is_mcp_image_path(path)) {
        return {
            {"status", "error"},
            {"message", "Invalid path: only render and preview images this server wrote to " +
                        mcp_image_directory() + " are allowed"}
        };
    }

    // Load image
    wxImage image;
    if (!image.LoadFile(wxString::FromUTF8(path))) {
        return {
            {"status", "error"},
            {"message", "Failed to load image file: " + path}
        };
    }

    // Encode to JPEG in memory
    wxMemoryOutputStream stream;
    image.SaveFile(stream, wxBITMAP_TYPE_JPEG);

    // Get binary data
    wxStreamBuffer* buf = stream.GetOutputStreamBuffer();
    size_t size = buf->GetBufferSize();
    std::vector<unsigned char> buffer(size);
    std::memcpy(buffer.data(), buf->GetBufferStart(), size);

    // Convert to base64 using wxWidgets
    wxString base64_wx = wxBase64Encode(buffer.data(), size);
    std::string base64_data = base64_wx.ToStdString();

    return {
        {"status", "success"},
        {"preview_base64", "data:image/jpeg;base64," + base64_data},
        {"source_path", path}
    };
}

namespace {
// Why the settings tab of `group` ("print", "filament", "printer") hides or greys out `key`: null when
// it does neither, or when no tab exists (headless). Main thread.
std::optional<std::string> tab_reason(const wxString* reason)
{
    if (reason == nullptr)
        return std::nullopt;
    return into_u8(*reason);
}

nlohmann::json unavailable_in_tab(const std::string& group, const std::string& key)
{
    Preset::Type type;
    if (group == "print")
        type = Preset::TYPE_PRINT;
    else if (group == "filament")
        type = Preset::TYPE_FILAMENT;
    else if (group == "printer")
        type = Preset::TYPE_PRINTER;
    else
        return nullptr;
    const Tab* tab = wxGetApp().get_tab(type);
    if (tab == nullptr)
        return nullptr;
    const OptionStateRegistry& registry = tab->option_state_registry();
    return unavailable_json(tab_reason(registry.hidden_reason(key)), tab_reason(registry.disabled_reason(key)));
}
} // namespace

void OrcaMCPServer::register_builtin_tools()
{
    // ==================== SERVER INFO ====================

    // quit_app - close the app from MCP without any dialog. MainFrame::on_close asks "save changes?"
    // and runs other vetoable checks only when the close event can be vetoed; Close(true) cannot be,
    // so nothing modal ever opens. The close is scheduled so this reply reaches the caller first.
    register_tool({
        "quit_app",
        ToolCategory::Info,
        "Quit the app with no dialog",
        "Quit OrcaMCP cleanly with no dialog. By default unsaved project changes are discarded, and a "
        "dialog the app is showing (get_scene_info's open_dialogs) is closed unanswered, with its own No "
        "or Cancel; the startup restore prompt keeps its backup for the next launch. Pass "
        "discard_changes=false to refuse while the project is dirty (call save_project first) or a "
        "dialog is open. A system file chooser or alert is never closed: quit_app refuses until the "
        "user closes it. If a dialog will not close within 10 s the app stays open with its changes "
        "kept, and active_warnings carries a QuitFailed entry saying why.",
        {
            {"type", "object"},
            {"properties", {
                {"discard_changes", {
                    {"type", "boolean"},
                    {"description", "Discard unsaved project changes, and close open dialogs unanswered (default true)"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            if (params.contains("discard_changes") && !params.at("discard_changes").is_boolean())
                return nlohmann::json{{"status", "error"}, {"message", "discard_changes must be a boolean"}};
            const bool discard = params.value("discard_changes", true);
            return run_on_main_thread([discard]() -> nlohmann::json {
                Plater*          plater = wxGetApp().plater();
                const ModalState modal  = current_modal_state();
                if (auto refusal = quit_refusal(modal, discard, plater != nullptr && plater->is_project_dirty()))
                    return nlohmann::json{{"status", "error"}, {"message", *refusal}};
                clear_quit_failure();
                // The main frame's close handler ends the open dialogs first (hold_close_while_modal), and
                // discards the project's changes only once the close is sure to go on.
                wxGetApp().CallAfter([]() {
                    if (wxGetApp().mainframe != nullptr)
                        wxGetApp().mainframe->Close(true);
                });
                nlohmann::json response = {{"status", "quitting"}};
                if (auto notes = quit_notes(modal); !notes.empty())
                    response["info_messages"] = notes;
                return response;
            });
        }
    });

    // restore_unsaved_items - the startup "restore unsaved items?" prompt's Yes or No. The prompt runs a modal
    // loop every tool call's work runs inside; the answer ends that loop, and the prompt's handler loads or deletes
    // the backup once this call's work has returned, so the call waits for it on the HTTP thread, as export_gcode does.
    register_tool({
        "restore_unsaved_items",
        ToolCategory::Scene,
        "Answer the crash-recovery prompt",
        "Answer the app's startup prompt \"Previously unsaved items have been detected. Do you want to restore "
        "them?\" (get_scene_info's open_dialogs shows it; the app asks after a session ended unexpectedly), as a "
        "click does, with dialogs suppressed. restore: true is its Yes: the backup loads as the project, and the "
        "answer gives the scene's objects and plates after it and project_file, the file it is named after (null "
        "for none: save it with export_3mf). restore: false is its No: the backup is deleted for good "
        "(backup_deleted), and the items cannot be brought back. The items are the user's work: decide from what "
        "the user asked, and when you cannot tell, ask them before answering. quit_app leaves the "
        "prompt unanswered and keeps the backup for the next launch. Refused when no such prompt is open.",
        {
            {"type", "object"},
            {"properties", {
                {"restore", {
                    {"type", "boolean"},
                    {"description", "true: restore the unsaved items (Yes). false: delete their backup (No)."}
                }}
            }},
            {"required", {"restore"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            if (!params.at("restore").is_boolean())
                return nlohmann::json{{"status", "error"}, {"message", "restore must be true or false"}};
            const bool restore_items = params.at("restore").get<bool>();
            const nlohmann::json answered = run_on_main_thread([restore_items]() -> nlohmann::json {
                if (auto refusal = restore_refusal(restore_prompt_open(), restore_answered_by_agent()))
                    return nlohmann::json{{"status", "error"}, {"message", *refusal}};
                if (!answer_restore_prompt(restore_items))
                    return nlohmann::json{{"status", "error"}, {"message", "the restore prompt could not be answered"}};
                return nlohmann::json{{"status", "answered"}};
            });
            if (answered.value("status", "") != "answered")
                return answered;
            std::optional<AgentRestore> restore;
            const auto restored = [&restore]() {
                try {
                    run_on_main_thread([&restore]() -> nlohmann::json {
                        restore = take_agent_restore();
                        return nullptr;
                    });
                } catch (const McpShuttingDown&) {
                    return false; // the wait's own quit check answers it
                }
                return restore.has_value();
            };
            const UiJobWait waited = wait_until(restored, tool_wait_cap(), std::chrono::milliseconds(50), [] { wxWakeUpIdle(); });
            if (waited == UiJobWait::quitting)
                return restore_answer(std::nullopt, true, 0, 0, "");
            return run_on_main_thread([&restore]() -> nlohmann::json {
                Plater* plater = wxGetApp().plater();
                nlohmann::json answer = restore_answer(restore, false, plater->model().objects.size(),
                                                       size_t(plater->get_partplate_list().get_plate_count()),
                                                       into_u8(plater->get_project_filename(".3mf")));
                answer["active_warnings"] = get_active_warnings_json(plater);
                return answer;
            });
        }
    });

    // get_server_info - every tool's name and, by section, its summary, generated from this registry on
    // each call, and the documentation sections (OrcaMCPServerInfo.cpp)
    register_tool({
        "get_server_info",
        ToolCategory::Info,
        "This guide; pass section for the rest",
        "Every tool's name by category and a quick start; section tool_summaries gives each tool's "
        "one-line summary, and the guides (concepts, workflows, examples) are fetched by section too: call "
        "it to find a tool before deciding one does not exist.",
        {
            {"type", "object"},
            {"properties", {
                {"section", {
                    {"type", "string"},
                    {"enum", server_info_section_names()},
                    {"description", "One section -- tool_summaries (every tool's one-line summary, by category) "
                                    "or a guide -- or all of them. Omit it for every tool's name by category, "
                                    "the quick start, and the list of sections with their sizes."}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return server_info(params, s_tools);
        }
    });

    // ==================== READ OPERATIONS ====================

    // get_scene_info - Get current project state
    register_tool({
        "get_scene_info",
        ToolCategory::Scene,
        "Plates, objects, bed and occupancy",
        "The scene: every plate (plate_index; is_current marks the plate per-plate tools act on, whose "
        "area `bed` is) and the objects on it, with position, size, filaments and mesh_warning, and the texture "
        "displacement state of each object: texture_layers (its layer count), needs_bake (some layer is "
        "painted and not yet baked into the mesh) and model_uv (a part carries a UV channel). Call it "
        "first. A by-object plate's print_order (the current plate only) lists the instances in the order that will print, "
        "which may differ from the object list's: a plate with no order says why. "
        "An object's object_id is what every tool's object_id takes; object_index is the same "
        "number, kept for older readers, and internal_id is the app's own number, which no tool takes. "
        "Each plate also carries `occupancy`, the complete list of what stands on it in plate "
        "millimetres -- every object's printed footprint (brim included), the prime tower's "
        "footprint (brim included) when one is printed, and the printer's excluded bed areas and collision volumes "
        "(exclusion_regions: each one's outline, Z range and the extruders it applies to). Use "
        "`occupancy`, not `model_objects`, to work out where there is free space. An object with "
        "instances on several plates is listed under each by the instances there "
        "(`instances_on_plate`): its bounding_box, position and footprint are theirs. `unplaced_objects` "
        "lists every object with an instance on no plate, and which (`unplaced_instances`). `open_dialogs` "
        "names any dialog the app is showing, waiting for the user (tool calls still run under it); "
        "`system_dialog_open` is true while a system file chooser or alert is open, `untracked_modal_loop` "
        "while a modal window no dialog accounts for runs. Every object carries `mesh_warning`, true when "
        "the object list shows its warning icon (open edges or recorded repairs), with "
        "`mesh_warning_reason`, the list's one-line reason; each such object also adds a MeshErrors "
        "warning to this response's active_warnings, saying what an agent can do about it. next_steps "
        "names get_mesh_health for an object with that icon, and get_object_components for one with a "
        "part made of several shells (a loose part or stray fragment, which shows no icon).",
        {
            {"type", "object"},
            {"properties", {
                {"with_model_object_features", {
                    {"type", "boolean"},
                    {"description", "Adds `features` to every object, unplaced_objects' too: the mesh-health numbers behind "
                                    "mesh_warning -- facets, shells, open_edges, manifold, repaired, "
                                    "errors_repaired, repaired_errors and volume_mm3 -- as get_mesh_health's "
                                    "`summary` reports them. No overhang analysis: slice to see where "
                                    "support is needed."}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }},
                {"preview_views", {
                    {"type", "integer"},
                    {"description", "Views: 4 or 8 (default: 4)"}
                }},
                {"preview_resolution", {
                    {"type", "integer"},
                    {"description", "Resolution in pixels (default: 256)"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            bool with_features = params.value("with_model_object_features", false);
            bool include_preview = params.value("include_preview", false);
            int preview_views = params.value("preview_views", 4);
            int preview_resolution = params.value("preview_resolution", 256);
            return run_on_main_thread([with_features, include_preview, preview_views, preview_resolution]() {
                // Read once: every object entry's mesh_warning and features come from it.
                const std::vector<MeshHealth> mesh_health = model_mesh_health(wxGetApp().plater()->model());
                // The current plate's print_order is read from its Print, which a settings change made just before
                // this call has not reached yet.
                std::vector<std::string> pending_messages;
                {
                    McpDialogSuppressionGuard suppression_guard;
                    apply_pending_settings(*wxGetApp().plater(), suppression_guard);
                    pending_messages = suppression_guard.messages();
                }
                nlohmann::json result = OrcaMCPPlateUtils::GetCurrentProject(with_features, mesh_health);
                if (!pending_messages.empty())
                    result["info_messages"] = pending_messages;

                add_turntable_preview_if_requested(result, include_preview, preview_views, preview_resolution);
                if (result.contains("preview_path"))
                    result["preview_hint"] = "Check the preview image to get a visual overview of objects on the current plate.";

                add_open_dialogs(result, current_modal_state());
                // Always include active warnings section, and here, where objects are reported, the
                // objects the object list flags with its warning icon.
                result["active_warnings"] = get_active_warnings_json(wxGetApp().plater());
                add_warnings(result["active_warnings"], mesh_error_warnings(wxGetApp().plater()->model(), mesh_health));
                add_next_steps(result, mesh_next_steps(wxGetApp().plater()->model(), mesh_health));

                return result;
            });
        }
    });

    // get_presets - List the presets compatible with the selected printer
    register_tool({
        "get_presets",
        ToolCategory::Config,
        "List presets; filter by type/vendor/name",
        "List the printer, filament and print presets available for the selected printer. "
        "Returns names and identifying fields only; pass summary:false for full configs. "
        "Capped per type (default 25) -- narrow it with type/vendor/name_contains, or raise limit. "
        "installed: false lists instead what the Setup Wizard offers and install_presets installs: printers "
        "(each a model and nozzle) of the installed vendors not yet installed, of a vendor not installed when "
        "vendor names it (vendors_not_installed lists them), and filaments not installed that suit the selected printer.",
        {
            {"type", "object"},
            {"properties", {
                {"type", {
                    {"type", "string"},
                    {"enum", {"printer", "filament", "print", "all"}},
                    {"description", "Only this preset type. Omit (or \"all\") for all three."}
                }},
                {"vendor", {
                    {"type", "string"},
                    {"description", "Only presets from this vendor (case-insensitive substring, e.g. \"Flashforge\")"}
                }},
                {"name_contains", {
                    {"type", "string"},
                    {"description", "Only presets whose name contains this (case-insensitive, e.g. \"PETG\")"}
                }},
                {"summary", {
                    {"type", "boolean"},
                    {"default", true},
                    {"description", "true (default): name, vendor, filament_type/printer_model and flags. "
                                    "false: also every config key of every matching preset."}
                }},
                {"limit", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Max presets per type. Default 25 with summary, 5 without. "
                                    "0 = no cap (the unfiltered summary list is ~54,600 characters "
                                    "and overflows most MCP clients)."}
                }},
                {"installed", {
                    {"type", "boolean"},
                    {"description", "true (default): the presets installed. false: printers and filaments not installed "
                                    "yet, which install_presets installs (names only; type printer or filament)."}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            bool installed = true;
            if (params.contains("installed") && !parse_boolean_param(params["installed"], installed))
                return error_response("installed must be a boolean");
            if (!installed)
                return not_installed_presets(params);
            PresetQuery query;
            query.vendor = params.value("vendor", std::string());
            query.name_contains = params.value("name_contains", std::string());
            if (params.contains("summary") && !parse_boolean_param(params["summary"], query.summary))
                return nlohmann::json{{"status", "error"}, {"message", "summary must be a boolean"}};
            if (const std::string limit_error = parse_preset_limit_param(params, query.limit); !limit_error.empty())
                return nlohmann::json{{"status", "error"}, {"message", limit_error}};

            std::string type = params.value("type", std::string());
            if (type == "all")
                type.clear();
            if (!type.empty() && type != "printer" && type != "filament" && type != "print")
                return nlohmann::json{{"status", "error"},
                                      {"message", "type must be one of: printer, filament, print, all"}};

            return run_on_main_thread([query, type]() -> nlohmann::json {
                nlohmann::json result;
                std::map<std::string, PresetListCount> counts;
                if (type.empty()) {
                    result = OrcaMCPPresetConfigUtils::GetAllPresetJson(query, counts);
                } else if (type == "printer") {
                    result = {{"printerPresets", OrcaMCPPresetConfigUtils::GetPresetsJson(
                                                     Preset::TYPE_PRINTER, query, counts["printerPresets"])}};
                } else if (type == "filament") {
                    result = {{"filamentPresets", OrcaMCPPresetConfigUtils::GetPresetsJson(
                                                      Preset::TYPE_FILAMENT, query, counts["filamentPresets"])}};
                } else {
                    result = {{"printProcessPresets", OrcaMCPPresetConfigUtils::GetPresetsJson(
                                                          Preset::TYPE_PRINT, query, counts["printProcessPresets"])}};
                }
                // Say what was searched and how much of it came back, so a caller can tell an empty
                // list from a filter that was too narrow, and knows the list is already restricted
                // to presets compatible with the selected printer. `counts` keeps its published
                // meaning -- every preset that matched -- and `returned` says how many fit.
                nlohmann::json matched_counts = nlohmann::json::object();
                nlohmann::json returned_counts = nlohmann::json::object();
                for (const auto& [key, count] : counts) {
                    matched_counts[key] = count.matched;
                    returned_counts[key] = count.returned;
                }
                const bool truncated = preset_list_truncated(counts);
                result["query"] = {
                    {"type", type.empty() ? nlohmann::json(nullptr) : nlohmann::json(type)},
                    {"vendor", query.vendor},
                    {"name_contains", query.name_contains},
                    {"summary", query.summary},
                    {"limit", preset_query_effective_limit(query.limit, query.summary)},
                    {"compatible_with_selected_printer_only", true},
                    {"counts", matched_counts},
                    {"returned", returned_counts},
                    {"truncated", truncated}
                };
                const std::string hint = preset_truncation_hint(counts);
                if (!hint.empty())
                    result["hint"] = hint;
                return result;
            });
        }
    });

    // get_edited_presets - Get currently edited presets
    register_tool({
        "get_edited_presets",
        ToolCategory::Config,
        "Every setting of the active presets",
        "Every setting of the selected printer, print and filament presets, with the unsaved (dirty) ones "
        "marked: 25-48 KB. For a few settings, or which presets are selected, use get_config_values.",
        {
            {"type", "object"},
            {"properties", nlohmann::json::object()}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([]() {
                return OrcaMCPPresetConfigUtils::GetAllEditedPresetJson();
            });
        }
    });

    // get_config_values - the selected presets, and just the settings a caller names
    register_tool({
        "get_config_values",
        ToolCategory::Config,
        "Selected presets and chosen settings",
        "Read settings by key, or which presets are selected: with no arguments, the selected printer, print (process) and each "
        "filament slot's preset, with a dirty flag for unsaved changes, in about 400 bytes. Pass keys to "
        "read just those settings -- a dozen cost well under 1 KB, against 25-48 KB for "
        "get_edited_presets -- grouped under where each lives: print, filament (one value per slot), "
        "printer or project, the type apply_config takes for it. dirty names the ones whose value "
        "differs from the saved preset, with the saved value (for a filament setting, the slots whose "
        "preset the Filament tab is editing); dirty_only keeps only those, and with no keys lists every "
        "unsaved change of the presets. Project settings have no saved preset to compare with, so they "
        "are listed under not_judged instead. Values are the slicer's text, as get_edited_presets shows "
        "them and apply_config accepts them. Credentials (printhost_apikey, printhost_password, "
        "flashforge_obico_token) are never shown: a set one reads \"<redacted>\", and a changed one is "
        "dirty as {changed: true, secret: true}. An unknown key is an error naming it (get_valid_config_keys "
        "lists valid ones); a known key that belongs to no preset type nor the project (an object-only "
        "setting) is listed under not_in_presets. unavailable gives, per group and key, why the settings "
        "tab hides (hidden) or greys out (disabled) a setting; left out for one it shows.",
        {
            {"type", "object"},
            {"properties", {
                {"keys", {
                    {"type", "array"},
                    {"items", {{"type", "string"}}},
                    {"description", "Setting keys to read, e.g. [\"support_type\", \"support_threshold_angle\"]. "
                                    "Omit for the selected presets alone."}
                }},
                {"dirty_only", {
                    {"type", "boolean"},
                    {"description", "Only settings whose value differs from the saved preset. With no keys: "
                                    "every unsaved change, beside the selected presets. Default false."}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::vector<std::string> keys;
            if (params.contains("keys") && !params["keys"].is_null()) {
                if (!params["keys"].is_array())
                    return error_response("keys must be an array of setting names");
                for (const nlohmann::json& key : params["keys"]) {
                    if (!key.is_string())
                        return error_response("keys must be an array of setting names; got " + key.dump());
                    keys.push_back(key.get<std::string>());
                }
            }
            bool dirty_only = false;
            if (params.contains("dirty_only") && !parse_boolean_param(params["dirty_only"], dirty_only))
                return error_response("dirty_only must be a boolean");
            const std::vector<std::string> unknown = unknown_config_keys(keys);
            if (!unknown.empty()) {
                std::string names;
                for (const std::string& key : unknown)
                    names += (names.empty() ? "" : ", ") + key;
                nlohmann::json refusal = error_response("Unknown setting key(s): " + names +
                                                        ". get_valid_config_keys lists the valid ones.");
                refusal["unknown_keys"] = unknown;
                return refusal;
            }
            return run_on_main_thread([keys, dirty_only]() -> nlohmann::json {
                const ConfigSources sources = config_sources_from(*wxGetApp().preset_bundle);
                if (!keys.empty()) {
                    nlohmann::json result      = config_values_json(sources, keys, dirty_only);
                    nlohmann::json unavailable = nlohmann::json::object();
                    for (const auto& [group, entries] : result["values"].items())
                        for (const auto& [key, value] : entries.items()) {
                            const nlohmann::json reason = unavailable_in_tab(group, key);
                            if (!reason.is_null())
                                unavailable[group][key] = reason;
                        }
                    if (!unavailable.empty())
                        result["unavailable"] = unavailable;
                    return result;
                }
                nlohmann::json result = {{"status", "success"}, {"presets", selected_presets_json(sources)}};
                if (dirty_only)
                    result["dirty"] = unsaved_changes_json(sources);
                return result;
            });
        }
    });

    // ==================== VISUALIZATION ====================

    // render_plate_view - Render plate thumbnail
    register_tool({
        "render_plate_view",
        ToolCategory::Visualization,
        "Render a plate, object or sliced layer",
        render_plate_view_description(),
        render_plate_view_schema(),
        [](const nlohmann::json& params) -> nlohmann::json {
            // Three steps, as repair_mesh: read the request and capture the scene (main thread), do the work that
            // needs no scene (this thread; none yet), draw (main thread). The deadline leaves 5 s for the draw.
            RenderJob      job;
            const auto     started  = std::chrono::steady_clock::now();
            const auto     deadline = started + std::max(tool_wait_cap() - std::chrono::seconds(5), std::chrono::milliseconds(0));
            job.deadline            = deadline;
            nlohmann::json early    = run_on_main_thread([&params, &job]() { return OrcaMCPPlateUtils::PrepareRender(params, job); });
            if (!early.is_null())
                return early;
            OrcaMCPPlateUtils::ComputeRender(job, stop_at(deadline));
            return run_on_main_thread([&job]() { return OrcaMCPPlateUtils::DrawRender(job); });
        }
    });

    // get_preview_base64 - Convert preview image to base64 (for remote clients)
    register_tool({
        "get_preview_base64",
        ToolCategory::Visualization,
        "An image file OrcaMCP wrote, as base64",
        "Read an image file OrcaMCP wrote (render_plate_view, include_preview) back as base64, for a client "
        "that cannot read files. It renders nothing: call render_plate_view first.",
        {
            {"type", "object"},
            {"properties", {
                {"path", {
                    {"type", "string"},
                    {"description", "Path to preview image file"}
                }}
            }},
            {"required", {"path"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return handle_get_preview_base64(params);
        }
    });

    // ==================== CONFIGURATION ====================

    // select_preset - Select a preset
    register_tool({
        "select_preset",
        ToolCategory::Config,
        "Switch a preset, or one filament slot's",
        "Select a printer, filament, or print preset by name. With type 'filament', pass slot "
        "(1-based) to set just that filament slot, like the sidebar filament combo; without slot, only "
        "with one physical slot (since 2.5.0.6: with several it is refused, as it changed no slot), and "
        "dirty preset changes are discarded. "
        "With type 'printer', the response lists the resulting filaments (slot, preset, colour, "
        "previous_color) and, per slot, color_source as observed across the switch: 'unchanged', "
        "'remembered' (the colour last saved for that printer, applied by Remember printer configuration, "
        "on by default, and only to a project that is unsaved and uses filament 1 alone: a saved project, "
        "or one using another filament, keeps its filaments and colours), 'default' (#26A69A for a slot "
        "nothing was saved for) or 'other'. colors_source "
        "sums them up, 'mixed' when they differ. To change individual settings, use apply_config.",
        {
            {"type", "object"},
            {"properties", {
                {"type", {
                    {"type", "string"},
                    {"enum", {"printer", "filament", "print"}},
                    {"description", "Preset type"}
                }},
                {"name", {
                    {"type", "string"},
                    {"description", "Preset name"}
                }},
                {"slot", {
                    {"type", "integer"},
                    {"description", "Filament slot to set, 1-based. Only valid with type 'filament'."}
                }}
            }},
            {"required", {"type", "name"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string type = params["type"];
            std::string name = params["name"];
            int  slot     = 0;
            bool has_slot = params.contains("slot") && !params["slot"].is_null();
            if (has_slot) {
                if (!parse_integer_param(params["slot"], slot)) {
                    return nlohmann::json{{"status", "error"},
                                          {"message", "slot must be an integer (1-based filament slot), got: " +
                                                          params["slot"].dump()}};
                }
                if (type != "filament") {
                    return nlohmann::json{{"status", "error"},
                                          {"message", "slot is only valid with type 'filament'"}};
                }
            }

            return run_on_main_thread([type, name, slot, has_slot]() -> nlohmann::json {
                // Suppress any dialogs during preset selection, and report what they said on the
                // failure path too: a printer switch that did not take has already discarded the
                // unsaved preset edits, and the message saying so must not be lost.
                McpDialogSuppressionGuard suppression_guard;
                return suppression_guard.report(select_preset_now(type, name, slot, has_slot));
            });
        }
    });

    // apply_config - Apply print settings
    register_tool({
        "apply_config",
        ToolCategory::Config,
        "Change settings, several in one call",
        "Change settings of the selected print, filament or printer preset, or of the project -- layer "
        "height, supports, infill, walls, speeds, temperatures -- several in one call. Types: print | "
        "filament | printer | project. The change stays unsaved in the preset until save_preset. To switch "
        "to another preset, use select_preset; for one object only, set_object_config; for a slot's colour "
        "on the plate, set_filament_color. The global bed type is project key curr_bed_type, set as the "
        "sidebar's bed-type list sets it (the plates that follow it lose their slice, and the printer "
        "remembers it); a bed type the printer does not offer is refused, and so is any change on a printer "
        "with one bed type, where the sidebar greys the list out. A plate's own bed type: set_plate_settings. "
        "Filament settings go to one slot's preset: filament_slot names it, as the slot's Edit does (required "
        "with more than one physical slot, since 2.5.0.6), and the answer's filament says which preset and "
        "slots it reached. A preset other slots share is refused unless include_sharing_slots; switching the "
        "Filament settings to another slot's preset is refused while they hold unsaved changes (save_preset or "
        "reset_preset first). unavailable lists the written settings a settings tab hides or greys out, "
        "each with its reason (key, hidden, disabled), so a change that takes no effect says why.",
        {
            {"type", "object"},
            {"properties", {
                {"filament_slot", {
                    {"type", "integer"},
                    {"description", "The filament slot (1-based) whose preset the filament settings change; required with "
                                    "more than one physical slot. A mixed slot has none: set_mixed_filament."}
                }},
                {"include_sharing_slots", {
                    {"type", "boolean"},
                    {"description", "With filament_slot: change its preset even when other slots use it too, which the "
                                    "change reaches as well. Default false: refused, naming how to give the slot its own."}
                }},
                {"settings", {
                    {"type", "array"},
                    {"description", "Settings array"},
                    {"items", {
                        {"type", "object"},
                        {"properties", {
                            {"type", {
                                {"type", "string"},
                                {"enum", {"print", "filament", "printer", "project"}},
                                {"description", "Setting type"}
                            }},
                            {"key", {
                                {"type", "string"},
                                {"description", "Key name"}
                            }},
                            {"value", {
                                {"description", "Value"}
                            }}
                        }},
                        {"required", {"type", "key", "value"}},
                        // An item carrying anything else (an object_id, a plate) means something this
                        // tool does not do: the setting would be applied to the whole preset.
                        {"additionalProperties", false}
                    }}
                }}
            }},
            {"required", {"settings"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            nlohmann::json settings;
            std::string    settings_error;
            if (!parse_settings_param(params.value("settings", nlohmann::json()), settings, settings_error, /*with_type=*/true))
                return error_response(settings_error);
            std::optional<int> filament_slot;
            if (params.contains("filament_slot")) {
                int slot = 0;
                if (!parse_integer_param(params["filament_slot"], slot))
                    return error_response("filament_slot must be an integer, 1-based");
                filament_slot = slot;
            }
            bool include_sharing_slots = false;
            if (params.contains("include_sharing_slots")) {
                if (!parse_boolean_param(params["include_sharing_slots"], include_sharing_slots))
                    return error_response("include_sharing_slots must be a boolean");
                if (!filament_slot)
                    return error_response("include_sharing_slots goes with filament_slot: name the slot whose preset to change");
            }
            const bool writes_filament = std::any_of(settings.begin(), settings.end(),
                                                     [](const nlohmann::json& item) { return item.value("type", "") == "filament"; });
            if (filament_slot && !writes_filament)
                return error_response("filament_slot goes with filament settings (type filament), and this call has none");
            return run_on_main_thread([settings, filament_slot, include_sharing_slots, writes_filament]() {
                McpDialogSuppressionGuard suppression_guard;

                // Which slot's preset the filament settings go to: the one filament_slot names, pointed at as
                // its Edit does, or with one physical slot that one. Decided before anything is written.
                if (writes_filament) {
                    const FilamentSlotsState slots = filament_slots_state();
                    if (filament_slot) {
                        SlotEdit plan;
                        if (const auto refusal = slot_edit_refusal(slots, *filament_slot, include_sharing_slots, plan))
                            return error_response(*refusal);
                        std::string error;
                        if (!point_filament_settings_at(plan, error))
                            return suppression_guard.report(error_response(error + ". Nothing was changed."));
                    } else if (const auto refusal = slot_needed_refusal(slots, "filament_slot"))
                        return error_response(*refusal + ". Nothing was changed.");
                }

                // The wire format is a flat list of {type, key, value} items (existing, published
                // contract). OrcaMCPPresetConfigUtils::ApplyConfig operates on a batch of settings
                // per type ({"type":..., "settings": {key: value, ...}}), so group by type here,
                // preserving each type's first-seen order.
                //
                // Grouping collapses a key listed twice for the same type into one write, so the
                // earlier values are dropped. That is still the behaviour (last one wins, as it
                // would be with two separate calls), but it is reported instead of silent: a
                // caller that builds a batch programmatically otherwise has no way to notice that
                // half of it never took effect.
                std::vector<std::string> type_order;
                std::map<std::string, nlohmann::json> grouped_settings;
                std::vector<std::pair<std::string, std::string>> duplicate_order;  // (type, key), first seen
                std::map<std::pair<std::string, std::string>, int> occurrences;
                for (const auto& item : settings) {
                    const std::string type = item.value("type", "");
                    const std::string key = item.value("key", "");
                    if (grouped_settings.find(type) == grouped_settings.end()) {
                        grouped_settings[type] = nlohmann::json::object();
                        type_order.push_back(type);
                    }
                    const int count = ++occurrences[{type, key}];
                    if (count == 2)
                        duplicate_order.push_back({type, key});
                    grouped_settings[type][key] = item.at("value");
                }

                nlohmann::json duplicate_keys = nlohmann::json::array();
                for (const auto& [type, key] : duplicate_order) {
                    duplicate_keys.push_back({
                        {"type", type},
                        {"key", key},
                        {"occurrences", occurrences[{type, key}]},
                        {"applied_value", grouped_settings[type][key]}
                    });
                }

                nlohmann::json applied_keys = nlohmann::json::array();
                nlohmann::json invalid_keys = nlohmann::json::array();
                nlohmann::json unknown_keys = nlohmann::json::array();
                nlohmann::json rejected_values = nlohmann::json::array();
                bool has_error = false;
                bool has_invalid = false;
                // Writing a slot's colour rewrites filament_multi_colour and filament_colour_type
                // with it, which turns a gradient into one flat colour. That is the right thing to
                // do -- it is what the colour picker does -- but a caller that is never told has no
                // way to know a spool's second colour is gone.
                std::vector<int> flattened_slots;
                std::vector<std::string> color_errors;

                std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>> written;
                for (const auto& type : type_order) {
                    nlohmann::json config_item = {{"type", type}, {"settings", grouped_settings[type]}};
                    ApplyConfigResult result = OrcaMCPPresetConfigUtils::ApplyConfig(config_item);
                    written.emplace_back(type, result.written);
                    if (!result.error.empty()) {
                        has_error = true;
                    }
                    if (!result.invalid.empty()) {
                        has_invalid = true;
                    }
                    for (const auto& key : result.applied) applied_keys.push_back(key);
                    for (const auto& key : result.invalid) invalid_keys.push_back(key);
                    for (const auto& key : result.unknown) unknown_keys.push_back(key);
                    for (const auto& rejected : result.rejected)
                        rejected_values.push_back({{"key", rejected.key},
                                                   {"reason", rejected.reason},
                                                   {"expected", rejected.expected}});
                    flattened_slots.insert(flattened_slots.end(), result.flattened_slots.begin(),
                                           result.flattened_slots.end());
                    color_errors.insert(color_errors.end(), result.color_errors.begin(), result.color_errors.end());
                }
                OrcaMCPPresetConfigUtils::UpdatePresetTabs();
                // A value the settings' own rules changed right after it was written did not take: it is
                // reported with what it is now, not as applied.
                for (const auto& [type, values] : written)
                    for (const auto& changed : OrcaMCPPresetConfigUtils::ChangedAfterWrite(type, values)) {
                        applied_keys.erase(std::remove(applied_keys.begin(), applied_keys.end(), changed.key), applied_keys.end());
                        invalid_keys.push_back(changed.key);
                        rejected_values.push_back({{"key", changed.key}, {"reason", changed.reason}, {"expected", changed.expected}});
                        has_invalid = true;
                    }

                // Settings now written that a tab hides or greys out, with its reason; read after the tabs
                // were updated so the reasons are current.
                nlohmann::json unavailable = nlohmann::json::array();
                for (const auto& [type, values] : written)
                    for (const auto& [key, value] : values) {
                        if (std::find(applied_keys.begin(), applied_keys.end(), key) == applied_keys.end())
                            continue;
                        const nlohmann::json reason = unavailable_in_tab(type, key);
                        if (!reason.is_null())
                            unavailable.push_back({{"key", key}, {"hidden", reason["hidden"]}, {"disabled", reason["disabled"]}});
                    }

                std::string status = has_error ? "error" : (has_invalid ? "partial" : "success");

                Plater* plater = wxGetApp().plater();
                nlohmann::json response = {
                    {"status", status},
                    {"applied_keys", applied_keys},
                    {"invalid_keys", invalid_keys},
                    // invalid_keys is the union of the two, kept because it is the published field.
                    // These two say which problem it was: a key that does not exist, or a value
                    // this key would not take -- and for the second, the shape that would work.
                    {"unknown_keys", unknown_keys},
                    {"rejected_values", rejected_values},
                    {"duplicate_keys", duplicate_keys},
                    {"active_warnings", get_active_warnings_json(plater)}
                };
                if (!unavailable.empty())
                    response["unavailable"] = unavailable;
                if (writes_filament) {
                    // Where the filament settings went: the preset the Filament settings edit, and every slot
                    // using it, which all print with the change.
                    const FilamentSlotsState slots  = filament_slots_state();
                    response["filament"] = {{"slot", filament_slot.value_or(1)},
                                            {"preset", slots.edited_preset},
                                            {"slots", slots_using(slots, slots.edited_preset)}};
                }
                auto info_messages = suppression_guard.messages();
                if (!flattened_slots.empty()) {
                    response["flattened_gradient_slots"] = flattened_slots;
                    for (int slot : flattened_slots)
                        info_messages.push_back("Filament slot " + std::to_string(slot) +
                                                " held a multi-colour gradient; it is now the single colour that "
                                                "was written.");
                }
                // A colour that could not be written to all three keys leaves the slot's colour,
                // swatch and preview disagreeing, which is exactly what those keys exist to prevent.
                if (!color_errors.empty()) {
                    if (status == "success")
                        response["status"] = "partial";
                    for (const auto& message : color_errors)
                        info_messages.push_back(message);
                }
                if (!info_messages.empty()) {
                    response["info_messages"] = info_messages;
                }
                return response;
            });
        }
    });

    // install_presets - The Setup Wizard's install of printers and filaments not yet installed
    register_tool({
        "install_presets",
        ToolCategory::Config,
        "Install printer or filament presets",
        "Install printer and filament presets the user has not installed, as the Setup Wizard does: a printer's "
        "vendor profiles are laid into the app's data folder when its vendor is not installed yet, and its model "
        "and nozzle are enabled; a filament is enabled. Names as get_presets {installed: false} lists them; a printer "
        "of a vendor whose folder does not begin its name (Bambu Lab's is BBL) needs vendor. Every preset is reloaded "
        "and the selected printer, print preset, filament slots and colours stay as they were (selection_kept) unless one "
        "is no longer shown for the printer (selection_changed names each), the filament maps put back "
        "(filament_maps_restored); a printer is not "
        "selected: next_steps names select_preset. Answers installed, already_installed, vendors_added, "
        "filaments_enabled (the filaments the app enables with a new printer too) and project_settings_changed. "
        "Refused while slicing, while a job runs, over unsaved preset changes (save_preset or reset_preset first) and "
        "while the project carries presets of its own (a 3MF's), which the reload would drop: save_project, new_project, "
        "install, then load_project the file again. Not undoable: it writes the data folder.",
        {
            {"type", "object"},
            {"properties", {
                {"printers", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Printer preset names, e.g. \"Flashforge AD5X 0.4 nozzle\""}}},
                {"filaments", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Filament preset names"}}},
                {"vendor", {{"type", "string"}, {"description", "The vendor of printers not installed, when its folder does not begin their names (e.g. \"BBL\")"}}}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::vector<std::string> printers, filaments;
            for (const auto& [key, names] : {std::pair<const char*, std::vector<std::string>*>{"printers", &printers}, {"filaments", &filaments}}) {
                if (!params.contains(key))
                    continue;
                if (!params[key].is_array())
                    return error_response(std::string(key) + " must be an array of preset names");
                for (const nlohmann::json& name : params[key]) {
                    if (!name.is_string() || name.get<std::string>().empty())
                        return error_response(std::string(key) + " must be an array of preset names; got " + name.dump());
                    names->push_back(name.get<std::string>());
                }
            }
            if (printers.empty() && filaments.empty())
                return error_response("install_presets needs something to install: printers or filaments (preset names, as "
                                      "get_presets {installed: false} lists them)");
            std::optional<std::string> vendor;
            if (params.contains("vendor")) {
                if (!params["vendor"].is_string() || params["vendor"].get<std::string>().empty())
                    return error_response("vendor must be a vendor's name or folder, e.g. \"BBL\"");
                vendor = params["vendor"].get<std::string>();
            }

            // What is installed, and whether an install may go on, from the app.
            std::optional<std::string>   refusal;
            std::vector<CatalogPrinter>  known_printers;
            std::vector<CatalogFilament> known_filaments;
            auto read_app = [&]() {
                Plater& plater  = *wxGetApp().plater();
                refusal         = install_refusal(pipeline_state(plater, plater.get_partplate_list().get_plate_count()),
                                                  !plater.get_ui_job_worker().is_idle(), OrcaMCPPresetConfigUtils::UnsavedPresetChanges(),
                                                  OrcaMCPPresetConfigUtils::ProjectEmbeddedPresets());
                known_printers  = catalog_printers(*wxGetApp().preset_bundle);
                known_filaments = catalog_filaments(*wxGetApp().preset_bundle);
                return nlohmann::json();
            };
            run_on_main_thread(read_app);
            if (refusal)
                return error_response(*refusal);

            // Printers no installed vendor has: read the vendors the names (or vendor) point to as shipped, on
            // this thread, as the Setup Wizard reads them off the GUI thread.
            std::vector<std::string> unresolved;
            for (const std::string& name : printers)
                if (std::none_of(known_printers.begin(), known_printers.end(), [&name](const CatalogPrinter& p) { return p.name == name; }))
                    unresolved.push_back(name);
            std::vector<std::string> errors;
            if (!unresolved.empty()) {
                const std::vector<CatalogPrinter> shipped = shipped_printers_of(vendors_to_search(uninstalled_vendors(), vendor, unresolved), errors);
                known_printers.insert(known_printers.end(), shipped.begin(), shipped.end());
            }

            PresetInstallPlan plan;
            if (const auto unknown = plan_preset_install(printers, filaments, known_printers, known_filaments, plan)) {
                nlohmann::json answer = error_response(*unknown);
                if (!errors.empty())
                    answer["errors"] = errors;
                return answer;
            }
            if (!plan.installs_anything())
                return {{"status", "success"}, {"changed", false}, {"already_installed", plan.already_installed}};

            return run_on_main_thread([plan]() -> nlohmann::json {
                McpDialogSuppressionGuard guard;
                // Checked again where the install runs: the app may have started a slice or a job meanwhile.
                Plater& plater = *wxGetApp().plater();
                if (const auto refusal = install_refusal(pipeline_state(plater, plater.get_partplate_list().get_plate_count()),
                                                         !plater.get_ui_job_worker().is_idle(), OrcaMCPPresetConfigUtils::UnsavedPresetChanges(),
                                                  OrcaMCPPresetConfigUtils::ProjectEmbeddedPresets()))
                    return error_response(*refusal);
                return guard.report(OrcaMCPPresetConfigUtils::InstallPresets(plan));
            });
        }
    });

    // clone_preset - Clone/duplicate an existing preset
    register_tool({
        "clone_preset",
        ToolCategory::Config,
        "Copy a preset under a new name",
        "Clone a preset with a new name.",
        {
            {"type", "object"},
            {"properties", {
                {"type", {
                    {"type", "string"},
                    {"enum", {"printer", "filament", "print"}},
                    {"description", "Preset type"}
                }},
                {"source_name", {
                    {"type", "string"},
                    {"description", "Source preset name"}
                }},
                {"new_name", {
                    {"type", "string"},
                    {"description", "New preset name"}
                }}
            }},
            {"required", {"type", "source_name", "new_name"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string type = params["type"];
            std::string source_name = params["source_name"];
            std::string new_name = params["new_name"];
            return run_on_main_thread([type, source_name, new_name]() {
                McpDialogSuppressionGuard suppression_guard;
                try {
                    OrcaMCPPresetConfigUtils::ClonePreset(type, source_name, new_name);
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {
                        {"status", "success"},
                        {"message", "Preset '" + source_name + "' cloned to '" + new_name + "'"},
                        {"cloned_preset", new_name}
                    };
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                } catch (const std::exception& e) {
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {{"status", "error"}, {"error", e.what()}};
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                }
            });
        }
    });

    // save_preset - Save dirty changes to a preset
    register_tool({
        "save_preset",
        ToolCategory::Config,
        "Save edited settings to a preset",
        "Save the edited settings of the print, filament or printer preset, to that preset or with name as a new "
        "one, as the settings tab's Save does. A filament preset saved under a new name takes over every slot that "
        "used the old one (the answer's slots), and one saved from a system preset is made compatible with the "
        "selected printer only. A system preset cannot be overwritten: give a name.",
        {
            {"type", "object"},
            {"properties", {
                {"type", {
                    {"type", "string"},
                    {"enum", {"printer", "filament", "print"}},
                    {"description", "Preset type"}
                }},
                {"name", {
                    {"type", "string"},
                    {"description", "Save as new name. If omitted, saves to current preset."}
                }}
            }},
            {"required", {"type"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string type = params["type"];
            std::string name = params.value("name", "");
            return run_on_main_thread([type, name]() {
                McpDialogSuppressionGuard suppression_guard;
                try {
                    const std::string saved_name = OrcaMCPPresetConfigUtils::SavePreset(type, name);
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {
                        {"status", "success"},
                        {"message", "Preset saved successfully"},
                        {"saved_preset", saved_name}
                    };
                    if (type == "filament")
                        response["slots"] = slots_using(filament_slots_state(), saved_name);
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                } catch (const std::exception& e) {
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {{"status", "error"}, {"error", e.what()}};
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                }
            });
        }
    });

    // delete_preset - Delete a user-created preset
    register_tool({
        "delete_preset",
        ToolCategory::Config,
        "Delete a user preset",
        "Delete a user-created preset.",
        {
            {"type", "object"},
            {"properties", {
                {"type", {
                    {"type", "string"},
                    {"enum", {"printer", "filament", "print"}},
                    {"description", "Preset type"}
                }},
                {"name", {
                    {"type", "string"},
                    {"description", "Preset name"}
                }}
            }},
            {"required", {"type", "name"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string type = params["type"];
            std::string name = params["name"];
            return run_on_main_thread([type, name]() {
                McpDialogSuppressionGuard suppression_guard;
                try {
                    OrcaMCPPresetConfigUtils::DeletePreset(type, name);
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {
                        {"status", "success"},
                        {"message", "Preset '" + name + "' deleted successfully"}
                    };
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                } catch (const std::exception& e) {
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {{"status", "error"}, {"error", e.what()}};
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                }
            });
        }
    });

    // reset_preset - Discard dirty changes and revert to saved state
    register_tool({
        "reset_preset",
        ToolCategory::Config,
        "Discard unsaved preset edits",
        "Discard unsaved preset changes.",
        {
            {"type", "object"},
            {"properties", {
                {"type", {
                    {"type", "string"},
                    {"enum", {"printer", "filament", "print"}},
                    {"description", "Preset type"}
                }}
            }},
            {"required", {"type"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string type = params["type"];
            return run_on_main_thread([type]() {
                McpDialogSuppressionGuard suppression_guard;
                try {
                    OrcaMCPPresetConfigUtils::ResetPreset(type);
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {
                        {"status", "success"},
                        {"message", "Preset changes discarded for " + type}
                    };
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                } catch (const std::exception& e) {
                    auto info_messages = suppression_guard.messages();
                    nlohmann::json response = {{"status", "error"}, {"error", e.what()}};
                    if (!info_messages.empty()) {
                        response["info_messages"] = info_messages;
                    }
                    return response;
                }
            });
        }
    });

    // ==================== MODEL MANIPULATION ====================

    // auto_orient - Auto-orient all objects
    register_tool({
        "auto_orient",
        ToolCategory::Models,
        "Orient the current plate's objects",
        "Orient every object on the current plate for printing (least overhang to support, most bed "
        "contact), as the plate's Auto Rotate does, and "
        "answer once the orient has been applied: status success with objects, each one's placement "
        "(position, rotation_degrees, scale, changed, and rotate_object's placement fields). The orient runs in the "
        "background while this waits, up to the bridge's cap (15 s below ORCAMCP_TIMEOUT); still running "
        "then, status orient_started with finished false, and get_slicing_status's ui_job says when it has "
        "finished. status cancelled when the app cancelled it (nothing moved); refused while another job runs.",
        {
            {"type", "object"},
            {"properties", {
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path, drawn once the orient has been applied"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_plate_ui_job("auto_orient", UiJobKind::orient, params.value("include_preview", false),
                                    "Check the preview image to see how objects are now oriented on the plate.");
        }
    });

    // arrange_objects - Arrange one plate, or every plate, with the arrange menu's options (OrcaMCPArrangeTools.cpp)
    register_tool({
        "arrange_objects",
        ToolCategory::Models,
        "Arrange a plate's objects or all plates",
        "Arrange the objects on a plate -- the current one, or plate_index, made current first as the plate's own Arrange icon does -- "
        "or with all_plates every object on every plate that is not locked, as the A key does (it may add plates, and move "
        "unprintable objects to a plate after the last). The arrange menu's options this call gives (spacing_mm, auto_rotate, "
        "allow_multiple_materials, align_to_y_axis, avoid_calibration_region, reset_options) are saved as the menu saves them, and "
        "every later arrange uses them, clone_object's and fill_bed_with_instances' too; arrange_options reports the ones in force. "
        "An arrange re-sorts every object in the scene, those on other plates too: object_id_changes lists each object whose "
        "object_id changed. "
        "Answered once the arrange has been applied: status success with objects, each one's placement (position, rotation_degrees, "
        "scale, changed, and rotate_object's placement fields, and previous_object_id when the arrange moved it in the object list: "
        "an arrange re-sorts the objects, so re-read object_id). The arrange runs in the background while this waits, up to the "
        "bridge's cap (15 s below ORCAMCP_TIMEOUT); still running then, status arrange_started with finished false, and "
        "get_slicing_status's ui_job says when it has finished. status cancelled when the app cancelled it (nothing moved). Refused "
        "for a locked plate (set_plate_settings unlocks it) and while another job runs.",
        {
            {"type", "object"},
            {"properties", arrange_objects_properties()}
        },
        [](const nlohmann::json& params) -> nlohmann::json { return arrange_objects(params); }
    });

    // undo - Undo last operation
    register_tool({
        "undo",
        ToolCategory::History,
        "Undo the last operation",
        "Undo the last operation.",
        {
            {"type", "object"},
            {"properties", {
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            bool include_preview = params.value("include_preview", false);
            return run_on_main_thread([include_preview]() { return step_through_history(/*undo=*/true, include_preview); });
        }
    });

    // redo - Redo last undone operation
    register_tool({
        "redo",
        ToolCategory::History,
        "Redo the last undone operation",
        "Redo the last undone operation",
        {
            {"type", "object"},
            {"properties", {
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            bool include_preview = params.value("include_preview", false);
            return run_on_main_thread([include_preview]() { return step_through_history(/*undo=*/false, include_preview); });
        }
    });

    // ==================== PER-OBJECT SETTINGS ====================

    // get_object_config - Get per-object settings
    register_tool({
        "get_object_config",
        ToolCategory::PerObject,
        "Setting overrides of an object or part",
        "Get per-object setting overrides, or with volume_id those of one part or modifier.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "This volume's overrides (as get_object_info lists them) instead of the object's"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            std::string              volume_error;
            const std::optional<int> volume_id = OrcaMCP::read_volume_id(params, volume_error);
            if (!volume_error.empty())
                return error_response(volume_error);
            return run_on_main_thread([object_id, volume_id]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];
                if (volume_id)
                    if (const auto error = OrcaMCP::volume_id_error(object_id, *obj, *volume_id))
                        return error_response(*error);
                const ModelVolume*        volume = volume_id ? obj->volumes[size_t(*volume_id)] : nullptr;
                const DynamicPrintConfig& cfg    = volume ? volume->config.get() : obj->config.get();

                nlohmann::json config_json = nlohmann::json::object();
                for (const std::string& key : cfg.keys()) {
                    config_json[key] = cfg.opt_serialize(key);
                }

                nlohmann::json answer = {
                    {"object_id", object_id},
                    {"object_name", obj->name},
                    {"config", config_json},
                    {"has_overrides", !cfg.keys().empty()}
                };
                if (volume) {
                    answer["volume_id"]   = *volume_id;
                    answer["volume_name"] = volume->name;
                    answer["volume_type"] = OrcaMCP::volume_type_name(volume->type());
                }
                return answer;
            });
        }
    });

    // set_object_config - Set per-object settings (supports batch)
    register_tool({
        "set_object_config",
        ToolCategory::PerObject,
        "Override settings for one object",
        "Override settings for one object only (supports, infill, walls, layer height, ...), leaving the "
        "presets and the other objects alone -- or, with volume_id, for one part or modifier (region settings: "
        "walls, infill, speeds, ...; a modifier changes only the settings it is given). An object takes the "
        "settings its tab in the app offers (object and region settings, and extruder), a part region settings "
        "only; any other key -- a printer, filament or whole-print setting, never read per object -- is refused "
        "into rejected_values with the reason and where it belongs, as is an object-only key on a part. A "
        "negative volume, blocker or enforcer takes none.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Set these on this volume (as get_object_info lists them) instead of the object"}
                }},
                {"settings", {
                    {"type", "array"},
                    {"description", "Settings array"},
                    {"items", {
                        {"type", "object"},
                        {"properties", {
                            {"key", {{"type", "string"}}},
                            // No "type" constraint, matching apply_config: a list-typed key takes a
                            // JSON array (see config_value_to_string), so advertising string-only
                            // would have a schema-validating client reject an array the handler
                            // accepts, before it ever reached the bridge.
                            {"value", {{"description", "Value, or an array of values for a list-typed key"}}}
                        }},
                        {"required", {"key", "value"}},
                        {"additionalProperties", false}
                    }}
                }},
                {"configs", {
                    {"type", "array"},
                    {"description", "Batch configs array"},
                    {"items", {
                        {"type", "object"},
                        {"properties", {
                            {"object_id", {{"type", "integer"}}},
                            {"volume_id", {{"type", "integer"}, {"minimum", 0}}},
                            {"settings", {
                                {"type", "array"},
                                {"items", {
                                    {"type", "object"},
                                    {"properties", {
                                        {"key", {{"type", "string"}}},
                                        {"value", {{"description", "Value, or an array of values for a list-typed key"}}}
                                    }},
                                    {"required", {"key", "value"}},
                                    {"additionalProperties", false}
                                }}
                            }}
                        }},
                        {"required", {"object_id", "settings"}},
                        {"additionalProperties", false}
                    }}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // Build list of configs to process: an object, or one of its volumes, and its settings.
            struct ConfigTarget
            {
                int                object_id = -1;
                std::optional<int> volume_id;
                nlohmann::json     settings;
            };
            std::vector<ConfigTarget> config_list;

            // One object's settings, read the way every tool reads them (parse_integer_param,
            // parse_settings_param): a malformed one is refused with what is wrong, not the JSON
            // library's type_error.
            std::string read_error;
            const auto  read_config = [&config_list, &read_error](const nlohmann::json& item, const std::string& at) {
                int                object_id = -1;
                std::optional<int> volume_id;
                nlohmann::json     settings;
                if (!item.contains("object_id") || !parse_integer_param(item["object_id"], object_id)) {
                    read_error = at + "object_id must be an integer";
                    return false;
                }
                std::string volume_error;
                volume_id = OrcaMCP::read_volume_id(item, volume_error);
                if (!volume_error.empty()) {
                    read_error = at + volume_error;
                    return false;
                }
                if (!parse_settings_param(item.value("settings", nlohmann::json()), settings, read_error)) {
                    read_error = at + read_error;
                    return false;
                }
                config_list.push_back({object_id, volume_id, settings});
                return true;
            };
            if (params.contains("configs")) {
                if (!params["configs"].is_array())
                    return error_response("configs must be a list of {object_id, settings}");
                for (size_t i = 0; i < params["configs"].size(); ++i)
                    if (!params["configs"][i].is_object() || !read_config(params["configs"][i], "configs[" + std::to_string(i) + "]: "))
                        return error_response(read_error.empty() ? "configs[" + std::to_string(i) + "] must be an object {object_id, settings}"
                                                                 : read_error);
            } else if (params.contains("object_id") && params.contains("settings")) {
                if (!read_config(params, ""))
                    return error_response(read_error);
            } else {
                return nlohmann::json{
                    {"status", "error"},
                    {"message", "Either (object_id + settings) or configs array is required"}
                };
            }

            return run_on_main_thread([config_list]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();
                ConfigSubstitutionContext context(ForwardCompatibilitySubstitutionRule::Enable);

                nlohmann::json results = nlohmann::json::array();
                bool any_changes = false;
                // One undo step for the whole call, before its first change, as the GUI takes one per edit.
                SnapshotOnce snapshot([plater] { plater->take_snapshot("Change object settings"); });

                for (const ConfigTarget& target : config_list) {
                    const int             object_id = target.object_id;
                    const nlohmann::json& settings  = target.settings;
                    nlohmann::json obj_result;
                    obj_result["object_id"] = object_id;

                    if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                        obj_result["status"] = "error";
                        obj_result["message"] = "Invalid object_id";
                        results.push_back(obj_result);
                        continue;
                    }
                    ModelObject* obj = model.objects[object_id];
                    // The object's settings, or with volume_id one volume's: a part or modifier takes region
                    // settings only (its tab in the app), a negative or support volume none.
                    ModelVolume* volume = nullptr;
                    if (target.volume_id) {
                        obj_result["volume_id"] = *target.volume_id;
                        std::optional<std::string> refusal = OrcaMCP::volume_id_error(object_id, *obj, *target.volume_id);
                        if (!refusal)
                            refusal = OrcaMCP::volume_settings_refusal(object_id, *target.volume_id, *obj->volumes[size_t(*target.volume_id)]);
                        if (refusal) {
                            obj_result["status"]  = "error";
                            obj_result["message"] = *refusal;
                            results.push_back(obj_result);
                            continue;
                        }
                        volume = obj->volumes[size_t(*target.volume_id)];
                    }
                    ModelConfig&                  own_config = volume ? static_cast<ModelConfig&>(volume->config) : static_cast<ModelConfig&>(obj->config);
                    const OrcaMCP::SettingsHolder holder     = volume ? OrcaMCP::SettingsHolder::part : OrcaMCP::SettingsHolder::object;
                    // Read apart first, so the snapshot is taken only when a value really changes.
                    DynamicPrintConfig parsed;
                    std::vector<std::string> applied_keys;
                    std::vector<std::string> invalid_keys;
                    // Same shape as apply_config: a key listed twice for one object is applied
                    // twice, last value wins, and the caller is told rather than left guessing.
                    std::vector<std::string> duplicate_order;
                    std::map<std::string, int> occurrences;

                    std::vector<std::string> unknown_keys;
                    nlohmann::json rejected_values = nlohmann::json::array();

                    for (const auto& item : settings) {
                        std::string key = item["key"];
                        if (++occurrences[key] == 2)
                            duplicate_order.push_back(key);

                        const ConfigOptionDef* def = print_config_def.get(key);
                        if (def == nullptr) {
                            invalid_keys.push_back(key);
                            unknown_keys.push_back(key);
                            continue;
                        }
                        // A key the object's (or the part's) tab in the app does not offer is stored but never
                        // read per object: refused, with where it belongs.
                        if (const auto misplaced = OrcaMCP::setting_key_refusal(key, holder)) {
                            invalid_keys.push_back(key);
                            rejected_values.push_back({{"key", key}, {"reason", *misplaced}});
                            continue;
                        }
                        // Same shaping apply_config uses (config_value_to_string): a list-typed key
                        // takes a JSON array, and a shape that cannot work is reported rather than
                        // stored as the literal text of the array.
                        const ConfigValueText shaped = config_value_to_string(item["value"], def->type);
                        if (!shaped.ok) {
                            invalid_keys.push_back(key);
                            rejected_values.push_back({{"key", key},
                                                       {"reason", shaped.reason},
                                                       {"expected", config_value_expected_shape(def->type)}});
                            continue;
                        }

                        try {
                            parsed.set_deserialize(key, shaped.text, context);
                        } catch (const std::exception& e) {
                            invalid_keys.push_back(key);
                            rejected_values.push_back({{"key", key},
                                                       {"reason", std::string("could not be read as a value: ") + e.what()},
                                                       {"expected", config_value_expected_shape(def->type)}});
                        }
                    }
                    // A filament slot the project does not have, or a mixed one for support, as the app's lists
                    // never offer it: the slicer would read it as it is.
                    for (const auto& [key, reason] : refused_filament_numbers(filament_slots_state(), parsed)) {
                        parsed.erase(key);
                        invalid_keys.push_back(key);
                        rejected_values.push_back({{"key", key}, {"reason", reason}, {"expected", filament_number_expected()}});
                    }

                    bool changed = false;
                    for (const std::string& key : parsed.keys()) {
                        const ConfigOption* now = own_config.option(key);
                        if (now == nullptr || !(*now == *parsed.option(key))) {
                            snapshot.before_change();
                            own_config.set_key_value(key, parsed.option(key)->clone());
                            changed = true;
                        }
                        if (own_config.has(key)) {
                            applied_keys.push_back(key);
                        } else {
                            invalid_keys.push_back(key);
                            rejected_values.push_back({{"key", key},
                                                       {"reason", "the override was not stored"},
                                                       {"expected", config_value_expected_shape(print_config_def.get(key)->type)}});
                        }
                    }

                    if (changed) {
                        // The object list's settings row too, as the settings tab brings it up to date
                        // (TabPrintModel::notify_changed).
                        wxGetApp().obj_list()->object_config_options_changed({obj, volume});
                        wxGetApp().obj_list()->changed_object(object_id);
                        mark_object_plates_unsliced(plater->get_partplate_list(), object_id);
                        any_changes = true;
                    }

                    obj_result["status"] = invalid_keys.empty() ? "success" : "partial";
                    obj_result["applied_count"] = applied_keys.size();
                    obj_result["applied_keys"] = applied_keys;
                    if (!invalid_keys.empty()) {
                        obj_result["invalid_keys"] = invalid_keys;
                    }
                    // Same split apply_config reports: a key that does not exist, versus a value
                    // this key would not take. invalid_keys stays the union.
                    obj_result["unknown_keys"] = unknown_keys;
                    obj_result["rejected_values"] = rejected_values;
                    nlohmann::json duplicate_keys = nlohmann::json::array();
                    for (const std::string& key : duplicate_order)
                        duplicate_keys.push_back({{"key", key}, {"occurrences", occurrences[key]}});
                    obj_result["duplicate_keys"] = duplicate_keys;
                    results.push_back(obj_result);
                }

                if (any_changes) {
                    plater->update();
                }

                // Return single result for single config, array for batch
                if (config_list.size() == 1) {
                    return results[0];
                }

                return nlohmann::json{
                    {"status", "success"},
                    {"objects_processed", results.size()},
                    {"results", results}
                };
            });
        }
    });

    // reset_object_config - Remove per-object overrides
    register_tool({
        "reset_object_config",
        ToolCategory::PerObject,
        "Remove an object's or part's overrides",
        "Remove per-object setting overrides, or with volume_id those of one part or modifier.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"keys", {
                    {"type", "array"},
                    {"description", "Keys to reset. If omitted, resets every override but the object's filament "
                                    "(extruder), which stays, as the GUI's reset leaves it. An empty list is refused. "
                                    "reset_count says how many were cleared; a reset that clears nothing changes "
                                    "nothing."},
                    {"items", {{"type", "string"}}}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Reset this volume's overrides (as get_object_info lists them) instead of the object's; "
                                    "its filament (extruder) stays, as the part's reset in the app leaves it"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            // No keys means every override; an empty or unreadable list used to mean that too.
            std::vector<std::string> keys;
            if (params.contains("keys") && !params["keys"].is_null()) {
                const nlohmann::json& given = params["keys"];
                if (!given.is_array())
                    return error_response("keys must be an array of setting names; omit it to reset every override but "
                                          "the filament");
                if (given.empty())
                    return error_response("keys is empty: omit keys to reset every override but the filament");
                for (const nlohmann::json& key : given) {
                    if (!key.is_string())
                        return error_response("keys must be an array of setting names; got " + key.dump());
                    keys.push_back(key.get<std::string>());
                }
            }
            std::string              volume_error;
            const std::optional<int> volume_id = OrcaMCP::read_volume_id(params, volume_error);
            if (!volume_error.empty())
                return error_response(volume_error);
            return run_on_main_thread([object_id, keys, volume_id]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];
                if (volume_id)
                    if (const auto error = OrcaMCP::volume_id_error(object_id, *obj, *volume_id))
                        return error_response(*error);
                ModelVolume* volume     = volume_id ? obj->volumes[size_t(*volume_id)] : nullptr;
                ModelConfig& own_config = volume ? static_cast<ModelConfig&>(volume->config) : static_cast<ModelConfig&>(obj->config);
                // With no keys named, every override but the filament (extruder), which the GUI's reset
                // keeps too; with keys, those of them the object (or the volume) overrides.
                std::vector<std::string> reset_keys;
                if (keys.empty())
                    reset_keys = object_overrides_to_reset(own_config.get().keys());
                else
                    for (const std::string& key : keys)
                        if (own_config.has(key) && std::find(reset_keys.begin(), reset_keys.end(), key) == reset_keys.end())
                            reset_keys.push_back(key);
                const int reset_count = int(reset_keys.size());

                if (reset_count > 0) {
                    // The snapshot the object list's reset takes (TabPrintModel::reset_model_config), so
                    // undo puts the settings back; none for a reset that clears nothing.
                    plater->take_snapshot(std::string("Reset Options"));
                    for (const auto& key : reset_keys)
                        own_config.erase(key);

                    // Notify UI of changes: the object list's settings row too (TabPrintModel::notify_changed).
                    wxGetApp().obj_list()->object_config_options_changed({obj, volume});
                    wxGetApp().obj_list()->changed_object(object_id);
                    mark_object_plates_unsliced(plater->get_partplate_list(), object_id);
                    plater->update();
                }

                nlohmann::json answer = {
                    {"status", "success"},
                    {"object_id", object_id},
                    {"reset_count", reset_count}
                };
                if (volume_id)
                    answer["volume_id"] = *volume_id;
                return answer;
            });
        }
    });

    // get_valid_config_keys - Get valid configuration keys for settings
    register_tool({
        "get_valid_config_keys",
        ToolCategory::Config,
        "Discover setting keys by category",
        "List the setting keys by category, with their descriptions on request: how to find the key for a "
        "setting (support_type, sparse_infill_density, wall_loops, ...).",
        {
            {"type", "object"},
            {"properties", {
                {"category", {
                    {"type", "string"},
                    {"enum", k_config_key_categories},
                    {"description", "per_object (default), print, filament, printer, toolchanger, project, or all"}
                }},
                {"include_descriptions", {
                    {"type", "boolean"},
                    {"description", "Include key descriptions"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string category = params.value("category", "per_object");
            // Anything else used to list no keys, with success.
            if (const auto refusal = not_one_of("category", k_config_key_categories, category))
                return error_response(*refusal);
            bool include_descriptions = params.value("include_descriptions", false);

            return run_on_main_thread([category, include_descriptions]() {
                nlohmann::json result;
                result["category"] = category;

                // Get the config definition
                const ConfigDef& def = print_config_def;

                // per_object_keys / toolchanger_keys / project_keys live in OrcaMCPConfigKeys.hpp:
                // shared lists, each name a key print_config_def defines
                // (tests/slic3rutils/test_mcp_config_keys.cpp).

                nlohmann::json keys_array = nlohmann::json::array();

                for (const auto& [key, opt_def] : def.options) {
                    bool include_key = false;

                    if (category == "all") {
                        include_key = true;
                    } else if (category == "per_object") {
                        include_key = per_object_keys.count(key) > 0;
                    } else if (category == "print") {
                        // PrintConfig keys - slicer settings
                        include_key = opt_def.mode == comSimple || opt_def.mode == comAdvanced || opt_def.mode == comDevelop;
                    } else if (category == "filament") {
                        include_key = key.find("filament") != std::string::npos ||
                                     key.find("temperature") != std::string::npos ||
                                     key.find("fan") != std::string::npos ||
                                     key.find("cooling") != std::string::npos;
                    } else if (category == "printer") {
                        include_key = key.find("machine") != std::string::npos ||
                                     key.find("retract") != std::string::npos ||
                                     key.find("gcode") != std::string::npos ||
                                     key.find("nozzle") != std::string::npos;
                    } else if (category == "toolchanger") {
                        include_key = toolchanger_keys.count(key) > 0;
                    } else if (category == "project") {
                        include_key = project_keys.count(key) > 0;
                    }

                    if (include_key) {
                        nlohmann::json key_info;
                        key_info["key"] = key;

                        // Convert type to string
                        std::string type_str;
                        switch (opt_def.type) {
                            case coFloat: type_str = "float"; break;
                            case coFloats: type_str = "floats"; break;
                            case coInt: type_str = "int"; break;
                            case coInts: type_str = "ints"; break;
                            case coString: type_str = "string"; break;
                            case coStrings: type_str = "strings"; break;
                            case coPercent: type_str = "percent"; break;
                            case coPercents: type_str = "percents"; break;
                            case coBool: type_str = "bool"; break;
                            case coBools: type_str = "bools"; break;
                            case coEnum: type_str = "enum"; break;
                            case coFloatOrPercent: type_str = "float_or_percent"; break;
                            case coFloatsOrPercents: type_str = "floats_or_percents"; break;
                            case coPoint: type_str = "point"; break;
                            case coPoints: type_str = "points"; break;
                            default: type_str = "unknown"; break;
                        }
                        key_info["type"] = type_str;

                        if (include_descriptions && !opt_def.tooltip.empty()) {
                            key_info["description"] = opt_def.tooltip;
                        }

                        // Add enum values if applicable
                        if (opt_def.type == coEnum && opt_def.enum_keys_map) {
                            nlohmann::json enum_values = nlohmann::json::array();
                            for (const auto& ev : opt_def.enum_values) {
                                enum_values.push_back(ev);
                            }
                            if (!enum_values.empty()) {
                                key_info["enum_values"] = enum_values;
                            }
                        }

                        keys_array.push_back(key_info);
                    }
                }

                result["keys"] = keys_array;
                result["count"] = keys_array.size();

                return result;
            });
        }
    });

    // get_object_layer_ranges - Get layer-range-specific configs
    register_tool({
        "get_object_layer_ranges",
        ToolCategory::LayerRanges,
        "An object's per-height-range settings",
        "Get layer-range settings for an object. Range Z is measured from the object's own base, "
        "not from the bed, so it equals plate Z only while the object sits on the bed.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            return run_on_main_thread([object_id]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];
                nlohmann::json ranges_array = nlohmann::json::array();

                for (const auto& [range, config] : obj->layer_config_ranges) {
                    nlohmann::json config_json = nlohmann::json::object();
                    const DynamicPrintConfig& cfg = config.get();
                    for (const std::string& key : cfg.keys()) {
                        config_json[key] = cfg.opt_serialize(key);
                    }

                    ranges_array.push_back({
                        {"z_min", range.first},
                        {"z_max", range.second},
                        {"config", config_json}
                    });
                }

                return nlohmann::json{
                    {"object_id", object_id},
                    {"object_name", obj->name},
                    {"layer_ranges", ranges_array}
                };
            });
        }
    });

    // set_object_layer_range - Set layer-range-specific settings
    register_tool({
        "set_object_layer_range",
        ToolCategory::LayerRanges,
        "Settings for a Z range of an object",
        "Set settings for a Z height range. z_min/z_max are measured from the object's own base, "
        "not from the bed, so they equal plate Z only while the object sits on the bed -- moving the "
        "object up does not move its ranges. A range always has a layer_height and an extruder, as the "
        "GUI's object list gives it: the object's own (its layer_height, else the process preset's, "
        "within what the nozzle of the extruder printing the range prints; extruder 0, the object's) "
        "unless settings give one. The range as stored must print on that nozzle: a layer_height outside "
        "the printer's min_layer_height..max_layer_height for the extruder that prints the range (its own, "
        "else the object's) is rejected, and so is an extruder whose nozzle cannot print the range's height "
        "(rejected_values). A call that applies nothing, or gives no settings, is an error and leaves the "
        "ranges as they were. A range with range_spiral_mode on (and spiral_mode off) is printed as a spiral vase "
        "band: it gets one wall, no top or bottom shells, no infill and no alternate extra wall, as the range's "
        "settings page sets them (spiral_settings_applied lists what was set). range_spiral_* settings are taken "
        "by a range only, never by set_object_config.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"z_min", {
                    {"type", "number"},
                    {"description", "Min Z height (mm) above the object's own base"}
                }},
                {"z_max", {
                    {"type", "number"},
                    {"description", "Max Z height (mm) above the object's own base"}
                }},
                {"settings", {
                    {"type", "array"},
                    {"description", "Settings array"},
                    {"items", {
                        {"type", "object"},
                        {"properties", {
                            {"key", {{"type", "string"}, {"description", "Key name"}}},
                            // No "type" constraint, for the same reason as set_object_config: a
                            // list-typed key takes a JSON array.
                            {"value", {{"description", "Value, or an array of values for a list-typed key"}}}
                        }},
                        {"required", {"key", "value"}},
                        {"additionalProperties", false}
                    }}
                }}
            }},
            {"required", {"object_id", "z_min", "z_max", "settings"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = -1;
            if (!parse_integer_param(params.value("object_id", nlohmann::json()), object_id))
                return error_response("object_id must be an integer");
            // Through parse_double_param, not get<double>(): the bridge delivered "1.4" as a string
            // on 2026-09-22 and the bare conversion threw past the handler as an "Internal error".
            double z_min = 0.0, z_max = 0.0;
            if (!parse_double_param(params.value("z_min", nlohmann::json()), z_min) ||
                !parse_double_param(params.value("z_max", nlohmann::json()), z_max))
                return nlohmann::json{{"status", "error"},
                                      {"message", "z_min and z_max must be finite numbers, in millimetres above the object's base"}};
            nlohmann::json settings;
            std::string    settings_error;
            if (!parse_settings_param(params.value("settings", nlohmann::json()), settings, settings_error))
                return error_response(settings_error);
            return run_on_main_thread([object_id, z_min, z_max, settings]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];
                t_layer_height_range range = {z_min, z_max};
                // Read apart first, so a call that applies nothing leaves the object's ranges as they
                // were: it used to leave an empty range behind, which the next slice crashed on.
                DynamicPrintConfig written;

                ConfigSubstitutionContext context(ForwardCompatibilitySubstitutionRule::Enable);
                std::vector<std::string> applied_keys;
                std::vector<std::string> invalid_keys;
                std::vector<std::string> unknown_keys;
                nlohmann::json           rejected_values = nlohmann::json::array();

                for (const auto& item : settings) {
                    const std::string key = item["key"];
                    // Same three checks apply_config and set_object_config make, and for the same
                    // reason: without the print_config_def lookup an unknown key was
                    // indistinguishable from a bad value, without config_value_to_string a
                    // coFloats key silently stored zeros (Config.hpp:935 returns true regardless),
                    // and without the try/catch a throw escaped to the dispatcher and abandoned
                    // the whole call. applied_count reported settings.size() through all three.
                    const ConfigOptionDef* def = print_config_def.get(key);
                    if (def == nullptr) {
                        invalid_keys.push_back(key);
                        unknown_keys.push_back(key);
                        continue;
                    }
                    const ConfigValueText shaped = config_value_to_string(item["value"], def->type);
                    if (!shaped.ok) {
                        invalid_keys.push_back(key);
                        rejected_values.push_back({{"key", key},
                                                   {"reason", shaped.reason},
                                                   {"expected", config_value_expected_shape(def->type)}});
                        continue;
                    }
                    try {
                        written.set_deserialize(key, shaped.text, context);
                        applied_keys.push_back(key);
                    } catch (const std::exception& e) {
                        invalid_keys.push_back(key);
                        rejected_values.push_back({{"key", key},
                                                   {"reason", std::string("could not be read as a value: ") + e.what()},
                                                   {"expected", config_value_expected_shape(def->type)}});
                    }
                }
                // A filament slot the project does not have, or a mixed one for support (as set_object_config).
                for (const auto& [key, reason] : refused_filament_numbers(filament_slots_state(), written)) {
                    written.erase(key);
                    applied_keys.erase(std::remove(applied_keys.begin(), applied_keys.end(), key), applied_keys.end());
                    invalid_keys.push_back(key);
                    rejected_values.push_back({{"key", key}, {"reason", reason}, {"expected", filament_number_expected()}});
                }

                // The range as it would be stored: what it has, this call's settings, and what it still
                // lacks -- every range has a layer height and an extruder, as the object list gives a new
                // range them, the object's own height within the nozzle of the extruder that prints the
                // range (complete_layer_range): the slicer reads a range's layer height unconditionally.
                const DynamicPrintConfig active   = wxGetApp().preset_bundle->full_config();
                const auto               existing = obj->layer_config_ranges.find(range);
                const auto range_as_stored = [&]() {
                    ModelConfig updated;
                    if (existing != obj->layer_config_ranges.end())
                        updated.assign_config(existing->second.get());
                    updated.apply(written);
                    Slic3r::complete_layer_range(updated, *obj, active);
                    return updated;
                };
                ModelConfig updated = range_as_stored();

                // A spiral vase range gets the wall, shell and infill values it needs, as the range's settings
                // page sets them (ConfigManipulation::update_print_fff_config): one wall, no shells, no infill,
                // no alternate extra wall. Read on the settings that print the range: the print's, the
                // object's, the range's.
                nlohmann::json spiral_applied = nlohmann::json::array();
                if (!applied_keys.empty()) {
                    DynamicPrintConfig effective = active;
                    effective.apply(obj->config.get(), true);
                    effective.apply(updated.get(), true);
                    for (const auto& [key, value] : range_spiral_settings(effective)) {
                        written.set_deserialize(key, value, context);
                        spiral_applied.push_back({{"key", key}, {"value", value}});
                    }
                    if (!spiral_applied.empty())
                        updated = range_as_stored();
                }

                // A height the nozzle cannot print is refused, as the object list's range editor refuses
                // it (ObjectList::edit_layer_range), against the extruder that prints the range: its own,
                // else the object's. The key refused is the one that caused it -- the height this call set,
                // else the extruder it moved the range to (OrcaMCP::layer_range_rejection).
                const int object_extruder = obj->config.has("extruder") ? obj->config.extruder() : 0;
                while (const auto rejection = layer_range_rejection(
                           updated.opt_float("layer_height"),
                           layer_height_limits(active, layer_range_filament(updated.opt_int("extruder"), object_extruder)),
                           written.has("layer_height"), written.has("extruder"))) {
                    written.erase(rejection->key);
                    applied_keys.erase(std::remove(applied_keys.begin(), applied_keys.end(), rejection->key), applied_keys.end());
                    invalid_keys.push_back(rejection->key);
                    rejected_values.push_back({{"key", rejection->key},
                                               {"reason", rejection->reason},
                                               {"expected", rejection->key == "layer_height"
                                                                ? "a number of mm within the printer's min_layer_height and max_layer_height"
                                                                : "an extruder whose nozzle prints the range's layer height"}});
                    updated = range_as_stored();
                }

                // Only a range that really changes is written, after the snapshot undo takes it back with:
                // a snapshot for a no-op would discard the redo stack.
                if (!applied_keys.empty() &&
                    (existing == obj->layer_config_ranges.end() || existing->second.get() != updated.get())) {
                    plater->take_snapshot("Change height range settings");
                    obj->layer_config_ranges[range].assign_config(updated.get());

                    // Notify UI of changes
                    wxGetApp().obj_list()->changed_object(object_id);
                    mark_object_plates_unsliced(plater->get_partplate_list(), object_id);
                    plater->update();
                }

                // "error" when nothing at all was written -- a range with no settings on it is not the
                // success the old unconditional applied_count claimed it was, nor is a call with none.
                const LayerRangeWriteStatus written_status = layer_range_write_status(settings.size(), applied_keys.size());
                nlohmann::json response = {
                    {"status", written_status.status},
                    {"object_id", object_id},
                    {"range", {z_min, z_max}},
                    {"applied_count", applied_keys.size()},
                    {"applied_keys", applied_keys},
                    // invalid_keys is the union, as in apply_config; the two below say which
                    // problem it was.
                    {"invalid_keys", invalid_keys},
                    {"unknown_keys", unknown_keys},
                    {"rejected_values", rejected_values}
                };
                if (!written_status.message.empty())
                    response["message"] = written_status.message;
                if (!spiral_applied.empty() && !applied_keys.empty())
                    response["spiral_settings_applied"] = spiral_applied;
                return response;
            });
        }
    });

    // delete_object_layer_range - Remove layer-range config
    register_tool({
        "delete_object_layer_range",
        ToolCategory::LayerRanges,
        "Remove an object's layer ranges",
        "Remove an object's layer ranges: pass z_min and z_max to remove that one range, or neither to "
        "remove every range of the object; one without the other is refused. Range Z is measured from "
        "the object's own base, not from the bed.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"z_min", {
                    {"type", "number"},
                    {"description", "Min Z height (mm) above the object's own base, with z_max. Omit both to delete every range."}
                }},
                {"z_max", {
                    {"type", "number"},
                    {"description", "Max Z height (mm) above the object's own base, with z_min. Omit both to delete every range."}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            // One bound alone used to fall through to "no range given" and delete every range.
            if (params.contains("z_min") != params.contains("z_max"))
                return error_response(std::string(params.contains("z_min") ? "z_max" : "z_min") +
                                      " is missing: pass both z_min and z_max to delete that range, or neither to "
                                      "delete every range of the object");
            bool has_range = params.contains("z_min") && params.contains("z_max");
            double z_min = 0.0, z_max = 0.0;
            if (has_range && (!parse_double_param(params["z_min"], z_min) || !parse_double_param(params["z_max"], z_max)))
                return nlohmann::json{{"status", "error"},
                                      {"message", "z_min and z_max must be finite numbers, in millimetres above the object's base"}};
            return run_on_main_thread([object_id, has_range, z_min, z_max]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];
                const t_layer_height_range range = {z_min, z_max};
                const int deleted_count = has_range ? int(obj->layer_config_ranges.count(range)) : int(obj->layer_config_ranges.size());

                if (deleted_count > 0) {
                    // The object list's snapshot, so undo puts them back; none when nothing is deleted.
                    plater->take_snapshot(_u8L("Remove height range"));
                    if (has_range)
                        obj->layer_config_ranges.erase(range);
                    else
                        obj->layer_config_ranges.clear();

                    // Notify UI of changes
                    wxGetApp().obj_list()->changed_object(object_id);
                    mark_object_plates_unsliced(plater->get_partplate_list(), object_id);
                    plater->update();
                }

                return nlohmann::json{
                    {"status", "success"},
                    {"object_id", object_id},
                    {"deleted_count", deleted_count}
                };
            });
        }
    });

    // ==================== VARIABLE LAYER HEIGHT ====================

    // apply_adaptive_layer_height - Apply VLH to objects (supports batch)
    register_tool({
        "apply_adaptive_layer_height",
        ToolCategory::Adaptive,
        "Variable layer height from geometry",
        "Apply Variable Layer Height based on geometry.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"object_ids", {
                    {"type", "array"},
                    {"items", {{"type", "integer"}}},
                    {"description", "Object indices for batch"}
                }},
                {"quality", {
                    {"type", "number"},
                    {"description", "0.0 (fastest: thickest layers, fewest) to 1.0 (finest: thinnest layers, most). Default: 0.5. Sent to Orca as quality_factor = 1 - quality, the GUI's Quality / Speed slider value (0 finest); the answer gives both."}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // Build list of object IDs to process
            std::vector<int> object_ids;
            if (params.contains("object_ids") && params["object_ids"].is_array()) {
                for (const auto& id : params["object_ids"]) {
                    object_ids.push_back(id.get<int>());
                }
            } else if (params.contains("object_id")) {
                object_ids.push_back(params["object_id"].get<int>());
            } else {
                return nlohmann::json{
                    {"status", "error"},
                    {"message", "Either object_id or object_ids is required"}
                };
            }

            float quality = params.value("quality", 0.5f);
            bool include_preview = params.value("include_preview", false);

            return run_on_main_thread([object_ids, quality, include_preview]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                // 1 is the finest here; Orca's quality_factor runs the other way.
                const float clamped_quality = std::clamp(quality, 0.0f, 1.0f);
                const float quality_factor  = adaptive_quality_factor(quality);

                // Get slicing config once (shared across all objects)
                DynamicPrintConfig full_config;
                full_config.apply(wxGetApp().preset_bundle->prints.get_edited_preset().config);
                full_config.apply(wxGetApp().preset_bundle->filaments.get_edited_preset().config);
                full_config.apply(wxGetApp().preset_bundle->printers.get_edited_preset().config);

                nlohmann::json results = nlohmann::json::array();
                // One undo step for the call, under the snapshot the GUI's own "Adaptive" button takes
                // (GLCanvas3D), and none when no profile changes.
                SnapshotOnce snapshot([plater] { plater->take_snapshot("Variable layer height - Adaptive"); });

                for (int object_id : object_ids) {
                    nlohmann::json obj_result;
                    obj_result["object_id"] = object_id;

                    if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                        obj_result["status"] = "error";
                        obj_result["message"] = "Invalid object_id";
                        results.push_back(obj_result);
                        continue;
                    }

                    ModelObject* obj = model.objects[object_id];

                    float object_max_z = static_cast<float>(obj->max_z());
                    Vec3d shrinkage(1.0, 1.0, 1.0);

                    SlicingParameters slicing_params = PrintObject::slicing_parameters(
                        full_config, *obj, object_max_z, shrinkage);

                    // Generate adaptive layer height profile
                    std::vector<double> profile = layer_height_profile_adaptive(slicing_params, *obj, quality_factor);

                    // Set the profile on the model object, after the call's snapshot, when it changes.
                    if (obj->layer_height_profile.get() != profile) {
                        snapshot.before_change();
                        obj->layer_height_profile.set(profile);

                        // Notify UI of changes
                        wxGetApp().obj_list()->update_info_items(object_id);
                        mark_object_plates_unsliced(plater->get_partplate_list(), object_id);
                    }

                    // Calculate profile statistics
                    double min_layer_height = slicing_params.max_layer_height;
                    double max_layer_height = slicing_params.min_layer_height;

                    for (size_t i = 1; i < profile.size(); i += 2) {
                        double h = profile[i];
                        if (h > 0) {
                            min_layer_height = std::min(min_layer_height, h);
                            max_layer_height = std::max(max_layer_height, h);
                        }
                    }

                    // The layers the slicer will cut this profile into (count_profile_layers). Dividing
                    // the height by the mean of the thinnest and thickest layer, as this did, is not the
                    // mean layer height of a profile that is mostly one or the other.
                    const DynamicPrintConfig& object_config = obj->config.get();
                    const bool precise_z = object_config.has("precise_z_height")
                                               ? object_config.opt_bool("precise_z_height")
                                               : full_config.has("precise_z_height") && full_config.opt_bool("precise_z_height");
                    const std::optional<size_t> layer_count = count_profile_layers(slicing_params, profile, precise_z);

                    obj_result["status"] = "success";
                    obj_result["object_name"] = obj->name;
                    obj_result["vlh_enabled"] = true;
                    obj_result["min_layer_height"] = min_layer_height;
                    obj_result["max_layer_height"] = max_layer_height;
                    obj_result["estimated_layer_count"] = layer_count.value_or(0);
                    if (!layer_count)
                        obj_result["estimated_layer_count_note"] =
                            "The adaptive profile has fewer than two points, so it has no layers to count.";
                    obj_result["profile_points"] = profile.size() / 2;
                    results.push_back(obj_result);
                }

                // Schedule background process once (after all objects processed)
                GLCanvas3D* canvas = plater->get_view3D_canvas3D();
                if (canvas) {
                    canvas->post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));
                }
                plater->update();

                // Return single result for single object, array for batch
                nlohmann::json result;
                if (object_ids.size() == 1) {
                    result = results[0];
                    result["quality"]        = clamped_quality;
                    result["quality_factor"] = quality_factor;
                } else {
                    result = nlohmann::json{
                        {"status", "success"},
                        {"quality", clamped_quality},
                        {"quality_factor", quality_factor},
                        {"objects_processed", results.size()},
                        {"results", results}
                    };
                }

                // Add preview if requested
                if (include_preview) {
                    add_turntable_preview_if_requested(result, true);
                    result["preview_hint"] = "Check the preview image to visually verify the VLH changes on the plate.";
                }

                return result;
            });
        }
    });

    // clear_adaptive_layer_height - Remove VLH from objects (supports batch)
    register_tool({
        "clear_adaptive_layer_height",
        ToolCategory::Adaptive,
        "Back to a fixed layer height",
        "Remove Variable Layer Height, revert to fixed.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"object_ids", {
                    {"type", "array"},
                    {"items", {{"type", "integer"}}},
                    {"description", "Object indices for batch"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Include a preview image path to visually verify the result"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // Build list of object IDs to process
            std::vector<int> object_ids;
            if (params.contains("object_ids") && params["object_ids"].is_array()) {
                for (const auto& id : params["object_ids"]) {
                    object_ids.push_back(id.get<int>());
                }
            } else if (params.contains("object_id")) {
                object_ids.push_back(params["object_id"].get<int>());
            } else {
                return nlohmann::json{
                    {"status", "error"},
                    {"message", "Either object_id or object_ids is required"}
                };
            }

            bool include_preview = params.value("include_preview", false);

            return run_on_main_thread([object_ids, include_preview]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                nlohmann::json results = nlohmann::json::array();
                // One undo step for the call, under the GUI's own "Reset" snapshot, and none when no
                // object had a profile to clear.
                SnapshotOnce snapshot([plater] { plater->take_snapshot("Variable layer height - Reset"); });

                for (int object_id : object_ids) {
                    nlohmann::json obj_result;
                    obj_result["object_id"] = object_id;

                    if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                        obj_result["status"] = "error";
                        obj_result["message"] = "Invalid object_id";
                        results.push_back(obj_result);
                        continue;
                    }

                    ModelObject* obj = model.objects[object_id];

                    bool had_vlh = !obj->layer_height_profile.get().empty();
                    if (had_vlh) {
                        snapshot.before_change();
                        obj->layer_height_profile.clear();
                        wxGetApp().obj_list()->update_info_items(object_id);
                        mark_object_plates_unsliced(plater->get_partplate_list(), object_id);
                    }

                    obj_result["status"] = "success";
                    obj_result["object_name"] = obj->name;
                    obj_result["vlh_enabled"] = false;
                    obj_result["previous_vlh_active"] = had_vlh;
                    results.push_back(obj_result);
                }

                // Schedule background process once
                GLCanvas3D* canvas = plater->get_view3D_canvas3D();
                if (canvas) {
                    canvas->post_event(SimpleEvent(EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS));
                }
                plater->update();

                // Return single result for single object, array for batch
                nlohmann::json result;
                if (object_ids.size() == 1) {
                    result = results[0];
                } else {
                    result = nlohmann::json{
                        {"status", "success"},
                        {"objects_processed", results.size()},
                        {"results", results}
                    };
                }

                // Add preview if requested
                if (include_preview) {
                    add_turntable_preview_if_requested(result, true);
                    result["preview_hint"] = "Check the preview image to verify VLH has been cleared from the object(s).";
                }

                return result;
            });
        }
    });

    // ==================== SLICING & EXPORT ====================

    // slice_all - Start slicing
    register_tool({
        "slice_all",
        ToolCategory::Slicing,
        "Slice every plate, or the selected one",
        "Slice every plate in the project, the way the GUI's Slice All button does: one plate at a "
        "time until all are sliced. Pass all_plates=false to slice only the plate that is currently "
        "selected. status says what happened: slicing_started, or not_started with a reason and a "
        "message: busy_slicing (the pipeline is busy -- get_slicing_status's busy: a slice or Slice All "
        "run, an export, an upload, or the last slice still stopping; nothing is started -- call "
        "wait_for_slice, then slice_all again), already_sliced (nothing to do), busy_job (an arrange, an "
        "orient or a bed fill holds the app: poll get_slicing_status until ui_job is null, then slice_all again), "
        "invalid (the app refuses the plate as it stands -- its validation, an object "
        "partly off the plate, a filament check, missing plugins, a broken mixed filament, or a last "
        "slice that failed; message says which, in the app's words for a validation failure), "
        "nothing_to_slice (no printable object fully on the plates -- one partly off its plate or too tall "
        "for the printer does not count -- and no refusal the app gives words for), no_printer (the "
        "selected printer is the app's built-in default: none installed yet on a new data folder, or none "
        "selected; message and next_steps say how to install and select one) or unknown. Then call "
        "wait_for_slice, which returns once the run is over, with each plate's result; next_steps names "
        "the tool to call next. The plate selection walks from the first plate to the last while the "
        "run is in progress, and get_slicing_status puts back the plate that was selected here once "
        "it ends.",
        {
            {"type", "object"},
            {"properties", {
                {"all_plates", {
                    {"type", "boolean"},
                    {"description", "true (default)=slice every plate, false=only the selected plate"}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            bool all_plates = true;
            if (params.contains("all_plates") && !parse_boolean_param(params["all_plates"], all_plates)) {
                return nlohmann::json{
                    {"status", "error"},
                    {"message", "all_plates must be a boolean"}
                };
            }
            return run_on_main_thread([all_plates]() {
                Plater*        plater       = wxGetApp().plater();
                PartPlateList& plate_list   = plater->get_partplate_list();
                const int      plate_count  = plate_list.get_plate_count();
                const int      plate_at_call = plate_list.get_curr_plate_index();

                // Suppress any dialogs during slicing initiation
                McpDialogSuppressionGuard suppression_guard;
                const bool slice_every_plate = all_plates && plate_count > 1;
                nlohmann::json result = {
                    {"scope", slice_every_plate ? "all_plates" : "current_plate"},
                    {"plates_to_slice", slice_every_plate ? plate_count : 1},
                    {"selected_plate_at_call", plate_at_call}
                };
                const auto answer = [&result, &plate_list](const OrcaMCP::SliceStartReport& report, nlohmann::json active_warnings) {
                    result["status"] = OrcaMCP::slice_start_status_name(report.status);
                    if (!report.reason.empty()) {
                        result["reason"]  = report.reason;
                        result["message"] = report.message;
                    }
                    result["active_warnings"] = std::move(active_warnings);
                    add_next_steps(result, slice_start_next_steps(report, plate_with_result(plate_list)));
                };

                // While the pipeline is busy -- slicing, exporting, uploading, or still taking in the last
                // slice -- nothing is started: a slice started now would be stopped by the previous one's
                // completion. This also covers all_plates=false during a Slice All run, which would end
                // that run half done.
                if (const auto refusal = OrcaMCP::refuse_while_busy(OrcaMCP::pipeline_state(*plater, plate_count))) {
                    answer(*refusal, get_active_warnings_json(plater));
                    return result;
                }
                // The built-in default printer's own validation would refuse the slice in words that point at
                // the wrong fix: say what is missing, and how to install and select a printer.
                const OrcaMCP::PrinterSetup setup = OrcaMCP::printer_setup();
                if (const auto refusal = OrcaMCP::refuse_without_printer(setup)) {
                    answer(*refusal, get_active_warnings_json(plater));
                    add_next_steps(result, printer_setup_next_steps(setup));
                    return result;
                }
                // A settings change made just before this call has not reached the slicer yet; until it
                // does, the slice is refused on the failure the change may have fixed.
                apply_pending_settings(*plater, suppression_guard);

                // Plater::reslice() slices the *current* plate and nothing else, which is what
                // this tool used to do under the name slice_all: with four plates and plate 4
                // selected it left plates 1-3 with no slice result and reported success. So the
                // slice is dispatched the way the buttons start one (dispatch_slice).
                if (slice_every_plate)
                    plate_list.get_plate(plate_at_call)->get_print(nullptr, nullptr, &s_slice_all_restore_print_index);
                else
                    s_slice_all_restore_print_index = -1;
                record_slice_run(plate_list, slice_every_plate, plate_at_call);
                dispatch_slice(*plater, slice_every_plate);
                const OrcaMCP::SliceStartReport report = OrcaMCP::judge_slice_start(slice_start_signals(*plater, plate_list));
                answer(report, get_active_warnings_json(plater));
                if (slice_every_plate && report.status == OrcaMCP::SliceStart::started) {
                    result["note"] = "Slicing all " + std::to_string(plate_count) +
                                     " plates. The plate selection walks to the last plate while it "
                                     "runs; get_slicing_status restores plate " +
                                     std::to_string(plate_at_call) + " when the run ends.";
                }
                return suppression_guard.report(result);
            });
        }
    });

    // cancel_slice - the Cancel on the app's slicing notification (Plater::cancel_slicing)
    register_tool({
        "cancel_slice",
        ToolCategory::Slicing,
        "Cancel the running slice or Slice All",
        "Cancel the slice in progress, as the Cancel on the app's slicing notification does: a Slice All run "
        "ends there too (between two plates as well), and the plates it sliced before keep their results. "
        "cancelled says whether anything was: false when nothing was slicing, or the last slice had already "
        "ended. An export or an upload in progress is not a slice and is refused. The answer comes once the "
        "app has taken in the cancel, with slice_run as get_slicing_status gives it (outcome cancelled, "
        "cancelled_at_plate, and which plates have no result) and restored_selected_plate when a Slice All "
        "run's plate selection was put back; wait_for_slice also ends on outcome cancelled. No undo step.",
        {
            {"type", "object"},
            {"properties", nlohmann::json::object()}
        },
        [](const nlohmann::json&) -> nlohmann::json {
            nlohmann::json cancelled = run_on_main_thread([]() -> nlohmann::json {
                Plater*                     plater = wxGetApp().plater();
                McpDialogSuppressionGuard   suppression_guard;
                const OrcaMCP::PipelineState state = OrcaMCP::pipeline_state(*plater, plater->get_partplate_list().get_plate_count());
                switch (OrcaMCP::slice_cancel_action(state)) {
                case OrcaMCP::SliceCancelAction::refuse: return error_response(OrcaMCP::slice_cancel_refusal(state));
                case OrcaMCP::SliceCancelAction::nothing:
                    return {{"status", "success"}, {"cancelled", false}, {"message", OrcaMCP::nothing_to_cancel_text(state)}};
                case OrcaMCP::SliceCancelAction::cancel:
                case OrcaMCP::SliceCancelAction::end_run: break;
                }
                const bool slicing_all = state.slice_all_plate >= 0;
                if (!plater->cancel_slicing(/*by_tool=*/true))
                    return {{"status", "success"}, {"cancelled", false}, {"message", OrcaMCP::nothing_to_cancel_text(state)}};
                const OrcaMCP::SliceCancelled* record = plater->slice_cancelled();
                nlohmann::json answer = {{"status", "success"}, {"cancelled", record != nullptr}, {"run", slicing_all ? "slice_all" : "slice"}};
                if (record != nullptr)
                    answer["plate_index"] = record->plate_index;
                else
                    answer["message"] = "The slice finished before the cancel reached it, so it keeps its result.";
                return suppression_guard.report(answer);
            });
            if (cancelled.value("status", "") != "success" || !cancelled.value("cancelled", false))
                return cancelled;
            // A second turn of the main thread: the cancelled slice's completion, queued before this, has
            // been taken in by now, so the run's state is final.
            return run_on_main_thread([answer = std::move(cancelled)]() mutable -> nlohmann::json {
                Plater*        plater     = wxGetApp().plater();
                PartPlateList& plate_list = plater->get_partplate_list();
                const bool     is_running = plater->is_background_process_slicing();
                restore_plate_selected_at_slice_all(*plater, plate_list, is_running, answer);
                answer["slice_run"]       = slice_run_json(*plater, plate_list, judge_last_run(*plater, plate_list, is_running));
                answer["active_warnings"] = get_active_warnings_json(plater);
                add_next_steps(answer, cancel_slice_next_steps(is_running));
                return answer;
            });
        }
    });

    // export_gcode - Export G-code
    register_tool({
        "export_gcode",
        ToolCategory::Slicing,
        "Write sliced G-code, or a .gcode.3mf",
        "Export sliced G-code. An output_path ending in .gcode writes the selected plate's G-code, as the GUI's "
        "Export G-code does, in the background: the call waits for it and answers success with output_path and bytes "
        "once the file is written, or error with why (the app's words when the write failed). Past how long a call "
        "waits it answers export_started, finished false -- not a failure: the file is complete once wait_for_slice "
        "returns, which next_steps says. An output_path ending in .gcode.3mf writes the plate sliced file (the "
        "G-code inside a 3MF, which printers and the app open as a sliced project), as Export plate sliced "
        "file does, or with all_plates every sliced plate's, as Export all plate sliced file does: written at "
        "once, status success, with the plates it holds; the project keeps its name. The plates must be "
        "sliced (slice_all, then wait_for_slice). Refused, as the GUI's Export items are off, when the check a "
        "plate's slice ran on its G-code failed: get_slicing_status's plates[].gcode_check names what it "
        "found. error, with message, says why nothing was written.",
        {
            {"type", "object"},
            {"properties", {
                {"output_path", {
                    {"type", "string"},
                    {"description", "Where to write: a .gcode file, or a .gcode.3mf for the plate sliced file (required; file "
                                    "dialogs cannot be opened from MCP)."}
                }},
                {"all_plates", {
                    {"type", "boolean"},
                    {"description", "With a .gcode.3mf output_path: every plate with a printable object, each sliced, in one "
                                    "file (default false: the selected plate). A .gcode holds one plate. A Flashforge started "
                                    "over its network prints such a file's first plate only, without asking: send it plate "
                                    "by plate (send_to_printer) instead."}
                }}
            }},
            {"required", {"output_path"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string output_path = params.value("output_path", "");
            bool        all_plates  = false;
            if (params.contains("all_plates") && !parse_boolean_param(params["all_plates"], all_plates))
                return error_response("all_plates must be a boolean");
            if (const auto refusal = OrcaMCP::gcode_export_path_refusal(output_path, all_plates))
                return error_response(*refusal);
            const bool sliced_file = OrcaMCP::gcode_export_kind(output_path) == OrcaMCP::GcodeExportKind::sliced_file;
            auto       outcome     = std::make_shared<OrcaMCP::GcodeExportOutcome>();
            nlohmann::json started = run_on_main_thread([output_path, all_plates, sliced_file, outcome]() {
                Plater* plater = wxGetApp().plater();
                // Enable dialog suppression to capture any error messages
                McpDialogSuppressionGuard suppression_guard;
                // Before the settings are applied: the default printer's validation would raise a warning that
                // points at the wrong fix.
                const OrcaMCP::PrinterSetup setup = OrcaMCP::printer_setup();
                if (const auto no_printer = OrcaMCP::no_printer_message(setup)) {
                    nlohmann::json refused = error_response(*no_printer);
                    add_next_steps(refused, printer_setup_next_steps(setup));
                    return suppression_guard.report(refused);
                }
                // A settings change made just before this call has not reached the slicer yet: until it
                // does, the export is refused on the failure the change may have fixed.
                apply_pending_settings(*plater, suppression_guard);
                if (plater->is_background_process_slicing()) {
                    return suppression_guard.report({{"status", "error"}, {"message", "Slicing still in progress"}});
                }
                if (sliced_file)
                    return OrcaMCP::export_sliced_file(*plater, suppression_guard, output_path, all_plates);

                nlohmann::json result;
                // Silent export to specific path. Not started says why: no objects, another export
                // running, the plate's validation failure, or the app not scheduling it.
                const std::optional<std::string> not_started = plater->export_gcode_to_file(output_path, outcome);
                auto info_messages = suppression_guard.notices();

                if (!not_started) {
                    result["status"] = "export_started";
                    OrcaMCP::note_started_gcode_export(outcome, output_path);
                } else {
                    result["status"] = "error";
                    result["message"] = *not_started;
                }
                if (!info_messages.empty()) {
                    result["info_messages"] = info_messages;
                }
                // An export the app answered with an error dialog failed, with its words.
                return suppression_guard.fail_on_errors(result);
            });
            if (sliced_file || started.value("status", "") != "export_started")
                return started;
            return OrcaMCP::wait_for_gcode_export(*outcome, output_path, started);
        }
    });

    // export_3mf - Export project as 3MF
    register_tool({
        "export_3mf",
        ToolCategory::Scene,
        "Save the project as a 3MF (Save As)",
        "Save the project to a 3MF at output_path, like the GUI's Save As: the project is then named after "
        "that file and marked saved, so a later save_project without output_path overwrites it, and quitting "
        "finds nothing unsaved. save_project with output_path does the same. A save that fails leaves the name.",
        {
            {"type", "object"},
            {"properties", {
                {"output_path", {
                    {"type", "string"},
                    {"description", "Output path (required; file dialogs cannot be opened from MCP)."}
                }}
            }},
            {"required", {"output_path"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string output_path = params.value("output_path", "");
            return run_on_main_thread([output_path]() {
                Plater* plater = wxGetApp().plater();

                // Enable dialog suppression to capture any error messages
                McpDialogSuppressionGuard suppression_guard;

                if (output_path.empty()) {
                    // File dialogs are modal and would block the GUI thread for as long as the MCP call waits, so
                    // require an explicit path instead.
                    return nlohmann::json{{"status", "error"}, {"message", "output_path is required: file dialogs cannot be opened from MCP."}};
                }
                if (const auto refusal = project_path_refusal(output_path))
                    return nlohmann::json{{"status", "error"}, {"message", *refusal}};

                const ProjectSaved saved         = save_project_to(*plater, output_path);
                auto               info_messages = suppression_guard.messages();
                nlohmann::json     result;
                if (saved.saved) {
                    result["status"] = "success";
                    result["output_path"] = output_path;
                    // Naming the project is not a side effect a caller can be expected to guess:
                    // it retitles the window, adds the file to Recent Projects, and makes both
                    // save_project and a Cmd-S in the GUI overwrite this file from now on.
                    if (saved.renamed) {
                        result["project_renamed_to"] = output_path;
                        info_messages.push_back("The project is now named " + output_path +
                                                ": export_3mf is this API's Save, so save_project and the GUI's "
                                                "Save both write there from now on.");
                    }
                } else {
                    result["status"] = "error";
                    result["message"] = "Failed to export the project to " + output_path +
                                        ". Check that the folder exists and is writable.";
                }
                if (!info_messages.empty()) {
                    result["info_messages"] = info_messages;
                }
                return result;
            });
        }
    });

    // save_project - Save current project
    register_tool({
        "save_project",
        ToolCategory::Scene,
        "Save the project, in place or as a copy",
        "Save the current project. Without output_path it overwrites the file the project is named after "
        "(the last load_project, export_3mf or save_project path); pass output_path to name it, or to save "
        "under a new name.",
        {
            {"type", "object"},
            {"properties", {
                {"output_path", {
                    {"type", "string"},
                    {"description", "Path of the .3mf to save to. Required while the project has no "
                                    "file name; naming it any other way needs a file dialog, which "
                                    "MCP cannot open. Also acts as Save As."}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            const std::string output_path = params.value("output_path", std::string());
            return run_on_main_thread([output_path]() -> nlohmann::json {
                Plater* plater = wxGetApp().plater();

                // Suppress any dialogs during save
                McpDialogSuppressionGuard suppression_guard;

                const std::string current_name = into_u8(plater->get_project_filename(".3mf"));
                const std::string target = output_path.empty() ? current_name : output_path;
                if (target.empty()) {
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", "This project has no file name yet, and MCP cannot open the file "
                                    "dialog that would ask for one. Call save_project again with "
                                    "output_path set to the .3mf path to save to."}};
                }
                if (const auto refusal = project_path_refusal(target))
                    return nlohmann::json{{"status", "error"}, {"message", *refusal}};

                const ProjectSaved saved         = save_project_to(*plater, target);
                auto               info_messages = suppression_guard.messages();

                nlohmann::json response;
                if (saved.saved) {
                    response = {{"status", "success"}, {"filename", into_u8(plater->get_project_filename(".3mf"))}};
                    if (saved.renamed) {
                        response["project_renamed_to"] = target;
                        info_messages.push_back("The project is now named " + target +
                                                ": save_project and the GUI's Save both write there from now on.");
                    }
                } else {
                    response = {{"status", "error"},
                                {"message", std::string("Failed to save the project to ") + target +
                                            ". Check that the folder exists and is writable. The project's name is "
                                            "unchanged."}};
                }
                if (!info_messages.empty()) {
                    response["info_messages"] = info_messages;
                }
                return response;
            });
        }
    });

    // load_model - Import 3D model file
    register_tool({
        "load_model",
        ToolCategory::Models,
        "Add a model's geometry; keeps presets",
        "Add a model file's objects (STL, 3MF, OBJ, STEP, ...) to the scene, keeping the current presets: a "
        "3MF brings its geometry only, never its settings, and never renames the project. To open a 3MF as "
        "the project, with its settings, use load_project. next_steps names get_mesh_health for a "
        "loaded object with the mesh warning icon, and get_object_components for one with a part made "
        "of several shells (a loose part or stray fragment). loaded_objects carry get_scene_info's texture "
        "fields (texture_layers, needs_bake, model_uv): model_uv is true for an OBJ that brought its UVs. "
        "A STEP, AMF or CAD 3MF (a 3MF without project settings) import asks how to load it: import_options "
        "chooses for this call, and what it leaves out takes the user's saved choice.",
        {
            {"type", "object"},
            {"properties", {
                {"file_path", {
                    {"type", "string"},
                    {"description", "Path to model file"}
                }},
                {"import_options", {
                    {"type", "object"},
                    {"additionalProperties", false},
                    {"description", "Choices for a STEP, AMF or CAD 3MF import, in place of the user's saved ones (not "
                                    "saved); refused for any other file. A STEP's tessellation keeps the saved values."},
                    {"properties", {
                        {"keep_names", {{"type", "boolean"}, {"description", "Keep the names stored in the file"}}},
                        {"sort_names", {{"type", "boolean"}, {"description", "Sort parts by name (with keep_names)"}}},
                        {"load_as", {{"type", "string"}, {"enum", {"assembly", "single_object", "separate_objects"}},
                                     {"description", "STEP and AMF: assembly (parts of one object) or single_object; separate_objects is AMF only (refused for a STEP)"}}},
                        {"name_cleanup", {{"type", "string"}, {"enum", {"remove", "replace"}},
                                          {"description", "What to do with characters a name cannot hold: remove them, or replace each"}}},
                        {"replacement", {{"type", "string"}, {"description", "The text replacing each such character; needs name_cleanup: replace"}}}
                    }}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }},
                {"multipart", {
                    {"type", "string"},
                    {"enum", {"merge", "separate"}},
                    {"description", "When the file holds several objects at different heights, the slicer asks "
                                    "whether they are one object's parts. merge (default, as the GUI suggests) "
                                    "joins them into one object named after the file; separate keeps each as its "
                                    "own object. With import_options.load_as: separate_objects the default is "
                                    "separate, and merge is refused. No other file is affected."}
                }}
            }},
            {"required", {"file_path"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string file_path = params["file_path"];
            bool include_preview = params.value("include_preview", false);
            if (params.contains("multipart") && !params.at("multipart").is_string())
                return nlohmann::json{{"status", "error"}, {"message", "multipart must be one of: merge, separate"}};
            std::optional<std::string> multipart_given;
            if (params.contains("multipart"))
                multipart_given = params.at("multipart").get<std::string>();
            // import_options is read and checked against the file before anything is loaded.
            const GeometryImportRead import_read = read_geometry_import_request(params);
            if (!import_read.refusal.empty())
                return nlohmann::json{{"status", "error"}, {"message", import_read.refusal}};
            if (import_read.request) {
                const std::string format = geometry_import_format(file_path);
                if (const auto refusal = geometry_import_refusal(*import_read.request, format,
                                                                 format == "3mf" && is_geometry_only_3mf(file_path)))
                    return nlohmann::json{{"status", "error"}, {"message", *refusal}};
            }
            const std::optional<GeometryImportRequest> import_request = import_read.request;
            const MultipartChoice multipart_choice = choose_multipart(multipart_given, import_request);
            if (!multipart_choice.refusal.empty())
                return nlohmann::json{{"status", "error"}, {"message", multipart_choice.refusal}};
            const int multipart_answer = multipart_choice.answer == "merge" ? wxID_YES : wxID_NO;
            const std::string multipart_note = multipart_choice.note;
            return run_on_main_thread([file_path, include_preview, multipart_answer, multipart_note, import_request]() {
                Plater* plater = wxGetApp().plater();

                // A G-code file or sliced bundle replaces the whole scene; objects cannot be added to
                // a G-code preview. Refuse either before anything is touched.
                const LoadFileKind kind = load_file_kind(file_path);
                if (const auto refusal = load_refusal(kind, !plater->model().objects.empty(),
                                                      plater->only_gcode_mode() || plater->is_gcode_3mf()))
                    return nlohmann::json{{"status", "error"}, {"message", *refusal},
                                          {"active_warnings", get_active_warnings_json(plater)}};

                // What the scene held before, so the response can say what this load changed.
                const std::set<ObjectID> objects_before   = object_ids(plater->model());
                const size_t             filaments_before = wxGetApp().preset_bundle->filament_presets.size();
                const std::string        project_before   = into_u8(plater->get_project_filename(".3mf"));

                wxArrayString files;
                files.Add(wxString::FromUTF8(file_path));
                McpDialogSuppressionGuard suppression_guard;
                suppression_guard.answer_prompt(MCP_PROMPT_MULTIPART, multipart_answer, multipart_answer_note(multipart_answer));
                const ScopedGeometryImportRequest scoped_import_request(import_request);
                const bool loaded = plater->load_files(files);
                // The error dialogs the load raised (show_error, captured) are reported apart.
                auto info_messages = suppression_guard.notices();
                if (!multipart_note.empty() && suppression_guard.prompt_asked(MCP_PROMPT_MULTIPART))
                    info_messages.push_back(multipart_note);

                // load_files reports true for a 3MF or ZIP that added nothing (a suppressed ZIP
                // picker, a file without geometry) and for any G-code, so success is judged by what
                // the scene shows now.
                const nlohmann::json loaded_objects = loaded_objects_json(plater->model(), objects_before);
                const bool succeeded = kind == LoadFileKind::Model ? loaded && !loaded_objects.empty()
                                                                   : preview_loaded(*plater, kind);
                nlohmann::json response;
                if (succeeded) {
                    response = {{"status", "success"}, {"file", file_path}, {"loaded_objects", loaded_objects}};
                    if (const std::string done = load_success_message(kind, file_path); !done.empty())
                        info_messages.insert(info_messages.begin(), done);
                    add_turntable_preview_if_requested(response, include_preview);
                } else {
                    response = {{"status", "error"}, {"message", load_failure_message(kind, loaded)}};
                }
                // Succeeded when it changed the scene, whatever else the app said (OrcaMCP::load_answer).
                response = load_answer(suppression_guard, succeeded, std::move(response));

                report_filaments_added(response, info_messages, filaments_before,
                                       wxGetApp().preset_bundle->filament_presets.size());
                report_project_rename(response, info_messages, project_before,
                                      into_u8(plater->get_project_filename(".3mf")));
                response["active_warnings"] = get_active_warnings_json(plater);
                add_warnings(response["active_warnings"], mesh_error_warnings(plater->model(), flagged_object_indices(loaded_objects)));
                const Model& model = plater->model();
                add_next_steps(response, mesh_next_steps(model, added_object_indices(model, objects_before), model_mesh_health(model)));
                if (!info_messages.empty())
                    response["info_messages"] = info_messages;
                return response;
            });
        }
    });

    // get_slicing_status - Check slicing progress
    register_tool({
        "get_slicing_status",
        ToolCategory::Slicing,
        "Slicing state and progress, per plate",
        "Get the current slicing state: slicing (in progress), done (the last slice_all run is done -- "
        "every plate it asked for that has something on it is sliced -- and the selected plate is sliced "
        "or empty; before any slice_all, or once none of its plates exists (a new project), the selected "
        "plate is sliced) or idle (anything else); a plate deleted after the run does not undo it. To wait "
        "for a slice to finish, call wait_for_slice rather than polling this; then get_print_estimate. "
        "The plates array reports every plate's slice result and percent (0-100; null for a plate "
        "with no result that is not slicing), so a slice_all run can be followed plate by plate; "
        "stage is the app's progress text for the running slice (\"Generating support\", in the app's "
        "language; null when idle). busy says whether the slicing pipeline is busy, and busy_reason "
        "with what: slicing, exporting, uploading, or stopping (the last slice's completion is not "
        "taken in yet); slice_all starts nothing while it is, and wait_for_slice waits it out. ui_job "
        "names a job holding the app apart from slicing: arranging, orienting or filling_bed (one a tool "
        "started and is past its wait), other (one the GUI started, or the arrange a bed fill starts), or null; slice_all's busy_job means one. "
        "slice_run says how the last slice_all run stands: scope, the "
        "plates it asked for, skipped (those of them with nothing on them to slice), and outcome running, "
        "done, ended_early, cancelled (by cancel_slice or the app's Cancel: cancelled_at_plate, cancelled_by) "
        "or incomplete (also when no plate had anything to slice), judged by its plates "
        "still there (null once none is, after new_project or load_project), with a message "
        "saying which plates and why when it is not done. When a slice_all run over every plate ends, "
        "this restores the plate that was selected when slice_all was called and reports it as "
        "restored_selected_plate. Each plate's gcode_check is the check its slice ran on its own G-code "
        "(null without a result): {ok: true}, or ok false with problems -- outside_bed, "
        "above_printable_height, above_extruder_height, outside_extruder_area, in_wrapping_area, "
        "over_printed_mass, toolpath_outside, filament_bed_conflict -- and a message; above_printable_height "
        "also gives highest_layer_z_mm and printable_height_mm, and a hint at the usual cause. The GUI keeps a "
        "failed plate's Print and Export buttons off, and export_gcode and send_to_printer refuse it. last_export "
        "is the plain G-code export export_gcode started last (null before any): output_path and state writing, "
        "written, failed (with the app's error), cancelled or dropped -- how one it answered export_started for ended.",
        {
            {"type", "object"},
            {"properties", nlohmann::json::object()}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([]() {
                Plater*        plater     = wxGetApp().plater();
                PartPlateList& plate_list = plater->get_partplate_list();
                McpDialogSuppressionGuard suppression_guard;
                // A settings change made just before this call still leaves the plate its old result.
                apply_pending_settings(*plater, suppression_guard);
                const bool     is_running = plater->is_background_process_slicing();

                nlohmann::json result;

                // The first moment the plate selected at slice_all can be put back.
                restore_plate_selected_at_slice_all(*plater, plate_list, is_running, result);

                PartPlate* plate = plate_list.get_curr_plate();
                // "not running" is not "finished": before the first slice, and after any edit
                // invalidates the result, the background process is equally idle. The plate's own
                // slice-result validity is what the GUI's Print/Export buttons use, so use it here.
                const bool has_result = plate != nullptr && plate->is_slice_result_valid();

                // Per-plate progress. Without it the only readable answer is about the selected
                // plate, and a slice_all run over four plates has no way to say it is three quarters
                // done -- or which plate failed.
                nlohmann::json plates       = nlohmann::json::array();
                int            plates_sliced = 0;
                const int      plate_count  = plate_list.get_plate_count();
                for (int i = 0; i < plate_count; ++i) {
                    PartPlate* p     = plate_list.get_plate(i);
                    const bool valid = p != nullptr && p->is_slice_result_valid();
                    if (valid)
                        ++plates_sliced;
                    const std::optional<int> percent = p != nullptr ? OrcaMCP::reported_slice_percent(p->get_slicing_percent())
                                                                    : std::nullopt;
                    plates.push_back(plate_slicing_json(i, valid, percent,
                                                        p != nullptr ? OrcaMCP::plate_gcode_check_json(*p) : nlohmann::json(nullptr)));
                }

                // The one answer slice_all's refusal and wait_for_slice go by (OrcaMCP::pipeline_busy).
                const OrcaMCP::PipelineBusy busy = OrcaMCP::pipeline_busy(OrcaMCP::pipeline_state(*plater, plate_count));
                result["busy"]               = busy != OrcaMCP::PipelineBusy::idle;
                result["busy_reason"]        = busy == OrcaMCP::PipelineBusy::idle ? nlohmann::json(nullptr)
                                                                                   : nlohmann::json(OrcaMCP::pipeline_busy_name(busy));
                // Apart from busy: an arrange or an orient is not the slicing pipeline, which slice_all's
                // refusal and wait_for_slice go by.
                const std::shared_ptr<UiJobOutcome> last_job = last_started_ui_job();
                result["ui_job"] = ui_job_json(plater->get_ui_job_worker().is_idle(), last_job.get());
                // How the plain G-code export export_gcode started last is going, or ended: for an agent answered
                // export_started, past the call's wait.
                result["last_export"] = OrcaMCP::last_gcode_export_json();
                // The state is the last slice_all run's, not the selected plate's alone (OrcaMCP::slice_state).
                const OrcaMCP::SliceRunJudgement judged = judge_last_run(*plater, plate_list, is_running);
                result["is_slicing"]         = is_running;
                result["state"]              = OrcaMCP::slice_state_name(OrcaMCP::slice_state(is_running, judged.outcome,
                                                                                              selected_plate_state(plate_list)));
                result["status"]             = is_running ? "slicing" : "idle";  // kept for older callers
                result["plate_index"]        = plate_list.get_curr_plate_index();
                result["slice_result_valid"] = has_result;
                result["plates"]             = plates;
                result["plates_sliced"]      = plates_sliced;
                result["plates_total"]       = plate_count;
                const std::string& stage = OrcaMCP::slicing_stage_text();
                result["stage"] = is_running && !stage.empty() ? nlohmann::json(stage) : nlohmann::json(nullptr);
                // How the last slice_all run stands; a Slice All run that ended before its last plate
                // says where and why, until the next run.
                result["slice_run"] = slice_run_json(*plater, plate_list, judged);
                result["active_warnings"]    = get_active_warnings_json(plater);

                return suppression_guard.report(result);
            });
        }
    });

    // get_print_estimate - Get print time and filament estimates after slicing
    register_tool({
        "get_print_estimate",
        ToolCategory::Slicing,
        "Print time and filament for a plate",
        "Get print time and filament estimates for one plate. Pass plate_index to ask about a "
        "specific plate; omitted, it reports the plate that is currently selected. Requires a valid "
        "slice result for that plate (get_slicing_status state \"done\"). Layers: printed_layers is "
        "the G-code's own layer count -- the layers the file changes to, what its total layers count "
        "states -- so a height whose tool ordering prints nothing (a cone tip too thin for a wall) "
        "is not counted and printed_layers can be below object_layers; object_layers and "
        "support_layers count distinct print heights of each kind alone, so with support on the same "
        "heights and none skipped, printed_layers equals object_layers, not their sum; all three are "
        "null for a plate with no sliced objects. layer_count is deprecated in favour of "
        "printed_layers: it is now the printed count too (0 when there is none), a correction of the "
        "old object-plus-support sum. "
        "Tool/filament changes are reported as two separate counters: "
        "extruder_changes (the printer switched physical extruder/tool head) and filament_changes (a "
        "nozzle was loaded with a different filament). A toolchanger reports the former, a "
        "single-nozzle AMS/MMU printer the latter. time_by_feature splits estimated_time_seconds (normal "
        "mode) into seconds per feature: outer_wall, inner_wall, overhang_wall, gap_fill, infill, ironing, "
        "support, support_interface, brim, skirt, prime_tower, travel, tool_changes (the time the "
        "changes above cost), other (retracts, wipes, pauses, custom G-code) and unattributed; the parts "
        "add up to the total. To explain why two slices differ, read it after each and compare key by "
        "key: the keys whose seconds changed account for the difference.",
        {
            {"type", "object"},
            {"properties", {
                {"plate_index", {
                    {"type", "integer"},
                    {"description", "Which plate to report, 0-based. Omitted = the currently selected "
                                    "plate. Reading another plate does not change the selection."}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // An agent asking for plate 2 must not be handed plate 1's numbers under plate 1's label:
            // a bad value is rejected here rather than falling back to the selection.
            bool requested_plate = params.contains("plate_index") && !params["plate_index"].is_null();
            int  wanted_plate    = -1;
            // Through parse_integer_param, not is_number_integer(): a client whose JSON layer
            // widens numbers sends 3 as 3.0, and a cached-schema client can send "3". Rejecting
            // those spellings refuses a call the caller made correctly -- which is exactly what
            // the first cut of this parameter did to the very first live call it received.
            if (requested_plate && !parse_integer_param(params["plate_index"], wanted_plate)) {
                return nlohmann::json{{"status", "error"},
                                      {"message", "plate_index must be an integer"}};
            }
            return run_on_main_thread([requested_plate, wanted_plate]() -> nlohmann::json {
                Plater* plater = wxGetApp().plater();
                McpDialogSuppressionGuard suppression_guard;
                // A settings change made just before this call still leaves the plate its old result.
                apply_pending_settings(*plater, suppression_guard);
                return suppression_guard.report([&]() -> nlohmann::json {
                    // Check if slicing is actively running
                    if (plater->is_background_process_slicing()) {
                        return nlohmann::json{
                            {"status", "in_progress"},
                            {"state", "slicing"},
                            {"message", "Slicing still in progress: call wait_for_slice, which returns once it is over."}
                        };
                    }

                    // Plater::fff_print() is the Plater's own Print object, which nothing ever slices:
                    // every plate owns its Print (PartPlate::set_print) and the background process is
                    // pointed at it by PartPlate::update_slice_context. Asking the Plater's copy
                    // whether it finished the G-code export therefore always answered "no", which is
                    // what left this tool reporting in_progress forever after a completed slice.
                    PartPlateList& plate_list  = plater->get_partplate_list();
                    const int      plate_count = plate_list.get_plate_count();
                    const int      plate_index = requested_plate ? wanted_plate : plate_list.get_curr_plate_index();
                    if (requested_plate && (wanted_plate < 0 || wanted_plate >= plate_count)) {
                        return nlohmann::json{
                            {"status", "error"},
                            {"state", "idle"},
                            {"message", "plate_index " + std::to_string(wanted_plate) + " is out of range: the "
                                        "project has " + std::to_string(plate_count) + " plate(s), 0.." +
                                        std::to_string(plate_count - 1) + "."}
                        };
                    }
                    PartPlate* plate = plate_list.get_plate(plate_index);
                    if (plate == nullptr) {
                        return nlohmann::json{{"status", "error"}, {"state", "idle"}, {"message", "No current plate"}};
                    }
                    GCodeProcessorResult* slice_result = plate->get_slice_result();
                    if (!plate->is_slice_result_valid() || slice_result == nullptr) {
                        return nlohmann::json{
                            {"status", "error"},
                            {"state", "idle"},
                            {"plate_index", plate_index},
                            {"message", "Plate " + std::to_string(plate_index) + " has no valid slice result. Run "
                                        "slice_all, then wait_for_slice."},
                            {"active_warnings", get_active_warnings_json(plater)}
                        };
                    }

                    const PrintEstimatedStatistics& ps = slice_result->print_statistics;
                    const double normal_time = normal_mode_print_time_s(ps);
                    const double silent_time = ps.modes[static_cast<size_t>(PrintEstimatedStatistics::ETimeMode::Stealth)].time;

                    const SliceEstimate estimate = compute_slice_estimate(
                        ps.total_volumes_per_extruder, slice_result->filament_diameters,
                        slice_result->filament_densities, slice_result->filament_costs);

                    // A property the slicer did not record is reported as null, never as zero.
                    auto number_or_null = [](const std::optional<double>& value) {
                        return value ? nlohmann::json(*value) : nlohmann::json(nullptr);
                    };

                    nlohmann::json per_filament = nlohmann::json::array();
                    for (const FilamentUsage& usage : estimate.per_filament) {
                        per_filament.push_back({
                            {"filament", static_cast<int>(usage.filament_id) + 1},  // 1-based, as every other filament tool
                            {"volume_mm3", usage.volume_mm3},
                            {"length_mm", number_or_null(usage.length_mm)},
                            {"weight_grams", number_or_null(usage.weight_g)},
                            {"cost", number_or_null(usage.cost)}
                        });
                    }

                    // Layer counts come from the plate's own Print, the one that was actually sliced.
                    // This used to be the tallest object's total_layer_count(), which adds its support
                    // layers to its object layers -- mostly the same heights twice -- and read 1567 for
                    // a model the G-code prints in 825. printed is the file's own count, read from the
                    // plate's processed moves: a height whose tool ordering prints nothing (a tip too
                    // thin for a wall) has no layer change in the file, and the file's total layers
                    // count leaves it out too (upstream 2be8e9e955). A plate with no sliced objects (a
                    // G-code-only project) has no counts to give.
                    const Print* print = plate->fff_print();
                    const std::optional<LayerCounts> layers =
                        print != nullptr && !print->objects().empty() ?
                            std::optional(count_print_layers(*print, slice_result->moves)) :
                            std::nullopt;

                    nlohmann::json estimate_json = {
                        {"status", "success"},
                        {"state", "done"},
                        {"plate_index", plate_index},
                        {"estimated_time", get_time_dhms(static_cast<float>(normal_time))},
                        {"estimated_time_seconds", normal_time},
                        {"estimated_time_silent", silent_time > 0.0 ? nlohmann::json(get_time_dhms(static_cast<float>(silent_time)))
                                                                    : nlohmann::json(nullptr)},
                        {"filament", {
                            {"total_length_mm", number_or_null(estimate.length_mm)},
                            {"total_volume_mm3", estimate.volume_mm3},
                            {"total_weight_grams", number_or_null(estimate.weight_g)},
                            {"total_cost", number_or_null(estimate.cost)},
                            {"per_filament", per_filament}
                        }},
                        // Two distinct counters, reported under the names they actually mean. They are
                        // the same two the G-code preview's legend shows as "Filament change times" and
                        // "Tool changes" (GCodeViewer.cpp), and GCodeProcessor keeps them apart:
                        // process_filament_change increments filament_changes only when a nozzle is
                        // loaded with a *different* filament, and extruder_changes only when the printer
                        // switches to a *different* physical extruder. On a toolchanger whose heads each
                        // keep their own filament, filament_changes is legitimately 0 while every tool
                        // change is counted in extruder_changes; on a single-nozzle AMS/MMU machine it is
                        // the other way round. This used to report filament_changes as
                        // "total_toolchanges", which is why a 4-head toolchanger interleaving ABS and a
                        // PETG interface was told it made no tool changes at all.
                        {"filament_changes", ps.total_filament_changes},
                        {"extruder_changes", ps.total_extruder_changes},
                        {"time_by_feature", time_by_feature_json(compute_time_by_feature(
                                                slice_result->moves, PrintEstimatedStatistics::ETimeMode::Normal, normal_time))},
                        {"active_warnings", get_active_warnings_json(plater)}
                    };
                    estimate_json.update(layer_counts_json(layers));
                    return estimate_json;
                }());
            });
        }
    });

    // new_project - Create new project
    register_tool({
        "new_project",
        ToolCategory::Scene,
        "Start a new, empty project",
        "Create a new empty project. Unsaved project changes are discarded without asking. A running slice is cancelled first. Refused while the app's startup "
        "\"restore unsaved items?\" prompt waits (get_scene_info's open_dialogs), since it would orphan that backup.",
        {
            {"type", "object"},
            {"properties", nlohmann::json::object()}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([]() -> nlohmann::json {
                if (auto refusal = pending_restore_refusal())
                    return nlohmann::json{{"status", "error"}, {"message", *refusal}};
                Plater* plater = wxGetApp().plater();

                // Suppress dialogs (like "save unsaved changes?") and capture messages
                McpDialogSuppressionGuard suppression_guard;
                // Plater::new_project answers wxID_CANCEL when it did not start one (its confirmation or
                // the preset check said no); otherwise the scene is new, whatever else the app said.
                const bool started = plater->new_project() != wxID_CANCEL;
                nlohmann::json response = started ? nlohmann::json{{"status", "success"}}
                                                  : nlohmann::json{{"status", "error"}, {"message", "The app did not start a new project."}};
                if (const auto notices = suppression_guard.notices(); !notices.empty())
                    response["info_messages"] = notices;
                return load_answer(suppression_guard, started, std::move(response));
            });
        }
    });

    // load_project - Load 3MF project file
    register_tool({
        "load_project",
        ToolCategory::Scene,
        "Open a 3MF project, replacing presets",
        "Open a 3MF as the project: its objects, plates and presets replace the scene and the current "
        "settings, and unsaved project changes are discarded without asking. To add a model without "
        "changing the settings, use load_model. A running slice is cancelled first. Refused while the app's startup "
        "\"restore unsaved items?\" prompt waits (get_scene_info's open_dialogs), since it would orphan that backup.",
        {
            {"type", "object"},
            {"properties", {
                {"file_path", {
                    {"type", "string"},
                    {"description", "Path to 3MF file"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }}
            }},
            {"required", {"file_path"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string file_path = params["file_path"];
            bool include_preview = params.value("include_preview", false);
            return run_on_main_thread([file_path, include_preview]() -> nlohmann::json {
                if (auto refusal = pending_restore_refusal())
                    return nlohmann::json{{"status", "error"}, {"message", *refusal}};
                Plater* plater = wxGetApp().plater();

                // Suppress dialogs and capture info messages
                McpDialogSuppressionGuard suppression_guard;

                // Use load_project with "<silence>" to suppress dialogs via LoadStrategy::Silence
                // This ensures both MCP suppression AND the silence flag are active
                plater->load_project(wxString::FromUTF8(file_path), "<silence>");

                // The error dialogs the load raised (show_error, captured) are reported apart.
                auto info_messages = suppression_guard.notices();

                // Check if project loaded by seeing if there are objects
                bool result = !plater->model().objects.empty();

                // LoadStrategy::Silence skips Plater's own set_project_filename, which would leave
                // the project nameless (wrong window title, and save_project could never save in
                // place). Name it after the file we just opened.
                if (result)
                    plater->set_project_filename(wxString::FromUTF8(file_path));

                nlohmann::json response =
                    result ? nlohmann::json{{"status", "success"}}
                           : nlohmann::json{{"status", "error"}, {"message", "No objects were loaded from " + file_path + "."}};
                response["file"] = file_path;
                // Succeeded when the project opened, whatever else the app said (OrcaMCP::load_answer).
                response = load_answer(suppression_guard, result, std::move(response));

                // Say so: from here on save_project and the GUI's Save write back to this file.
                if (result) {
                    response["project_renamed_to"] = file_path;
                    info_messages.push_back("The project is now named " + file_path +
                                            ": save_project and the GUI's Save both write there from now on.");
                }

                // Add turntable preview if requested and load succeeded
                if (result) {
                    add_turntable_preview_if_requested(response, include_preview);
                }

                // Add any captured info messages
                if (!info_messages.empty()) {
                    response["info_messages"] = info_messages;
                }

                // Add active warnings
                response["active_warnings"] = get_active_warnings_json(plater);

                return response;
            });
        }
    });

    // ==================== PLATE MANAGEMENT ====================

    // add_plate - Create a new plate
    register_tool({
        "add_plate",
        ToolCategory::Plates,
        "Add a new plate",
        "Create a new plate. Refused while an arrange, orient or bed fill runs: it places objects by the plates as they were.",
        {
            {"type", "object"},
            {"properties", nlohmann::json::object()}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            return run_on_main_thread([]() {
                Plater* plater = wxGetApp().plater();
                PartPlateList& plate_list = plater->get_partplate_list();

                // An arrange or bed fill places objects by the plates as they were when it started: a plate
                // added under it moves them (the plate grid re-flows).
                if (const auto refusal = edit_job_refusal(!plater->get_ui_job_worker().is_idle(), "add_plate"))
                    return error_response(*refusal);

                // Capture state before creation
                int previous_plate_count = plate_list.get_plate_count();
                int current_plate_before = plate_list.get_curr_plate_index();

                // Snapshot first, so a plate added over MCP can be undone like one added from the
                // toolbar. Plater::priv::on_action_add_plate is the reference for this whole block.
                plater->take_snapshot("add partplate");

                // Create the new plate
                int new_index = plate_list.create_plate(true);
                int total_plates = plate_list.get_plate_count();
                int current_plate_after = plate_list.get_curr_plate_index();

                // Not optional. When the plate count crosses a column boundary, create_plate
                // re-flows the grid and rebuilds every plate's picking mesh, which frees the
                // MeshRaycasters the canvas registered. SceneRaycasterItem keeps a raw pointer to
                // those, so the next picking pass -- any idle frame with the mouse over the canvas
                // -- dereferenced freed memory and killed the app. Plater::update() runs
                // reload_scene, which drops every Bed raycaster and re-registers the new ones.
                // The GUI never hit this because every plate action of its own ends in update().
                plater->update();

                return nlohmann::json{
                    {"status", "success"},
                    {"new_plate_index", new_index},
                    {"previous_plate_count", previous_plate_count},
                    {"total_plates", total_plates},
                    {"current_plate_before", current_plate_before},
                    {"current_plate_after", current_plate_after},
                    {"note", "New plate " + std::to_string(new_index) + " created. Use select_plate to switch to it if needed."}
                };
            });
        }
    });

    // delete_plate - Delete a plate
    register_tool({
        "delete_plate",
        ToolCategory::Plates,
        "Delete a plate; its objects go unplaced",
        "Delete a plate. Cannot delete the last plate; refused while an arrange, orient or bed fill runs. Objects on it are NOT deleted and NOT moved to another plate: they are moved outside every plate, where get_scene_info lists them under unplaced_objects. Delete them first if you do not want them. "
        "A slice in progress is cancelled, a Slice All run with it (the response says so; call slice_all again).",
        {
            {"type", "object"},
            {"properties", {
                {"plate_index", {
                    {"type", "integer"},
                    {"description", "Plate index. If omitted, deletes current plate."}
                }}
            }}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int plate_index = params.value("plate_index", -1);
            return run_on_main_thread([plate_index]() {
                Plater* plater = wxGetApp().plater();
                PartPlateList& plate_list = plater->get_partplate_list();

                // An arrange or bed fill places objects by the plates as they were when it started.
                if (const auto refusal = edit_job_refusal(!plater->get_ui_job_worker().is_idle(), "delete_plate"))
                    return error_response(*refusal);

                // Capture state before deletion
                int plate_count_before = plate_list.get_plate_count();
                int current_plate_before = plate_list.get_curr_plate_index();
                int actual_plate_to_delete = (plate_index == -1) ? current_plate_before : plate_index;

                // Check if we have more than one plate
                if (plate_count_before <= 1) {
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", "Cannot delete the last remaining plate"},
                        {"total_plates", plate_count_before}
                    };
                }

                // Validate plate index
                if (actual_plate_to_delete < 0 || actual_plate_to_delete >= plate_count_before) {
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", "Invalid plate_index: " + std::to_string(actual_plate_to_delete) +
                                    ". Valid range: 0 to " + std::to_string(plate_count_before - 1)}
                    };
                }

                // The validated index, not the raw parameter: -1 means "current plate" and was
                // resolved above. Plater::delete_plate resolves it too, so this is agreement
                // rather than a fix, but the reported index and the deleted one now match.
                // What the deletion did to a slice in progress, as Plater decided it: stopped it, and
                // cancelled a Slice All run.
                PlateListChangeDuringSlice slice_change;
                int result = plater->delete_plate(actual_plate_to_delete, &slice_change);
                if (result == 0) {
                    int current_plate_after = plate_list.get_curr_plate_index();
                    int plate_count_after = plate_list.get_plate_count();

                    nlohmann::json response = {
                        {"status", "success"},
                        {"deleted_plate_index", actual_plate_to_delete},
                        {"plate_count_before", plate_count_before},
                        {"plate_count_after", plate_count_after},
                        {"current_plate_before", current_plate_before},
                        {"current_plate_after", current_plate_after}
                    };

                    // Add note about plate indices shifting
                    if (actual_plate_to_delete < plate_count_before - 1) {
                        response["note"] = "Plates after index " + std::to_string(actual_plate_to_delete) +
                                          " have shifted down. Re-query get_scene_info for updated indices.";
                    }
                    add_slice_cancelled(response, slice_change);

                    return response;
                } else {
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", "Failed to delete plate"}
                    };
                }
            });
        }
    });

    // select_plate - Select/switch to a plate
    register_tool({
        "select_plate",
        ToolCategory::Plates,
        "Make a plate the current one",
        "Select a plate as current. Refused while an arrange, orient or bed fill runs: a plate's arrange applies its "
        "result to the current plate.",
        {
            {"type", "object"},
            {"properties", {
                {"plate_index", {
                    {"type", "integer"},
                    {"description", "Plate index (0-based)"}
                }}
            }},
            {"required", {"plate_index"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int plate_index = params["plate_index"];
            return run_on_main_thread([plate_index]() {
                Plater* plater = wxGetApp().plater();
                PartPlateList& plate_list = plater->get_partplate_list();

                // Capture state before selection
                int previous_plate = plate_list.get_curr_plate_index();
                int plate_count = plate_list.get_plate_count();

                if (plate_index < 0 || plate_index >= plate_count) {
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", "Invalid plate_index: " + std::to_string(plate_index) +
                                    ". Valid range: 0 to " + std::to_string(plate_count - 1)},
                        {"current_plate", previous_plate},
                        {"total_plates", plate_count}
                    };
                }

                // Check if already on requested plate
                if (plate_index == previous_plate) {
                    return nlohmann::json{
                        {"status", "success"},
                        {"previous_plate", previous_plate},
                        {"current_plate", plate_index},
                        {"total_plates", plate_count},
                        {"note", "Already on plate " + std::to_string(plate_index) + ", no change needed."}
                    };
                }

                // A plate's arrange applies its result to the current plate (postprocess_bed_index_for_current_plate):
                // another plate selected under it takes the arranged objects.
                if (const auto refusal = edit_job_refusal(!plater->get_ui_job_worker().is_idle(), "select_plate"))
                    return error_response(*refusal);

                int result = plater->select_plate(plate_index);
                int current_plate = plate_list.get_curr_plate_index();

                nlohmann::json response = {
                    {"status", result == 0 ? "success" : "error"},
                    {"previous_plate", previous_plate},
                    {"current_plate", current_plate},
                    {"total_plates", plate_count}
                };

                if (result == 0 && previous_plate != current_plate) {
                    response["note"] = "Switched from plate " + std::to_string(previous_plate) +
                                      " to plate " + std::to_string(current_plate) + ".";
                }

                return response;
            });
        }
    });

    // set_prime_tower_position - Move the prime tower on a plate
    //
    // Without this an agent can see the tower and still not resolve a conflict with it: OrcaSlicer
    // refuses to arrange it and the only way to move it was to drag it in the GUI. The position
    // lives in the per-plate project config keys wipe_tower_x / wipe_tower_y, which are PLATE-LOCAL;
    // this tool speaks plate millimetres like every other tool here and converts.
    register_tool({
        "set_prime_tower_position",
        ToolCategory::Plates,
        "Move a plate's prime tower",
        "Move the prime tower on a plate. x/y are the front-left corner (min x, min y) of the "
        "tower BODY in plate millimetres -- the same frame get_object_info and get_scene_info "
        "report object bounding boxes in, and exactly what get_scene_info reports as "
        "plates[].prime_tower.position. The brim prints outside the body on all four sides; the "
        "position is validated so that the body plus its brim stays inside the printable area. "
        "Objects the new footprint lands on are reported as conflicts rather than refused.",
        {
            {"type", "object"},
            {"properties", {
                {"x", {
                    {"type", "number"},
                    {"description", "Tower body front-left corner X, plate millimetres (world frame, not plate-local)"}
                }},
                {"y", {
                    {"type", "number"},
                    {"description", "Tower body front-left corner Y, plate millimetres (world frame, not plate-local)"}
                }},
                {"plate_index", {
                    {"type", "integer"},
                    {"description", "Plate to move the tower on (0-based). Default: the selected plate."}
                }}
            }},
            {"required", {"x", "y"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // tools/call refuses a call without x or y (both are required); this keeps the read below
            // safe for a caller that reaches the handler another way.
            if (!params.contains("x") || !params.contains("y"))
                return nlohmann::json{{"status", "error"},
                                      {"message", "x and y are required, in plate millimetres"}};
            double x = 0.0, y = 0.0;
            if (!parse_double_param(params["x"], x) || !parse_double_param(params["y"], y))
                return nlohmann::json{{"status", "error"},
                                      {"message", "x and y must be finite numbers, in plate millimetres"}};

            bool has_plate_index = params.contains("plate_index");
            int  plate_index     = 0;
            if (has_plate_index && !parse_integer_param(params["plate_index"], plate_index))
                return nlohmann::json{{"status", "error"}, {"message", "plate_index must be an integer"}};

            return run_on_main_thread([x, y, has_plate_index, plate_index]() -> nlohmann::json {
                Plater*        plater     = wxGetApp().plater();
                PartPlateList& plate_list = plater->get_partplate_list();
                const int      plate_count = plate_list.get_plate_count();
                const int      index = has_plate_index ? plate_index : plate_list.get_curr_plate_index();

                if (index < 0 || index >= plate_count)
                    return nlohmann::json{{"status", "error"},
                                          {"message", "Invalid plate_index: " + std::to_string(index) +
                                                      ". Valid range: 0 to " + std::to_string(plate_count - 1)}};

                const PrimeTowerState before = OrcaMCPPlateUtils::GetPrimeTowerState(index);
                const Vec2d origin(before.plate_origin.x(), before.plate_origin.y());
                const double local_x = x - origin.x();
                const double local_y = y - origin.y();

                // The range is the one PartPlate::estimate_wipe_tower_polygon clamps into. Accepting
                // a position outside it would silently store a number the slicer then moves, and the
                // caller would read back a position it never asked for.
                const OrcaMCP::PrimeTowerRange& range = before.legal_range;
                auto range_json = [&]() {
                    return nlohmann::json{
                        {"min_x", range.min_x + origin.x()}, {"max_x", range.max_x + origin.x()},
                        {"min_y", range.min_y + origin.y()}, {"max_y", range.max_y + origin.y()},
                        {"frame", "plate_mm"}};
                };

                if (!range.fits)
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", "The prime tower (" + std::to_string(before.size.x()) + " x " +
                                    std::to_string(before.size.y()) + " mm plus brim) does not fit inside "
                                    "plate " + std::to_string(index) + "'s printable area, so there is no "
                                    "position to move it to. Reduce prime_tower_width or use a larger plate."},
                        {"plate_index", index},
                        {"prime_tower", OrcaMCPPlateUtils::PrimeTowerJson(before)}};

                constexpr double kEdgeTolerance = 1e-6;  // let a caller pass back a limit verbatim
                if (local_x < range.min_x - kEdgeTolerance || local_x > range.max_x + kEdgeTolerance ||
                    local_y < range.min_y - kEdgeTolerance || local_y > range.max_y + kEdgeTolerance)
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", "Position is outside the range the tower plus its brim fits in on plate " +
                                    std::to_string(index) + ". See allowed_range, in plate millimetres."},
                        {"plate_index", index},
                        {"requested", {{"x", x}, {"y", y}}},
                        {"allowed_range", range_json()},
                        {"prime_tower", OrcaMCPPlateUtils::PrimeTowerJson(before)}};

                DynamicConfig& proj_cfg = wxGetApp().preset_bundle->project_config;
                auto* x_opt = proj_cfg.option<ConfigOptionFloats>("wipe_tower_x", true);
                auto* y_opt = proj_cfg.option<ConfigOptionFloats>("wipe_tower_y", true);
                if (x_opt == nullptr || y_opt == nullptr)
                    return nlohmann::json{{"status", "error"},
                                          {"message", "wipe_tower_x / wipe_tower_y are missing from the project config"}};

                // The position the plate already reads (get_at falls back to the first entry for a
                // plate the vectors do not reach yet) is no move: no undo step, which would drop the
                // redo stack, and the plate keeps its slice.
                const auto at = [index](const ConfigOptionFloats& opt) {
                    return opt.values.empty() ? 0.0 : opt.get_at(size_t(index));
                };
                const bool changed = std::abs(at(*x_opt) - local_x) > kEdgeTolerance ||
                                     std::abs(at(*y_opt) - local_y) > kEdgeTolerance;
                if (changed) {
                    // Validated; only now is anything mutated, and the snapshot is taken first so `undo`
                    // puts the tower back. Plater::take_snapshot copies wipe_tower_x/y into
                    // model.wipe_tower.positions on its way, which is the state undo actually restores.
                    const WrittenValues written(wxGetApp().preset_bundle->project_config, {"wipe_tower_x", "wipe_tower_y"});
                    plater->take_snapshot(_u8L("Move Prime Tower"));

                    // These vectors are per plate and are grown lazily elsewhere, so a project that has
                    // never had a tower on a later plate can still be shorter than the plate list.
                    if (x_opt->values.size() <= size_t(index))
                        x_opt->values.resize(size_t(index) + 1, x_opt->values.empty() ? 0.0 : x_opt->values.front());
                    if (y_opt->values.size() <= size_t(index))
                        y_opt->values.resize(size_t(index) + 1, y_opt->values.empty() ? 0.0 : y_opt->values.front());

                    ConfigOptionFloat new_x(local_x);
                    ConfigOptionFloat new_y(local_y);
                    x_opt->set_at(&new_x, index, 0);
                    y_opt->set_at(&new_y, index, 0);

                    OrcaMCPPresetConfigUtils::RefreshAfterProjectConfigChange(written, /*only_plate=*/index);
                    plater->update();
                }

                const PrimeTowerState after = OrcaMCPPlateUtils::GetPrimeTowerState(index);

                nlohmann::json result = {
                    {"status", "success"},
                    {"plate_index", index},
                    {"previous_position", {{"x", before.corner.x()}, {"y", before.corner.y()}}},
                    {"position", {{"x", after.corner.x()}, {"y", after.corner.y()}}},
                    {"changed", changed},
                    {"allowed_range", range_json()},
                    {"prime_tower", OrcaMCPPlateUtils::PrimeTowerJson(after)}
                };

                // Landing on an object is a warning, not a refusal: an agent re-arranging a plate
                // moves things through each other's way on purpose. Refusing here would make the
                // intermediate steps of a legitimate rearrangement impossible.
                nlohmann::json conflicts = nlohmann::json::array();
                if (after.printed) {
                    PartPlate* plate = plate_list.get_plate(index);
                    const DynamicPrintConfig& print_cfg = wxGetApp().preset_bundle->prints.get_edited_preset().config;
                    for (ModelObject* obj : objects_on_plate(*plate)) {
                        const InstancesOnPlate here = instances_on_plate(*obj, model_object_index(obj), *plate);
                        const ObjectFootprint  fp   = OrcaMCPPlateUtils::GetObjectFootprint(*obj, plate_box_of(*obj, here), print_cfg);
                        if (OrcaMCP::footprints_overlap(after.footprint, fp.rect))
                            conflicts.push_back({{"kind", "object"}, {"name", obj->name}});
                    }
                    for (const BoundingBoxf3& area : plate->get_exclude_areas()) {
                        if (OrcaMCP::footprints_overlap(after.footprint, OrcaMCP::footprint_of(area)))
                            conflicts.push_back({{"kind", "excluded_area"}, {"name", "Excluded bed area"}});
                    }
                    for (const ExclusionRegion& region : plate_exclusion_regions(*plate))
                        if (!region.legacy && footprints_overlap(after.footprint, region.footprint) &&
                            bed_exclusion_z_ranges_overlap(region.z_min_mm, region.z_max_mm, 0., after.size.z()))
                            conflicts.push_back({{"kind", "exclusion_volume"}, {"name", "Collision volume"}});
                }
                result["conflicts"] = conflicts;
                if (!conflicts.empty())
                    result["conflict_note"] = "The tower's footprint (brim included) overlaps " +
                                              std::to_string(conflicts.size()) +
                                              " other occupant(s) of this plate. The move was applied; slicing "
                                              "will report a prime-tower clearance error until it is resolved.";

                result["active_warnings"] = get_active_warnings_json(plater);
                return result;
            });
        }
    });

    // ==================== OBJECT TRANSFORMS ====================

    // move_object - Move/translate an object
    register_tool({
        "move_object",
        ToolCategory::Transforms,
        "Move an object, in plate mm",
        "Move object by offset (relative) or to position (relative=false). X/Y/Z are plate "
        "millimetres along the plate's own axes -- the same frame get_object_info and this tool's "
        "own \"position\" report, and independent of how the object is rotated. Moving an object "
        "into another plate's area re-homes it onto that plate, and the response carries rotate_object's "
        "placement fields. Every instance of the object moves by the same amount, so a multi-instance "
        "object keeps its arrangement. With volume_id, that volume (a part or modifier) moves within the "
        "object instead, in plate mm on instance 0, its box's centre as \"position\"; then, as the GUI does "
        "after a part moves, a floating object drops onto the bed (dropped_to_bed_mm). A one-volume "
        "object has no part to move on its own, and a cut object's solid parts wait for invalidate_cut_info. "
        "center_on_plate: true moves the box's centre (the object's, every instance together, or volume_id's) to the "
        "centre of the plate the object's first instance stands on, or the current plate when it stands on none, in X and "
        "Y only, as the move gizmo's Center button does; no x, y, z or relative with it. The answer names centered_on_plate.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"x", {
                    {"type", "number"},
                    {"description", "Plate X in mm: a displacement along the plate's X axis when "
                                    "relative, else the X the bounding-box centre ends at"}
                }},
                {"y", {
                    {"type", "number"},
                    {"description", "Plate Y in mm, same convention as x"}
                }},
                {"z", {
                    {"type", "number"},
                    {"description", "Plate Z in mm (height above the bed), same convention as x"}
                }},
                {"relative", {
                    {"type", "boolean"},
                    {"description", "true (default)=offset, false=absolute position"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Move this volume (as get_object_info lists them) within the object instead of the whole object"}
                }},
                {"center_on_plate", {
                    {"type", "boolean"},
                    {"description", "Centre the box on its plate in X and Y (the move gizmo's Center button) instead of x / y / z"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }},
                {"preview_views", {
                    {"type", "integer"},
                    {"description", "Views: 4 or 8 (default: 4)"}
                }},
                {"preview_resolution", {
                    {"type", "integer"},
                    {"description", "Resolution in pixels (default: 256)"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& request) -> nlohmann::json {
            nlohmann::json params = request;
            // center_on_plate is the absolute move that puts the box's centre on its plate's centre (Selection::center),
            // in X and Y: worked out here, then made by the same move as an x / y call.
            std::optional<int> centered_on_plate;
            std::string        center_error;
            const std::optional<bool> center = OrcaMCP::read_flag(params, "center_on_plate", center_error);
            if (!center_error.empty())
                return error_response(center_error);
            params.erase("center_on_plate");
            if (center.value_or(false)) {
                if (const auto refusal = OrcaMCP::center_on_plate_refusal(params))
                    return error_response(*refusal);
                if (!params.contains("object_id") || !params["object_id"].is_number_integer())
                    return error_response("object_id must be an integer");
                const int object_id = params["object_id"];
                const nlohmann::json plate = run_on_main_thread([object_id]() -> nlohmann::json {
                    Model& model = wxGetApp().plater()->model();
                    if (object_id < 0 || object_id >= int(model.objects.size()))
                        return error_response("Invalid object_id: " + std::to_string(object_id));
                    PartPlateList& plates = wxGetApp().plater()->get_partplate_list();
                    int            index  = plates.find_instance(object_id, 0);
                    if (index < 0)
                        index = plates.get_curr_plate_index();
                    const Vec3d centre = plates.get_plate(index)->get_center_origin();
                    return {{"status", "success"}, {"plate_index", index}, {"x", centre.x()}, {"y", centre.y()}};
                });
                if (plate.value("status", "") != "success")
                    return plate;
                params["x"]        = plate["x"];
                params["y"]        = plate["y"];
                params["relative"] = false;
                centered_on_plate  = plate["plate_index"].get<int>();
            }
            const auto with_center = [&centered_on_plate](nlohmann::json answer) {
                if (centered_on_plate && answer.value("status", "") == "success")
                    answer["centered_on_plate"] = *centered_on_plate;
                return answer;
            };
            // Routed on the value given: a volume_id given as null or anything but a volume index is refused,
            // never read as the whole object.
            if (std::string volume_error; OrcaMCP::read_volume_id(params, volume_error) || !volume_error.empty())
                return volume_error.empty() ? with_center(OrcaMCP::transform_volume(params, OrcaMCP::VolumeTransformKind::move)) : error_response(volume_error);
            int object_id = params["object_id"];
            PlateAxes axes;
            if (const auto error = read_plate_axes(params, "", axes))
                return nlohmann::json{{"status", "error"}, {"message", *error}};
            const bool   has_x  = axes.axis[0].has_value();
            const bool   has_y  = axes.axis[1].has_value();
            const bool   has_z  = axes.axis[2].has_value();
            const Vec3d  offset = axes.value_or(Vec3d::Zero());
            const double x = offset.x(), y = offset.y(), z = offset.z();
            bool relative = params.value("relative", true);
            bool include_preview = params.value("include_preview", false);
            int preview_views = params.value("preview_views", 4);
            int preview_resolution = params.value("preview_resolution", 256);
            return with_center(run_on_main_thread([object_id, x, y, z, has_x, has_y, has_z, relative,
                                       include_preview, preview_views, preview_resolution]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];
                BoundingBoxf3 bbox = object_world_box(*obj);
                Vec3d current_center = bbox.center();

                // Relative: the offset for the specified axes (unspecified = 0 offset).
                // Absolute: whatever gets the bounding-box centre to the specified axes' values,
                // leaving the unspecified ones where they are.
                const Vec3d target(has_x ? x : current_center.x(),
                                   has_y ? y : current_center.y(),
                                   has_z ? z : current_center.z());
                const Vec3d requested_delta = relative ? Vec3d(x, y, z) : Vec3d(target - current_center);

                // translate_instances, not translate: translate() moves the *volumes*, beneath the
                // instance transform, so the instance's rotation is applied on top of the caller's
                // displacement and turns it into a move along some other world axis. On an instance
                // rotated 90 degrees about X, a -84 mm Y request came out as a +84 mm Z move and
                // left the part floating above the bed. The instance offset is already in plate
                // coordinates, which is the frame every response here reports. Every instance moves
                // by the same amount, so a multi-instance object keeps its arrangement and the
                // object-level position this tool reports is the one that was asked for.
                const bool moved = !requested_delta.isZero();
                if (moved) {
                    plater->take_snapshot(_u8L("Move Object"));
                    obj->translate_instances(requested_delta);
                }

                // Notify UI of changes
                obj->invalidate_bounding_box();
                plater->update();

                // Get resulting state
                BoundingBoxf3 new_bbox = object_world_box(*obj);
                Vec3d new_center = new_bbox.center();
                Vec3d rotation = obj->instances[0]->get_rotation();
                Vec3d scale = obj->instances[0]->get_scaling_factor();

                // Build enhanced response with context
                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", object_id},
                    {"movement_mode", relative ? "relative" : "absolute"},
                    {"previous_position", {{"x", current_center.x()}, {"y", current_center.y()}, {"z", current_center.z()}}},
                    {"position", {{"x", new_center.x()}, {"y", new_center.y()}, {"z", new_center.z()}}},
                    {"axes_specified", {{"x", has_x}, {"y", has_y}, {"z", has_z}}},
                    {"rotation_degrees", {
                        {"x", Geometry::rad2deg(rotation.x())},
                        {"y", Geometry::rad2deg(rotation.y())},
                        {"z", Geometry::rad2deg(rotation.z())}
                    }},
                    {"scale", {{"x", scale.x()}, {"y", scale.y()}, {"z", scale.z()}}},
                    {"active_warnings", get_active_warnings_json(plater)}
                };

                // Move the object onto the plate its new position sits in, and report which one that
                // is. A move across a plate boundary that leaves the instance registered on its old
                // plate slices onto the old plate, in that plate's filaments, with no error.
                rehome_and_report_placement(result, object_id, moved);

                // Add movement delta for clarity
                Vec3d delta = new_center - current_center;
                if (delta.norm() > 0.001) {
                    result["movement_delta"] = {{"x", delta.x()}, {"y", delta.y()}, {"z", delta.z()}};
                }

                // Add turntable preview if requested
                add_turntable_preview_if_requested(result, include_preview, preview_views, preview_resolution);

                return result;
            }));
        }
    });

    // rotate_object - Rotate an object
    register_tool({
        "rotate_object",
        ToolCategory::Transforms,
        "Rotate an object about plate axes",
        "Rotate object around the plate's X, Y and Z axes (degrees), not the object's own axes: a "
        "z=90 turns the object about the vertical whatever its current rotation is. Applied in the "
        "order X, then Y, then Z, about the object's bounding-box centre so it turns in place, then, "
        "as the GUI does, dropped back onto the bed (Z=0) unless it was sinking below it before. The "
        "resulting rotation_degrees are the instance's, the same numbers get_object_info reports. "
        "The response reports, for afterwards, the placement fields: instance_placement (each instance's plate and whether it is inside it), plate_index (instance 0's plate), plate_indices and on_bed (every instance inside its own plate). "
        "With volume_id, that volume (a part or modifier) turns about its own centre within the object, in the plate's "
        "axes on instance 0, and the object is dropped as the GUI drops it (dropped_to_bed_mm).",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"x", {
                    {"type", "number"},
                    {"description", "Rotation about the plate's X axis (degrees)"}
                }},
                {"y", {
                    {"type", "number"},
                    {"description", "Rotation about the plate's Y axis (degrees)"}
                }},
                {"z", {
                    {"type", "number"},
                    {"description", "Rotation about the plate's Z axis, the vertical (degrees)"}
                }},
                {"relative", {
                    {"type", "boolean"},
                    {"description", "true (the default): x, y and z are the change in degrees. false is refused: "
                                    "absolute rotation is not supported, so work out the change from "
                                    "rotation_degrees in get_object_info."}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Rotate this volume (as get_object_info lists them) within the object instead of the whole object"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }},
                {"preview_views", {
                    {"type", "integer"},
                    {"description", "Views: 4 or 8 (default: 4)"}
                }},
                {"preview_resolution", {
                    {"type", "integer"},
                    {"description", "Resolution in pixels (default: 256)"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // Routed on the value given: a volume_id given as null or anything but a volume index is refused,
            // never read as the whole object.
            if (std::string volume_error; OrcaMCP::read_volume_id(params, volume_error) || !volume_error.empty())
                return volume_error.empty() ? OrcaMCP::transform_volume(params, OrcaMCP::VolumeTransformKind::rotate) : error_response(volume_error);
            int object_id = params["object_id"];
            PlateAxes axes;
            if (const auto error = read_plate_axes(params, "", axes))
                return nlohmann::json{{"status", "error"}, {"message", *error}};
            const Vec3d  degrees = axes.value_or(Vec3d::Zero());
            const double x_deg = degrees.x(), y_deg = degrees.y(), z_deg = degrees.z();
            // Every rotation is a change: relative false used to be accepted and applied as one anyway.
            bool relative = true;
            if (params.contains("relative") && !parse_boolean_param(params["relative"], relative))
                return error_response("relative must be true or false");
            if (!relative)
                return error_response("absolute rotation is not supported: pass the change in degrees, relative to "
                                      "rotation_degrees from get_object_info");
            bool include_preview = params.value("include_preview", false);
            int preview_views = params.value("preview_views", 4);
            int preview_resolution = params.value("preview_resolution", 256);
            return run_on_main_thread([object_id, x_deg, y_deg, z_deg,
                                       include_preview, preview_views, preview_resolution]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];

                // Plate axes, not the object's own. ModelObject::rotate() turns the *volumes*,
                // beneath the instance transform, so on an instance already rotated 90 degrees
                // about X a "rotate about Z" was a rotation about a horizontal world axis; it also
                // left instances[0]'s rotation untouched, so the rotation_degrees reported below
                // never changed, and its center_around_origin() re-centred the mesh as a side
                // effect nothing in this tool's contract mentions.
                // Geometry::rotation_transform assembles X, then Y, then Z -- the order the
                // sequence of obj->rotate() calls it replaces applied them in.
                const double deg_to_rad = M_PI / 180.0;
                const Transform3d world_rotation =
                    Geometry::rotation_transform(Vec3d(x_deg, y_deg, z_deg) * deg_to_rad);

                const bool turned = !world_rotation.isApprox(Transform3d::Identity());
                if (turned) {
                    plater->take_snapshot(_u8L("Rotate Object"));
                    transform_instances_on_bed(*obj, world_rotation);
                }

                // Notify UI of changes
                obj->invalidate_bounding_box();
                plater->update();

                // Get resulting state
                BoundingBoxf3 new_bbox = object_world_box(*obj);
                Vec3d new_center = new_bbox.center();
                Vec3d rotation = obj->instances[0]->get_rotation();
                Vec3d scale = obj->instances[0]->get_scaling_factor();

                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", object_id},
                    {"position", {{"x", new_center.x()}, {"y", new_center.y()}, {"z", new_center.z()}}},
                    {"rotation_degrees", {
                        {"x", Geometry::rad2deg(rotation.x())},
                        {"y", Geometry::rad2deg(rotation.y())},
                        {"z", Geometry::rad2deg(rotation.z())}
                    }},
                    {"scale", {{"x", scale.x()}, {"y", scale.y()}, {"z", scale.z()}}},
                    {"active_warnings", get_active_warnings_json(plater)}
                };

                // A rotation changes the convex hull, so it can push an instance over a plate
                // boundary or off the bed; re-home it and measure against the plate it is on now.
                rehome_and_report_placement(result, object_id, turned);

                // Add turntable preview if requested
                add_turntable_preview_if_requested(result, include_preview, preview_views, preview_resolution);

                return result;
            });
        }
    });

    // scale_object - Scale an object
    register_tool({
        "scale_object",
        ToolCategory::Transforms,
        "Scale an object along plate axes",
        "Scale object along the plate's X, Y and Z axes, not the object's own: with uniform=false, "
        "z is the object's height above the bed whatever its rotation. uniform=true uses x for all "
        "axes and is frame-independent. Scaling is about the object's bounding-box centre, so it "
        "grows in place, and then, as the GUI does, the object is dropped back onto the bed (Z=0) "
        "unless it was sinking below it before. Factors must be positive; use mirror_object to flip "
        "an axis. A non-uniform scale along plate axes on an object whose rotation is not a multiple "
        "of 90 degrees is a shear -- it is applied, and the response says so in skew_warning. The "
        "response carries rotate_object's placement fields. With volume_id, that volume (a part or "
        "modifier) scales about its own centre within the object, along the plate's axes on instance 0, "
        "and the object is dropped as the GUI drops it (dropped_to_bed_mm).",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"x", {
                    {"type", "number"},
                    {"description", "Scale factor along the plate's X axis (must be > 0)"}
                }},
                {"y", {
                    {"type", "number"},
                    {"description", "Scale factor along the plate's Y axis (must be > 0)"}
                }},
                {"z", {
                    {"type", "number"},
                    {"description", "Scale factor along the plate's Z axis, the vertical (> 0)"}
                }},
                {"uniform", {
                    {"type", "boolean"},
                    {"description", "If true, x scales every axis, so give x (default: false)"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Scale this volume (as get_object_info lists them) within the object instead of the whole object"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }},
                {"preview_views", {
                    {"type", "integer"},
                    {"description", "Views: 4 or 8 (default: 4)"}
                }},
                {"preview_resolution", {
                    {"type", "integer"},
                    {"description", "Resolution in pixels (default: 256)"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // Routed on the value given: a volume_id given as null or anything but a volume index is refused,
            // never read as the whole object.
            if (std::string volume_error; OrcaMCP::read_volume_id(params, volume_error) || !volume_error.empty())
                return volume_error.empty() ? OrcaMCP::transform_volume(params, OrcaMCP::VolumeTransformKind::scale) : error_response(volume_error);
            int object_id = params["object_id"];
            PlateAxes axes;
            if (const auto error = read_plate_axes(params, "", axes))
                return nlohmann::json{{"status", "error"}, {"message", *error}};
            const Vec3d  given = axes.value_or(Vec3d::Ones());
            const double x = given.x(), y = given.y(), z = given.z();
            bool uniform = params.value("uniform", false);
            // uniform reads x alone: a y or z without it was ignored, and the object left as it was.
            if (uniform && !axes.axis[0] && (axes.axis[1] || axes.axis[2]))
                return error_response("uniform scales every axis by x: give x");
            bool include_preview = params.value("include_preview", false);
            int preview_views = params.value("preview_views", 4);
            int preview_resolution = params.value("preview_resolution", 256);
            return run_on_main_thread([object_id, x, y, z, uniform,
                                       include_preview, preview_views, preview_resolution]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];

                const Vec3d factors = uniform ? Vec3d(x, x, x) : Vec3d(x, y, z);
                // A zero factor collapses the instance matrix to a singular one, which every later
                // decomposition of it (rotation, scaling factor, the slicer's own) reads as
                // nonsense; a negative one is a mirror wearing a scale's name. Both are refused
                // here rather than written into the model. ModelObject::scale() accepted them.
                if (!valid_scale_factors(factors)) {
                    throw std::runtime_error("Scale factors must be positive; use mirror_object to flip an axis");
                }

                // Plate axes, not the object's own. ModelObject::scale() scaled the *volumes*,
                // beneath the instance transform, so a non-uniform scale ran along the object's
                // local axes -- and left instances[0]'s scaling factor at 1, so the "scale" this
                // tool reports never moved. On a multi-volume object it was worse still: each
                // volume was scaled along its own axes, which pulls an assembly apart.
                const bool had_skew = !obj->instances.empty() &&
                                      obj->instances[0]->get_transformation().has_skew();

                const bool scaled = !factors.isApprox(Vec3d::Ones());
                if (scaled) {
                    plater->take_snapshot(_u8L("Scale Object"));
                    transform_instances_on_bed(*obj, Geometry::scale_transform(factors));
                }

                // Plate-axis scaling of a tilted object cannot be anything but a shear. The GUI
                // sidesteps this by refusing world coordinates for such an object; an MCP caller
                // has no such gate, so the result is reported rather than silently produced.
                const bool skew_introduced = !had_skew && !obj->instances.empty() &&
                                             obj->instances[0]->get_transformation().has_skew();

                // Notify UI of changes
                obj->invalidate_bounding_box();
                plater->update();

                // Get resulting state
                BoundingBoxf3 new_bbox = object_world_box(*obj);
                Vec3d new_center = new_bbox.center();
                Vec3d rotation = obj->instances[0]->get_rotation();
                Vec3d scale_result = obj->instances[0]->get_scaling_factor();

                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", object_id},
                    {"position", {{"x", new_center.x()}, {"y", new_center.y()}, {"z", new_center.z()}}},
                    {"rotation_degrees", {
                        {"x", Geometry::rad2deg(rotation.x())},
                        {"y", Geometry::rad2deg(rotation.y())},
                        {"z", Geometry::rad2deg(rotation.z())}
                    }},
                    {"scale", {{"x", scale_result.x()}, {"y", scale_result.y()}, {"z", scale_result.z()}}},
                    {"active_warnings", get_active_warnings_json(plater)}
                };

                if (skew_introduced)
                    result["skew_warning"] = "A non-uniform scale along plate axes on an object whose "
                                             "rotation is not a multiple of 90 degrees sheared it. Use "
                                             "uniform=true, or unrotate the object first.";

                // Scaling grows the convex hull about the object centre, so it can spill over a plate
                // boundary or off the bed; re-home it and measure against the plate it is on now.
                rehome_and_report_placement(result, object_id, scaled);

                // Add turntable preview if requested
                add_turntable_preview_if_requested(result, include_preview, preview_views, preview_resolution);

                return result;
            });
        }
    });

    // transform_objects - Batch transform multiple objects
    register_tool({
        "transform_objects",
        ToolCategory::Transforms,
        "Move, rotate, scale many objects at once",
        "Batch transform multiple objects. Position, rotation and scale are all in the plate's own "
        "frame -- the same frame get_object_info reports -- not the object's local axes, and match "
        "move_object, rotate_object and scale_object exactly: a rotation or scale drops a resting "
        "object back onto the bed (Z=0), unless the entry gives position.z, which is kept as given. "
        "Each result carries rotate_object's placement fields for that object afterwards. "
        "Every entry is checked before any is applied: if one is rejected "
        "(an invalid object_id, a value that is not a number, or not an object where one is expected, a "
        "scale factor that is not positive), nothing is applied and results lists the rejected entries by "
        "their position (entry). One undo step undoes the whole batch.",
        {
            {"type", "object"},
            {"properties", {
                {"transforms", {
                    {"type", "array"},
                    {"description", "Transform operations"},
                    {"items", {
                        {"type", "object"},
                        {"properties", {
                            {"object_id", {{"type", "integer"}, {"description", "Object index (0-based)"}}},
                            {"position", {
                                {"type", "object"},
                                {"description", "Absolute position in plate mm {x, y, z}, the bounding-box "
                                                "centre - unspecified axes preserved"},
                                {"properties", {
                                    {"x", {{"type", "number"}}},
                                    {"y", {{"type", "number"}}},
                                    {"z", {{"type", "number"}}}
                                }},
                                {"additionalProperties", false}
                            }},
                            {"rotation", {
                                {"type", "object"},
                                {"description", "Rotation about the plate's axes in degrees {x, y, z} - "
                                                "applied incrementally, X then Y then Z, about the "
                                                "object's centre"},
                                {"properties", {
                                    {"x", {{"type", "number"}}},
                                    {"y", {{"type", "number"}}},
                                    {"z", {{"type", "number"}}}
                                }},
                                {"additionalProperties", false}
                            }},
                            {"scale", {
                                {"type", "object"},
                                {"description", "Scale factors along the plate's axes {x, y, z}, or "
                                                "{uniform: value}; all must be positive"},
                                {"properties", {
                                    {"x", {{"type", "number"}}},
                                    {"y", {{"type", "number"}}},
                                    {"z", {{"type", "number"}}},
                                    {"uniform", {{"type", "number"}}}
                                }},
                                {"additionalProperties", false}
                            }}
                        }},
                        {"required", {"object_id"}},
                        {"additionalProperties", false}
                    }}
                }}
            }},
            {"required", {"transforms"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            if (const auto error = transforms_argument_error(params))
                return nlohmann::json{{"status", "error"}, {"message", *error}};
            const nlohmann::json transforms = params.at("transforms");
            return run_on_main_thread([transforms]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                // Every entry is read and checked before any is applied: the batch runs only when none
                // is rejected. Applying the good ones and rejecting the rest left a batch half done --
                // [{0, position}, {0, scale 0}] moved object 0, then reported only the error, and the
                // moved object was never re-homed onto the plate it stood on.
                const std::vector<TransformEntry> entries = read_transform_entries(transforms, model.objects.size());
                nlohmann::json rejected = nlohmann::json::array();
                for (size_t i = 0; i < entries.size(); ++i)
                    if (!entries[i].error.empty())
                        rejected.push_back({{"entry", i}, {"object_id", entries[i].object_id}, {"status", "error"},
                                            {"message", entries[i].error}});
                if (!rejected.empty())
                    return nlohmann::json{
                        {"status", "error"},
                        {"message", std::to_string(rejected.size()) + " of " + std::to_string(entries.size()) +
                                        " entries were rejected, so nothing was applied: fix them and send the batch again"},
                        {"results", rejected},
                        {"active_warnings", get_active_warnings_json(plater)}};

                std::set<int> moved; // object_ids an entry changed: only those re-home and lose their slice
                const double deg_to_rad = M_PI / 180.0;

                // One snapshot for the batch, taken before the first entry that changes something, so
                // undo steps back over the whole call and a batch that changes nothing leaves no empty
                // step behind.
                bool snapshot_taken = false;
                auto ensure_snapshot = [&plater, &snapshot_taken]() {
                    if (!snapshot_taken) {
                        plater->take_snapshot(_u8L("Transform Objects"));
                        snapshot_taken = true;
                    }
                };

                // Every branch below is the plate-frame version of what the single-object tool
                // applies, for the reasons spelled out there: ModelObject's translate/rotate/scale
                // all act on the volumes, beneath the instance transform, so on a rotated instance
                // each of them ran along an axis the caller never named.
                for (const TransformEntry& entry : entries) {
                    const int    object_id = entry.object_id;
                    const Vec3d& factors   = entry.scale;
                    ModelObject* obj       = model.objects[object_id];

                    // Position (absolute, unspecified axes preserved), then an incremental rotation,
                    // then the scale. An entry that asks for where the object already is changes
                    // nothing, and takes no undo step and no plate's slice with it. Everything comes
                    // from the entry as read_transform_entries read it: no JSON is read from here on.
                    const Vec3d       current_center = object_world_box(*obj).center();
                    const Vec3d       delta          = entry.position.value_or(current_center) - current_center;
                    const Transform3d world_rotation = Geometry::rotation_transform(entry.rotation * deg_to_rad);
                    const bool translates = !delta.isZero();
                    const bool turns      = !world_rotation.isApprox(Transform3d::Identity());
                    const bool scales     = !factors.isApprox(Vec3d::Ones());
                    if (!translates && !turns && !scales)
                        continue;

                    ensure_snapshot();
                    moved.insert(object_id);
                    if (translates)
                        obj->translate_instances(delta);

                    // A rotation or scale lands a resting object back on the bed, as rotate_object
                    // and scale_object do -- unless this entry states a Z, which is the caller's
                    // intent exactly as it is for move_object.
                    const bool explicit_z = entry.position.axis[2].has_value();
                    const auto transform  = explicit_z ? transform_instances_in_plate_frame : transform_instances_on_bed;
                    if (turns)
                        transform(*obj, world_rotation);
                    if (scales)
                        transform(*obj, Geometry::scale_transform(factors));

                    obj->invalidate_bounding_box();
                }

                // Single UI update for all transforms
                plater->update();

                // One result per entry, in order. Each transform applied above is one the single-object
                // tools also apply, so each owes the same plate re-homing, and each object is measured
                // against the plate it landed on rather than the one that happens to be selected. An
                // object named twice reports where it ended up in both.
                nlohmann::json results = nlohmann::json::array();
                for (size_t i = 0; i < entries.size(); ++i) {
                    const int     object_id = entries[i].object_id;
                    const Vec3d   center    = object_world_box(*model.objects[object_id]).center();
                    nlohmann::json entry = {
                        {"entry", i},
                        {"object_id", object_id},
                        {"status", "success"},
                        {"position", {{"x", center.x()}, {"y", center.y()}, {"z", center.z()}}}
                    };
                    rehome_and_report_placement(entry, object_id, moved.count(object_id) > 0);
                    results.push_back(entry);
                }

                nlohmann::json response = {
                    {"status", "success"},
                    {"results", results},
                    {"active_warnings", get_active_warnings_json(plater)}
                };
                return response;
            });
        }
    });

    // mirror_object - Mirror an object across an axis
    register_tool({
        "mirror_object",
        ToolCategory::Transforms,
        "Mirror an object across a plate axis",
        "Mirror an object across a plate axis, not the object's own: axis=z flips it top to bottom "
        "on the bed whatever its rotation. Mirroring is about the object's bounding-box centre, so "
        "it stays where it is, and a resting object stays on the bed (Z=0), as in the GUI. The "
        "response carries rotate_object's placement fields. With volume_id, that volume (a part or "
        "modifier) is mirrored about its own centre within the object, across the plate axis on instance 0.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"axis", {
                    {"type", "string"},
                    {"enum", {"x", "y", "z"}},
                    {"description", "Plate axis to mirror across: x, y, or z"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Mirror this volume (as get_object_info lists them) within the object instead of the whole object"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }},
                {"preview_views", {
                    {"type", "integer"},
                    {"description", "Views: 4 or 8 (default: 4)"}
                }},
                {"preview_resolution", {
                    {"type", "integer"},
                    {"description", "Resolution in pixels (default: 256)"}
                }}
            }},
            {"required", {"object_id", "axis"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            // Routed on the value given: a volume_id given as null or anything but a volume index is refused,
            // never read as the whole object.
            if (std::string volume_error; OrcaMCP::read_volume_id(params, volume_error) || !volume_error.empty())
                return volume_error.empty() ? OrcaMCP::transform_volume(params, OrcaMCP::VolumeTransformKind::mirror) : error_response(volume_error);
            int object_id = params["object_id"];
            std::string axis_str = params["axis"];
            bool include_preview = params.value("include_preview", false);
            int preview_views = params.value("preview_views", 4);
            int preview_resolution = params.value("preview_resolution", 256);
            return run_on_main_thread([object_id, axis_str,
                                       include_preview, preview_views, preview_resolution]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];

                Axis axis;
                if (axis_str == "x" || axis_str == "X") axis = Axis::X;
                else if (axis_str == "y" || axis_str == "Y") axis = Axis::Y;
                else if (axis_str == "z" || axis_str == "Z") axis = Axis::Z;
                else throw std::runtime_error("Invalid axis: " + axis_str);

                // Plate axis, not the object's own. ModelObject::mirror() flipped the *volumes*,
                // beneath the instance transform, so on a rotated instance "mirror z" reflected
                // across some other world plane -- and it reflected about the volume origin rather
                // than the object's centre, which is what moved an asymmetric object somewhere
                // else. A mirror is a scale of -1 on one axis, which is how the GUI expresses it
                // too (Selection::mirror).
                Vec3d mirror_factors = Vec3d::Ones();
                mirror_factors[axis]  = -1.0;

                plater->take_snapshot(_u8L("Mirror Object"));
                transform_instances_on_bed(*obj, Geometry::scale_transform(mirror_factors));

                // Notify UI of changes
                obj->invalidate_bounding_box();
                plater->update();

                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", object_id},
                    {"axis", axis_str},
                    {"active_warnings", get_active_warnings_json(plater)}
                };

                // A mirror about the object's centre keeps its bounding box, but a left-handed
                // instance re-homes and re-slices like any other change, and this tool reported no
                // placement at all before.
                rehome_and_report_placement(result, object_id, /*moved=*/true);

                // Add turntable preview if requested
                add_turntable_preview_if_requested(result, include_preview, preview_views, preview_resolution);

                return result;
            });
        }
    });

    // clone_object - Duplicate an object
    register_tool({
        "clone_object",
        ToolCategory::Transforms,
        "Copy an object as instances or objects",
        "Clone object. duplicate=true for independent copies. The copies are placed by an arrange of the "
        "destination plate, one undo step with the copies, and the answer comes once it has been applied (the arrange re-sorts "
        "the objects: the ids given are those after it, and object_id_changes lists every object whose object_id changed): objects lists every object on "
        "that plate with its placement. Past the bridge's cap the arrange is still running (status "
        "arrange_started, finished false; get_slicing_status's ui_job says when it has finished); refused, "
        "with nothing copied, while another job runs.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"count", {
                    {"type", "integer"},
                    {"description", "Number of copies, 1 or more (default: 1)"}
                }},
                {"duplicate", {
                    {"type", "boolean"},
                    {"description", "true=independent copies, false (default)=linked instances"}
                }},
                {"destination_plate", {
                    {"type", "integer"},
                    {"description", "Target plate. If omitted, uses current plate."}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            int count = params.value("count", 1);
            // Refused before anything runs: a count below 1 made no copy but still rearranged the plate.
            if (count < 1)
                return error_response("count must be 1 or more: the number of copies to make");
            bool duplicate = params.value("duplicate", false);
            const int  destination_plate        = params.value("destination_plate", -1);  // -1 means current plate
            const bool destination_was_explicit = params.contains("destination_plate");
            // -1 is the documented "current plate"; any other negative index is a caller mistake and
            // must not silently become "current plate" (same rule as set_object_filament's volume_id).
            if (destination_was_explicit && destination_plate < -1) {
                return nlohmann::json{{"status", "error"},
                                      {"message", "Invalid destination_plate " + std::to_string(destination_plate) +
                                                  ": use a 0-based plate index, or omit it (or pass -1) for the current plate"}};
            }
            bool include_preview = params.value("include_preview", false);
            // What the copies are, as the clone made them; answered once its arrange has been applied.
            nlohmann::json                result;
            std::shared_ptr<UiJobOutcome> outcome;
            std::vector<ObjectTransforms> scope;
            std::vector<ObjectID>         order; // before the arrange, which re-sorts the objects
            ObjectID                      source_id;
            std::vector<ObjectID>         new_ids;  // duplicates: the new objects
            const nlohmann::json refusal = run_on_main_thread([&]() -> nlohmann::json {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }
                // Before anything is copied: the copies are placed by an arrange, which cannot start now.
                if (!plater->get_ui_job_worker().is_idle())
                    return error_response(ui_job_busy_message("clone_object"));
                if (const auto refusal = arrange_refusal_now(*plater, "clone_object"))
                    return error_response(*refusal);

                // Determine source and destination plates
                PartPlateList& plate_list = plater->get_partplate_list();
                int current_plate = plate_list.get_curr_plate_index();
                int source_plate = plate_list.find_instance_belongs(object_id, 0);
                if (source_plate < 0) {
                    source_plate = current_plate;  // Fallback to current plate
                }
                // Default to current plate when destination_plate not specified
                int actual_destination = (destination_plate >= 0) ? destination_plate : current_plate;

                if (actual_destination != current_plate) {
                    int plate_count = plate_list.get_plate_count();
                    if (actual_destination >= plate_count) {
                        throw std::runtime_error("Invalid destination_plate: " + std::to_string(actual_destination) +
                                                 " (only " + std::to_string(plate_count) + " plates exist)");
                    }
                    // Select destination plate before cloning; selecting is not an edit of its own.
                    Plater::SuppressSnapshots not_an_edit(plater);
                    plater->select_plate(actual_destination);
                }

                // One undo step for the copies and the arrange that places them, taken before either: the
                // arrange's own step came after the copies, so undo took back only the arrange.
                plater->take_snapshot("Selection-clone");
                ModelObject* obj = model.objects[object_id];
                source_id        = obj->id();

                if (duplicate) {
                    // Create independent copies - each gets its own object_id
                    std::vector<int> new_object_ids;

                    // Calculate position offset if cloning to a different plate
                    Vec3d position_offset(0, 0, 0);
                    if (actual_destination != source_plate) {
                        Vec3d source_origin = plate_list.get_plate(source_plate)->get_origin();
                        Vec3d dest_origin = plate_list.get_plate(actual_destination)->get_origin();
                        position_offset = dest_origin - source_origin;
                    }

                    for (int i = 0; i < count; ++i) {
                        ModelObject* new_obj = model.add_object(*obj);
                        new_obj->name = obj->name;  // Keep the same name

                        // Offset the new object's instances to the destination plate
                        if (position_offset.norm() > 0) {
                            for (ModelInstance* inst : new_obj->instances) {
                                Vec3d current_offset = inst->get_offset();
                                inst->set_offset(current_offset + position_offset);
                            }
                        }

                        int new_id = static_cast<int>(model.objects.size()) - 1;
                        new_object_ids.push_back(new_id);
                        new_ids.push_back(new_obj->id());

                        // Register with GUI object list
                        wxGetApp().obj_list()->add_object_to_list(new_id, false, true, false);
                    }

                    // Update UI
                    plater->update();

                    // Arrange to place the new objects on the destination plate
                    scope   = current_plate_objects(*plater);
                    order   = object_order(model);
                    outcome = start_ui_job(*plater, UiJobKind::arrange, Job::PREPARE_STATE_MENU, /*take_snapshot=*/false);

                    // Build enhanced response with clear metadata
                    result = {
                        {"status", "success"},
                        {"source_object_id", object_id},
                        {"source_plate", source_plate},
                        {"destination_plate", actual_destination},
                        {"current_plate_at_call", current_plate},
                        {"destination_mode", destination_was_explicit ? "explicit" : "defaulted_to_current"},
                        {"copies_created", count},
                        {"new_object_ids", new_object_ids},
                        {"mode", "duplicate"},
                        {"total_objects", model.objects.size()}
                    };
                    // Add note if source and destination are the same
                    if (source_plate == actual_destination) {
                        result["note"] = "Clones created on same plate as source (plate " + std::to_string(source_plate) + ")";
                    }
                } else {
                    // Create instances (share transforms) - original behavior
                    plater->select_all();
                    plater->deselect_all();

                    // Calculate position offset if cloning to a different plate
                    Vec3d position_offset(0, 0, 0);
                    if (actual_destination != source_plate) {
                        Vec3d source_origin = plate_list.get_plate(source_plate)->get_origin();
                        Vec3d dest_origin = plate_list.get_plate(actual_destination)->get_origin();
                        position_offset = dest_origin - source_origin;
                    }

                    size_t original_instance_count = obj->instances.size();
                    for (int i = 0; i < count; ++i) {
                        obj->add_instance(*obj->instances.back());

                        // Offset the new instance to the destination plate
                        if (position_offset.norm() > 0) {
                            ModelInstance* new_inst = obj->instances.back();
                            Vec3d current_offset = new_inst->get_offset();
                            new_inst->set_offset(current_offset + position_offset);
                        }
                    }

                    // Notify plate list about new instances
                    if (position_offset.norm() > 0) {
                        for (size_t i = original_instance_count; i < obj->instances.size(); ++i) {
                            plate_list.notify_instance_update(object_id, static_cast<int>(i), true);
                        }
                    }

                    // Arrange to place the new instances on the destination plate
                    scope   = current_plate_objects(*plater);
                    order   = object_order(model);
                    outcome = start_ui_job(*plater, UiJobKind::arrange, Job::PREPARE_STATE_MENU, /*take_snapshot=*/false);

                    // Build enhanced response with clear metadata
                    result = {
                        {"status", "success"},
                        {"object_id", object_id},
                        {"source_plate", source_plate},
                        {"destination_plate", actual_destination},
                        {"current_plate_at_call", current_plate},
                        {"destination_mode", destination_was_explicit ? "explicit" : "defaulted_to_current"},
                        {"copies_created", count},
                        {"total_instances", obj->instances.size()},
                        {"mode", "instance"}
                    };
                    // Add note if source and destination are the same
                    if (source_plate == actual_destination) {
                        result["note"] = "Instances created on same plate as source (plate " + std::to_string(source_plate) + ")";
                    }
                }

                return nullptr;
            });
            if (!refusal.is_null())
                return refusal;
            return answer_after_ui_job(*outcome, [result, scope, order, source_id, new_ids, include_preview]() -> nlohmann::json {
                nlohmann::json answer = result;
                // The indices after the arrange, which re-sorts the objects.
                const Model& model = wxGetApp().plater()->model();
                answer[answer.contains("source_object_id") ? "source_object_id" : "object_id"] = object_index_of(model, source_id);
                if (answer.contains("new_object_ids")) {
                    nlohmann::json ids = nlohmann::json::array();
                    for (const ObjectID& id : new_ids)
                        ids.push_back(object_index_of(model, id));
                    answer["new_object_ids"] = ids;
                }
                nlohmann::json objects = nlohmann::json::array();
                for (const ObjectTransforms& before : scope)
                    objects.push_back(placement_after_job(before));
                answer["objects"]           = objects;
                answer["object_id_changes"] = object_id_changes(order, wxGetApp().plater()->model());
                answer["active_warnings"] = get_active_warnings_json(wxGetApp().plater());
                if (include_preview) {
                    add_turntable_preview_if_requested(answer, true);
                    answer["preview_hint"] = "Check the preview image to see the cloned object(s) and their arrangement on the plate.";
                }
                return answer;
            });
        }
    });

    // get_object_info - Get lightweight info about a single object
    register_tool({
        "get_object_info",
        ToolCategory::Models,
        "One object's transform, volumes, slots",
        "One object's position, rotation, scale and bounding box, every volume (part, modifier, negative "
        "volume, support blocker) with its type, filament, and bounding_box and position in plate mm on instance 0, and its texture state (model_uv; texture_layers, the layer count on the part that owns the stack; texture_paint_layers, the slots whose mask holds paint; the object also has texture_layers, needs_bake and model_uv), and, as rotate_object reports them, the placement fields: instance_placement (each instance's plate and whether it is inside it), plate_index (instance 0's plate), plate_indices and on_bed (every instance inside its own plate).",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            return run_on_main_thread([object_id]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];

                // Get bounding box (used for position and size)
                BoundingBoxf3 bbox = object_world_box(*obj);
                Vec3d center = bbox.center();
                Vec3d size = bbox.size();

                nlohmann::json result = {
                    {"status", "success"},
                    {"object_id", object_id},
                    {"name", obj->name},
                    {"instance_count", static_cast<int>(obj->instances.size())},
                    {"position", {{"x", center.x()}, {"y", center.y()}, {"z", center.z()}}},
                    {"bounding_box", {
                        {"size_x", size.x()},
                        {"size_y", size.y()},
                        {"size_z", size.z()},
                        {"min", {{"x", bbox.min.x()}, {"y", bbox.min.y()}, {"z", bbox.min.z()}}},
                        {"max", {{"x", bbox.max.x()}, {"y", bbox.max.y()}, {"z", bbox.max.z()}}}
                    }}
                };

                // Add transform info from first instance
                if (!obj->instances.empty()) {
                    auto* inst = obj->instances[0];
                    Vec3d rotation = inst->get_rotation();
                    Vec3d scale = inst->get_scaling_factor();

                    result["rotation_degrees"] = {
                        {"x", Geometry::rad2deg(rotation.x())},
                        {"y", Geometry::rad2deg(rotation.y())},
                        {"z", Geometry::rad2deg(rotation.z())}
                    };
                    result["scale"] = {
                        {"x", scale.x()},
                        {"y", scale.y()},
                        {"z", scale.z()}
                    };
                }

                // Which plate this object is on, and whether it fits that plate. This used to test
                // against whichever plate happened to be selected, so asking about an object on
                // plate 4 while plate 1 was selected reported it off the bed -- and get_server_info
                // tells agents to read on_bed to verify placement.
                report_placement(result, object_id);

                // Every volume, not just the printable parts get_object_components lists:
                // modifiers carry a filament too, and one pinned to another slot keeps the plate
                // multi-filament however the object is set. own_filament is null when the
                // volume inherits the object's; effective_filament is what prints.
                // Each with its box and position on instance 0, which move_object and friends take with volume_id.
                result["volumes"]        = OrcaMCP::volume_rows_json(*obj, /*with_paint_coverage=*/true);
                result["filament"]       = obj->config.has("extruder") ? obj->config.extruder() : 1;
                result["filaments_used"] = OrcaMCP::effective_object_filaments(*obj);
                result.update(OrcaMCP::texture_object_fields(*obj));

                return result;
            });
        }
    });

    // rename_object - Rename an object, or one of its volumes (OrcaMCPPartTools.cpp)
    register_tool({
        "rename_object",
        ToolCategory::Models,
        "Rename an object or one of its parts",
        "Rename an object, or with volume_id one of its volumes, as the object list's Rename does: the "
        "name of a one-part object's part follows the object's. Refused empty, or with a character the "
        "list refuses (<>:/\\|?*\"). changed: false for the name it already has: no undo step.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"new_name", {
                    {"type", "string"},
                    {"description", "New name"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Rename this volume (as get_object_info lists them) instead of the object"}
                }}
            }},
            {"required", {"object_id", "new_name"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json { return OrcaMCP::rename_in_object_list(params); }
    });

    // delete_object - Remove an object, or one of its volumes, as the object list's Delete does
    // (OrcaMCPPartTools.cpp)
    register_tool({
        "delete_object",
        ToolCategory::Transforms,
        "Remove an object, a part or an instance",
        "Remove an object from the scene, or with volume_id one of its volumes (a part, modifier, negative "
        "or support volume), or with instance_id one of its instances (linked copies), as the object list's "
        "Delete does, in one undo step. Objects after a deleted one move down by one, and so do instances "
        "after a deleted instance; an object's only instance is the object (delete it without instance_id). "
        "Deleting a piece of a cut ends the cut's link for its other pieces "
        "(cut_info_invalidated_for). An object's last solid part is not deleted on its own (delete the "
        "object), nor a cut object's solid part until invalidate_cut_info. When deleting a volume leaves "
        "one, its settings move to the object (settings_moved_to_object), as the list does. An open toolbar "
        "tool is closed first (closed_toolbar_tool). Refused while an arrange, orient or bed fill runs.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"volume_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Delete this volume (as get_object_info lists them) instead of the object"}
                }},
                {"instance_id", {
                    {"type", "integer"},
                    {"minimum", 0},
                    {"description", "Delete this instance (as get_object_info's instance_placement lists them) instead of the "
                                    "object; not with volume_id"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json { return OrcaMCP::delete_in_object_list(params); }
    });

    // set_object_printable - Toggle whether an object is included when slicing
    register_tool({
        "set_object_printable",
        ToolCategory::Models,
        "Include or skip an object when slicing",
        "Mark an object printable (included when slicing) or unprintable (skipped). "
        "Useful for excluding specific objects from a print without removing them from the scene. "
        "changed: false when every instance already was: no undo step, and the plates keep their slice.",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"printable", {
                    {"type", "boolean"},
                    {"description", "true to include in slicing, false to skip"}
                }}
            }},
            {"required", {"object_id", "printable"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            bool printable = params["printable"];
            return run_on_main_thread([object_id, printable]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* object = model.objects[object_id];
                // Every instance already so: nothing to snapshot (it would drop the redo stack), and no
                // plate loses its slice result.
                const bool changed = printable_changes(*object, printable);
                if (changed) {
                    std::string snapshot_text = (boost::format("%1% \"%2%\"") %
                        (printable ? "Set Object Printable" : "Set Object Unprintable") %
                        object->name).str();
                    plater->take_snapshot(snapshot_text);

                    for (auto* inst : object->instances)
                        inst->printable = printable;

                    wxGetApp().obj_list()->update_printable_state(object_id, 0);
                    // The 3D view's canvas, as the object list uses (GUI_ObjectList.cpp): canvas3D() is
                    // whichever canvas is showing, and the Preview canvas holds no model volumes, so from
                    // the Preview tab the 3D view -- and every render drawn from it -- kept the old state.
                    plater->get_view3D_canvas3D()->update_instance_printable_state_for_object(static_cast<size_t>(object_id));
                    mark_object_plates_unsliced(plater->get_partplate_list(), object_id);
                    plater->update();
                }

                return nlohmann::json{
                    {"status", "success"},
                    {"object_id", object_id},
                    {"object_name", object->name},
                    {"printable", printable},
                    {"changed", changed},
                    {"active_warnings", get_active_warnings_json(plater)}
                };
            });
        }
    });

    // flatten_object - Lay object flat on its best face
    register_tool({
        "flatten_object",
        ToolCategory::Transforms,
        "Lay an object flat on its best face",
        "Orient one object to lay flat on its best face for printing, the way the GUI's Orient does for a "
        "selection: the object replaces the current selection and is turned, and no other object moves. "
        "An object with an instance on a locked plate is refused. Answered once the orient has been "
        "applied, with the object's placement as rotate_object reports it; the orient runs in the "
        "background while this waits, up to the bridge's cap (15 s below ORCAMCP_TIMEOUT). Still running "
        "then: status orient_started with finished false, and get_slicing_status's ui_job says when it "
        "has finished. status cancelled when the app cancelled it (nothing moved).",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }},
                {"preview_views", {
                    {"type", "integer"},
                    {"description", "Views: 4 or 8 (default: 4)"}
                }},
                {"preview_resolution", {
                    {"type", "integer"},
                    {"description", "Resolution in pixels (default: 256)"}
                }}
            }},
            {"required", {"object_id"}}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            bool include_preview = params.value("include_preview", false);
            int preview_views = params.value("preview_views", 4);
            int preview_resolution = params.value("preview_resolution", 256);
            std::shared_ptr<UiJobOutcome> outcome;
            ObjectTransforms              before;
            const nlohmann::json refusal = run_on_main_thread([&]() -> nlohmann::json {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                const ModelObject* object = model.objects[object_id];
                PartPlateList&     plates = plater->get_partplate_list();
                // The orient job does not turn an instance on a locked plate, but moves it with the rest.
                std::vector<int> on_locked_plates;
                for (size_t i = 0; i < object->instances.size(); ++i) {
                    const int plate = plates.find_instance(object_id, int(i));
                    if (plate >= 0 && plate < plates.get_plate_count() && plates.is_locked(plate))
                        on_locked_plates.push_back(int(i));
                }
                if (const auto refusal = flatten_refusal(object_id, object->printable, object->instances.size(),
                                                         on_locked_plates, !plater->get_ui_job_worker().is_idle()))
                    return error_response(*refusal);

                // This object alone: the orient job orients the selection (PREPARE_STATE_DEFAULT), as the
                // toolbar's Orient does. PREPARE_STATE_MENU is the whole current plate, which is what this
                // used to orient. The selection is made in the 3D view, brought up to date first: a view
                // that postponed its reload while hidden has no volumes for an object it has not caught up
                // with, and would select nothing.
                bool        view_current = false;
                GLCanvas3D* view         = OrcaMCPPlateUtils::SceneCanvas(view_current);
                if (view == nullptr)
                    return error_response("the 3D view is not available, so nothing can be selected to orient");
                {
                    // Selecting it is not an edit: otherwise an undo step of its own, before Orient's.
                    Plater::SuppressSnapshots selection_is_not_an_edit(plater);
                    view->get_selection().add_object(unsigned(object_id), /*as_single_selection=*/true);
                    wxGetApp().obj_list()->update_selections();
                }
                // Never started on anything but exactly this object: on an empty selection the job
                // orients every object.
                if (const auto refusal = flatten_selection_refusal(object_id, object->instances.size(),
                                                                   view->get_selection().get_content()))
                    return error_response(*refusal);
                before  = transforms_of(*object);
                outcome = start_ui_job(*plater, UiJobKind::orient, Job::PREPARE_STATE_DEFAULT);
                return nullptr;
            });
            if (!refusal.is_null())
                return refusal;
            // Answered once the orient has been applied, with the object as rotate_object reports it.
            return answer_after_ui_job(*outcome, [before, include_preview, preview_views, preview_resolution]() -> nlohmann::json {
                nlohmann::json result = placement_after_job(before);
                result["status"]          = "success";
                result["active_warnings"] = get_active_warnings_json(wxGetApp().plater());
                add_turntable_preview_if_requested(result, include_preview, preview_views, preview_resolution);
                return result;
            });
        }
    });

    // ==================== OBJECT CUTTING ====================

    // cut_object - Cut an object at a specified Z height
    register_tool({
        "cut_object",
        ToolCategory::Transforms,
        "Cut an object at a Z height",
        "Cut object at a Z height measured in plate mm (height above the bed), the same frame "
        "get_object_info reports -- the object's own rotation is accounted for. keep: below, above, "
        "or both. The app's own cut: the pieces are the last objects afterwards (new_object_ids), each on "
        "the plate, and the original's index is free, so every object after it moves down by one. One undo "
        "step. Refused while an arrange, orient or bed fill runs; an open toolbar tool is closed first "
        "(closed_toolbar_tool).",
        {
            {"type", "object"},
            {"properties", {
                {"object_id", {
                    {"type", "integer"},
                    {"description", "Object index (0-based)"}
                }},
                {"z_height", {
                    {"type", "number"},
                    {"description", "Cut height in plate mm, measured from the bed"}
                }},
                {"keep", {
                    {"type", "string"},
                    {"enum", k_cut_keep_values},
                    {"description", "below (default), above, or both"}
                }},
                {"include_preview", {
                    {"type", "boolean"},
                    {"description", "Return turntable preview path"}
                }}
            }},
            {"required", nlohmann::json::array({"object_id", "z_height"})}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            int object_id = params["object_id"];
            double z_height = 0.0;
            if (!parse_double_param(params["z_height"], z_height))
                return nlohmann::json{{"status", "error"},
                                      {"message", "z_height must be a finite number, in plate millimetres"}};
            std::string keep = params.value("keep", "below");
            // Anything else used to be cut as below.
            if (const auto refusal = not_one_of("keep", k_cut_keep_values, keep))
                return error_response(*refusal);
            bool include_preview = params.value("include_preview", false);
            return run_on_main_thread([object_id, z_height, keep, include_preview]() {
                Plater* plater = wxGetApp().plater();
                Model& model = plater->model();

                if (object_id < 0 || object_id >= static_cast<int>(model.objects.size())) {
                    throw std::runtime_error("Invalid object_id: " + std::to_string(object_id));
                }

                ModelObject* obj = model.objects[object_id];

                // An arrange or orient finalizes through the instances it started on: the cut deletes this object
                // (apply_cut_object_to_model, which cancels no job), so it waits until the job is done.
                if (const auto refusal = OrcaMCP::edit_job_refusal(!plater->get_ui_job_worker().is_idle(), "cut_object"))
                    return error_response(*refusal);
                // An open toolbar tool (gizmo) is closed first, as for every object edit.
                const std::string closed_tool = close_open_toolbar_tool(*plater);
                if (!closed_tool.empty() && toolbar_tool_open(*plater))
                    return with_closed_tool(error_response("The toolbar tool " + closed_tool + " is open in the app and did not close, so nothing was cut"),
                                            closed_tool);

                // Set attributes based on what to keep
                // PlaceOnCut flips the piece so the cut face becomes the new bottom
                // - "below": keep lower part, no flip needed (already on bed)
                // - "above": keep upper part, flip so cut face is down (printable)
                // - "both": keep both, flip both so cut faces are down (both printable)
                ModelObjectCutAttributes attributes;
                if (keep == "above") {
                    attributes = ModelObjectCutAttribute::KeepUpper | ModelObjectCutAttribute::PlaceOnCutUpper;
                } else if (keep == "both") {
                    attributes = ModelObjectCutAttribute::KeepUpper | ModelObjectCutAttribute::KeepLower |
                                 ModelObjectCutAttribute::PlaceOnCutUpper | ModelObjectCutAttribute::PlaceOnCutLower;
                } else { // below (default)
                    attributes = ModelObjectCutAttribute::KeepLower;  // No flip - bottom already on bed
                }

                // The app's own horizontal cut, as Plater::cut_horizontal makes it (a plane at z_height in plate mm on
                // instance 0: Cut brings each mesh into the plane's frame with the instance's rotation and scale
                // applied, so a rotated instance needs nothing more), and its result put in as the cut gizmo puts it
                // (Plater::apply_cut_object_to_model): the object list lists the pieces and the plates hold them. The
                // pieces used to be added to the model alone -- on no plate, missing from the object list -- and with
                // no undo step, so undo after a cut undid the call before it too. The gizmo's undo step.
                const std::string  original_name  = obj->name;
                const size_t       objects_before = model.objects.size();
                const TextureState texture_before = texture_state_of(*obj);
                {
                    Plater::TakeSnapshot snapshot(plater, _u8L("Cut by Plane"));
                    const Vec3d            instance_offset = obj->instances[0]->get_offset();
                    Cut                    cut(obj, 0, Geometry::translation_transform(z_height * Vec3d::UnitZ() - instance_offset), attributes);
                    const ModelObjectPtrs& new_objects = cut.perform_with_plane();
                    plater->apply_cut_object_to_model(size_t(object_id), new_objects);
                }
                // The original's index is free and the pieces are the last objects.
                const size_t new_objects_count = model.objects.size() + 1 - objects_before;
                std::vector<int> new_object_ids;
                for (size_t i = objects_before - 1; i < model.objects.size(); ++i)
                    new_object_ids.push_back(int(i));

                nlohmann::json result = {
                    {"status", "success"},
                    {"original_object", original_name},
                    {"z_height", z_height},
                    {"kept", keep},
                    {"new_objects_count", new_objects_count},
                    {"new_object_ids", new_object_ids},
                    {"active_warnings", get_active_warnings_json(plater)}
                };

                // The pieces are new meshes: the texture paint and layers of the original that they lack.
                std::vector<const ModelObject*> pieces;
                for (int id : new_object_ids)
                    pieces.push_back(model.objects[size_t(id)]);
                if (!pieces.empty())
                    add_texture_changes(result, texture_changes_json(texture_before, pieces, nullptr), new_object_ids.front(),
                                        "the object was cut into new meshes, and texture paint is not carried across",
                                        "object " + std::to_string(object_id) + " (before the cut)");

                // Add turntable preview if requested
                add_turntable_preview_if_requested(result, include_preview);

                return with_closed_tool(std::move(result), closed_tool);
            });
        }
    });

    // ==================== G-CODE VIEW TYPE ====================

    // set_gcode_view_type - Set the G-code preview visualization mode
    register_tool({
        "set_gcode_view_type",
        ToolCategory::Visualization,
        "Choose the G-code preview color mode",
        "Set G-code preview visualization mode. Requires sliced G-code. "
        "Available types: feature_type, speed, actual_speed, fan_speed, temperature, "
        "flow, actual_flow, layer_height, line_width, layer_time, layer_time_log, "
        "pressure_advance, acceleration, jerk, tool, filament. This changes only what the app's own "
        "Preview tab shows, which no MCP image draws: to see a sliced layer's toolpaths, use "
        "render_plate_view's layer_view.",
        {
            {"type", "object"},
            {"properties", {
                {"view_type", {
                    {"type", "string"},
                    {"enum", nlohmann::json::array({
                        "feature_type", "speed", "actual_speed", "fan_speed",
                        "temperature", "flow", "actual_flow", "layer_height",
                        "line_width", "layer_time", "layer_time_log",
                        "pressure_advance", "acceleration", "jerk",
                        "tool", "filament"
                    })},
                    {"description", "Visualization mode for G-code preview"}
                }}
            }},
            {"required", nlohmann::json::array({"view_type"})}
        },
        [](const nlohmann::json& params) -> nlohmann::json {
            std::string view_type_str = params["view_type"];
            return run_on_main_thread([view_type_str]() {
                Plater* plater = wxGetApp().plater();
                GLCanvas3D* canvas = plater->get_preview_canvas3D();
                if (!canvas)
                    throw std::runtime_error("Preview canvas not available");

                GCodeViewer& viewer = canvas->get_gcode_viewer();

                // Map string to EViewType
                static const std::map<std::string, libvgcode::EViewType> type_map = {
                    {"feature_type",     libvgcode::EViewType::FeatureType},
                    {"speed",            libvgcode::EViewType::Speed},
                    {"actual_speed",     libvgcode::EViewType::ActualSpeed},
                    {"fan_speed",        libvgcode::EViewType::FanSpeed},
                    {"temperature",      libvgcode::EViewType::Temperature},
                    {"flow",             libvgcode::EViewType::VolumetricFlowRate},
                    {"actual_flow",      libvgcode::EViewType::ActualVolumetricFlowRate},
                    {"layer_height",     libvgcode::EViewType::Height},
                    {"line_width",       libvgcode::EViewType::Width},
                    {"layer_time",       libvgcode::EViewType::LayerTimeLinear},
                    {"layer_time_log",   libvgcode::EViewType::LayerTimeLogarithmic},
                    {"pressure_advance", libvgcode::EViewType::PressureAdvance},
                    {"acceleration",     libvgcode::EViewType::Acceleration},
                    {"jerk",             libvgcode::EViewType::Jerk},
                    {"tool",             libvgcode::EViewType::Tool},
                    {"filament",         libvgcode::EViewType::ColorPrint},
                };

                auto it = type_map.find(view_type_str);
                if (it == type_map.end())
                    throw std::runtime_error("Unknown view type: " + view_type_str);

                viewer.set_view_type(it->second);
                canvas->set_as_dirty();
                canvas->request_extra_frame();

                return nlohmann::json{
                    {"status", "success"},
                    {"view_type", view_type_str},
                    {"active_warnings", get_active_warnings_json(plater)}
                };
            });
        }
    });

    register_filament_tools();
    register_printer_tools();
    register_paint_tools();
    register_texture_tools();
    register_texture_bake_tools();
    register_mesh_tools();
    register_mesh_boolean_tools();
    register_preference_tools();
    register_part_tools();
    register_arrange_tools();
    register_plate_tools();
    register_export_tools();
    register_layer_gcode_tools();
    register_view_tools();
    register_source_file_tools();
    register_bridge_tools();

    BOOST_LOG_TRIVIAL(info) << "OrcaMCPServer: Registered " << s_tools.size() << " tools";
}

void OrcaMCPServer::register_bridge_tool(ToolDefinition tool)
{
    tool.bridge_only = true;
    register_tool(tool);
}

// Tools orcamcp-bridge.py answers itself, because the app cannot. They are declared here so their
// text lives with every other tool's, and reach the bridge through scripts/orcamcp_tools.json; the
// bridge's BRIDGE_HANDLERS table maps each name to its Python handler.
void OrcaMCPServer::register_bridge_tools()
{
    // start_orca - launch the app. It is the bridge's entry point while the app is not running.
    register_bridge_tool({
        "start_orca",
        ToolCategory::Info,
        "Launch OrcaMCP and wait until it is up",
        "Start the OrcaMCP application and wait until it is ready; this session's calls then go to it. It "
        "launches the installed app, or ORCAMCP_APP_PATH, never a build in a source folder. When the "
        "instance this session uses runs, or exactly one runs and none is chosen yet (with ORCAMCP_PORT set: "
        "the one on that port), it launches nothing and answers already_running. When several run and none is chosen, it launches nothing and lists "
        "them: choose one with select_instance. new_instance: true always launches another window. The "
        "answer names the instance: its pid, port, program, data folder and open project.",
        {
            {"type", "object"},
            {"properties", {
                {"new_instance", {
                    {"type", "boolean"},
                    {"description", "Launch another OrcaMCP window even when one runs (default false). "
                                    "This session then uses the new one."}
                }}
            }}
        }
    });

    // list_instances / select_instance - several OrcaMCP windows can run at once, each with its MCP server
    // on its own port (OrcaMCPPortChoice.hpp). The bridge finds them in the instance registry
    // (OrcaMCPInstanceRegistry.hpp) and sends every call to the one it chose.
    register_bridge_tool({
        "list_instances",
        ToolCategory::Info,
        "List the running OrcaMCP windows",
        "List every running OrcaMCP window (instance): its pid, port, version, program and data folder, "
        "the project it has open (name, path, unsaved changes), whether it is busy, and which one this "
        "session's calls go to (selected). Several can run at once, each on its own port from 13618 to "
        "13627. An OrcaMCP older than 2.5.0.6 is listed as legacy: it tells neither its pid nor its project. "
        "Instances that share a data folder are marked, since the settings either one saves can overwrite "
        "the other's. Switch with select_instance.",
        {
            {"type", "object"},
            {"properties", nlohmann::json::object()}
        }
    });

    register_bridge_tool({
        "select_instance",
        ToolCategory::Info,
        "Choose which OrcaMCP window to drive",
        "Send this session's calls to one running OrcaMCP window, chosen by exactly one of pid, port or "
        "project (its open project's name or full path, as list_instances shows them). It answers with the "
        "instance, confirmed by its identity, and the one used before. A call that would reach any other "
        "instance is refused unrun. When the chosen window's build has other tools, tool_list_changed is "
        "true and the client reloads the tool list.",
        {
            {"type", "object"},
            {"properties", {
                {"pid", {{"type", "integer"}, {"description", "The instance's process id."}}},
                {"port", {{"type", "integer"}, {"description", "The port its MCP server listens on."}}},
                {"project", {{"type", "string"},
                             {"description", "Its open project's name (any case) or full path. Refused when "
                                             "several instances match."}}}
            }}
        }
    });

    // wait_for_slice - the bridge polls get_slicing_status, so an agent whose harness blocks sleep
    // does not have to. Bridge-side because the app serves one request at a time (HttpServer.cpp):
    // a wait inside it would stall every other call for as long as the slice runs.
    register_bridge_tool({
        "wait_for_slice",
        ToolCategory::Slicing,
        "Wait for the running slice to finish",
        "Wait until the running slice is over, instead of polling get_slicing_status: call it after "
        "slice_all. It returns when the run ends, or after timeout_s. outcome is done (every plate the "
        "run asked for has a result, empty plates aside: those are skipped), ended_early, cancelled "
        "(cancel_slice, or the app's Cancel) or incomplete "
        "(slicing_status.slice_run.message says which plates and why), not_slicing (nothing was running "
        "and the selected plate has no result), "
        "timed_out (still slicing: call it again), or app_gone (the app quit or crashed during the wait). "
        "slicing_status is get_slicing_status's final "
        "answer, with each plate's percent and gcode_check. The wait is capped 15 s below "
        "ORCAMCP_TIMEOUT (105 s at the default 120 s), or a quarter below it when that is less, "
        "because the bridge answers nothing "
        "else while it waits; timeout_cap_s reports the cap applied. Under an ORCAMCP_TIMEOUT of 2 s "
        "there is no room to wait, and the call is refused.",
        {
            {"type", "object"},
            {"properties", {
                {"timeout_s", {
                    {"type", "number"},
                    {"minimum", 1},
                    {"description", "Longest wait in seconds. Default and ceiling: the cap (15 s below "
                                    "ORCAMCP_TIMEOUT, 105 s by default). A longer value is capped, and the "
                                    "response says so with timeout_capped."}
                }}
            }}
        }
    });
}

namespace OrcaMCP {

void record_selected_plate_slice_run(PartPlateList& plate_list)
{
    s_slice_all_restore_print_index = -1;
    record_slice_run(plate_list, /*every_plate=*/false, plate_list.get_curr_plate_index());
}

void apply_pending_settings(Plater& plater, const McpDialogSuppressionGuard& guard)
{
    apply_pending_update(guard, pipeline_state(plater, plater.get_partplate_list().get_plate_count()),
                         plater.is_background_process_update_scheduled(), [&plater] { plater.apply_pending_background_update(); });
}

void make_plate_current(Plater& plater, int plate_index)
{
    if (plater.get_partplate_list().get_curr_plate_index() == plate_index)
        return;
    Plater::SuppressSnapshots not_an_edit(&plater);
    plater.select_plate(plate_index);
}

} // namespace OrcaMCP

}} // namespace Slic3r::GUI
