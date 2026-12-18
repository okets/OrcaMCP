#ifndef slic3r_OrcaMCPServer_hpp_
#define slic3r_OrcaMCPServer_hpp_

#include <string>
#include <map>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>
#include "nlohmann/json.hpp"
#include "slic3r/GUI/HttpServer.hpp"
#include "OrcaMCPJsonRpcError.hpp"

namespace Slic3r { namespace GUI {

// Runs a piece of start-up work at most once. A failure of any kind -- not only a std::exception --
// is caught and remembered, so a later call returns the same reason at once instead of redoing, and
// re-failing, the work.
class RunOnce
{
public:
    // Empty once the work has succeeded, now or before; otherwise why it failed.
    std::string run(const std::function<void()>& work);

private:
    bool        m_ran = false;
    std::string m_failure;
};

/**
 * MCP (Model Context Protocol) Server for OrcaSlicer
 *
 * Implements the MCP protocol over HTTP for Claude Code integration.
 * Exposes slicer functionality as MCP tools.
 *
 * The tool registry below is the one source of every tool's text: tools/list, get_server_info's
 * catalogue and the bridge's list (scripts/orcamcp_tools.json, checked against the registry by
 * tests/slic3rutils/test_mcp_tool_list.cpp) are all generated from it.
 */
class OrcaMCPServer
{
public:
    // Tool handler function type
    using ToolHandler = std::function<nlohmann::json(const nlohmann::json& params)>;

    // The categories of CLAUDE.md's tool table, in the order get_server_info lists them.
    enum class ToolCategory {
        Scene,
        Models,
        Transforms,
        Plates,
        Config,
        PerObject,
        LayerRanges,
        FilamentsColour,
        Painting,
        TextureDisplacement,
        Slicing,
        Visualization,
        Printers,
        Adaptive,
        History,
        Info,
    };
    static const std::vector<ToolCategory>& all_tool_categories();
    static const char*                      tool_category_name(ToolCategory category);

    // Tool definition structure. The category comes straight after the name, so a registration
    // written without one puts its description where the enum goes and does not compile.
    struct ToolDefinition {
        std::string name;
        ToolCategory category;
        std::string summary;          // get_server_info's catalogue line: one line, at most 40 characters
        std::string description;
        nlohmann::json input_schema;  // JSON Schema for parameters
        ToolHandler handler;          // empty for a bridge-only tool: the app never runs it
        bool bridge_only = false;     // served by orcamcp-bridge.py, never by tools/list or tools/call
    };
    static constexpr size_t max_summary_length = 40;

    // Initialize the MCP server and register all tools, once. Empty on success; otherwise why it
    // failed, and the same reason on every later call without trying again (see RunOnce).
    static std::string init();

    // The app is quitting: refuse every later tool call (JSON-RPC -32002), release the one that is
    // waiting for the main thread, and make every network call made for a request give up. The main
    // frame's close handler calls this as soon as the close can no longer be vetoed, and
    // GUI_App::stop_http_server() again before it joins the server's thread. Idempotent.
    static void shut_down();

    // Called on the main thread from inside a tool call's work (the work pumped the event loop into
    // it): keeps `task` until the work has returned, and returns true; otherwise returns false. The
    // main frame's close handler defers itself so, and never tears the GUI down under a tool call.
    static bool defer_until_tool_call_returns(std::function<void()> task);

    // Handle incoming HTTP requests for MCP endpoint. Of the request's headers it reads Accept (a GET that asks
    // for an event stream is refused, OrcaMCPTransport.hpp) and MCP-Protocol-Version (OrcaMCPProtocolVersions.hpp).
    static std::shared_ptr<HttpServer::Response> handle_request(
        const std::string& method,
        const std::string& url,
        const std::string& body,
        const http_headers& headers);

    // Register a tool with the MCP server. Throws std::logic_error for a name that is already
    // registered, or an app tool with no handler.
    static void register_tool(const ToolDefinition& tool);

    // Every registered tool, bridge-only ones included, keyed by name. Registers them first if
    // nothing has yet; unlike init() it has no other side effect, so a unit test can call it.
    static const std::map<std::string, ToolDefinition>& registered_tools();

    // The version every MCP surface reports: SoftFever_VERSION, from version.inc.
    static std::string version();

    // tools/list: every registered tool except the bridge-only ones.
    static nlohmann::json handle_tools_list();

    // tools/call. A missing or unknown tool name, a bridge-only tool, and arguments the tool's listed
    // schema refuses (OrcaMCPToolArguments.hpp) throw OrcaMCP::JsonRpcError -32602; the handler never runs.
    static nlohmann::json handle_tools_call(const nlohmann::json& params);

    // A tool as tools/list serves it: name, description and a normalised inputSchema.
    static nlohmann::json tool_list_entry(const ToolDefinition& tool);

    // The content of scripts/orcamcp_tools.json: every tool's list entry plus its category and
    // summary, app tools and bridge-only tools in separate arrays, each sorted by name.
    static nlohmann::json tools_manifest();

    // initialize: the protocol version, the tools capability, the server's name and version, and the
    // server instructions (OrcaMCP::server_instructions).
    static nlohmann::json handle_initialize(const nlohmann::json& params);

private:

    // Tool-specific handlers
    static nlohmann::json handle_get_preview_base64(const nlohmann::json& params);

    // JSON-RPC 2.0 response helpers
    static nlohmann::json make_success_response(const nlohmann::json& id, const nlohmann::json& result);
    static nlohmann::json make_error_response(const nlohmann::json& id, int code, const std::string& message);

    // Registered tools
    static std::map<std::string, ToolDefinition> s_tools;
    static bool s_tools_registered;

    // Register every tool once, with no other side effect
    static void ensure_tools_registered();

    // Register a tool the bridge answers itself (start_orca launches this app, so the app cannot
    // serve it). Its text lives here with every other tool's; the bridge reads it from
    // scripts/orcamcp_tools.json. It has no handler: tools/call on the app refuses it.
    static void register_bridge_tool(ToolDefinition tool);

    // Register all built-in tools
    static void register_builtin_tools();
    // Filament and mixed-filament tools (OrcaMCPFilamentTools.cpp)
    static void register_filament_tools();
    // Printer and physical-printer tools (OrcaMCPPrinterTools.cpp)
    static void register_printer_tools();
    // Facet painting and brim ears (OrcaMCPPaintTools.cpp)
    static void register_paint_tools();
    static void register_texture_tools();
    static void register_texture_bake_tools();
    // Mesh errors and the object list's warning icon (OrcaMCPMeshTools.cpp)
    static void register_mesh_tools();
    static void register_mesh_boolean_tools();
    static void register_preference_tools();
    // Parts and mesh edits: split, add volumes, change their type, assemble, merge (OrcaMCPPartTools.cpp)
    static void register_part_tools();
    // Instances: set_instance_count, fill_bed_with_instances (OrcaMCPArrangeTools.cpp)
    static void register_arrange_tools();
    // A plate's own settings: set_plate_settings (OrcaMCPPlateTools.cpp)
    static void register_plate_tools();
    // Exports that write a file at once: export_stl (OrcaMCPExportTools.cpp)
    static void register_export_tools();
    // G-code at a sliced layer: add_layer_gcode, delete_layer_gcode (OrcaMCPLayerGcodeTools.cpp)
    static void register_layer_gcode_tools();
    // What the user sees: show_view (OrcaMCPViewTools.cpp)
    static void register_view_tools();
    // Source files: reload_from_disk, replace_volume_with_file (OrcaMCPSourceFileTools.cpp)
    static void register_source_file_tools();
    // Tools orcamcp-bridge.py answers itself (start_orca)
    static void register_bridge_tools();
};

}} // namespace Slic3r::GUI

#endif // slic3r_OrcaMCPServer_hpp_
