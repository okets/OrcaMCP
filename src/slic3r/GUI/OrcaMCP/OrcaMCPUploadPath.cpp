// src/slic3r/GUI/OrcaMCP/OrcaMCPUploadPath.cpp
#include "OrcaMCPUploadPath.hpp"

#include <array>
#include <string_view>

#include "slic3r/Utils/IPrinterAgent.hpp"

namespace Slic3r { namespace GUI { namespace OrcaMCP {

bool host_takes_upload_folders(const std::string& host_type)
{
    // Each sends upload_path.parent_path() with the file (OctoPrint.cpp, Moonraker.cpp, CrealityPrint.cpp,
    // AstroBox.cpp, FlashAir.cpp, Obico.cpp; PrusaLink and PrusaConnect are OctoPrint's).
    static constexpr std::array<std::string_view, 8> hosts{"octoprint",     "prusalink", "prusaconnect", "moonraker", "crealityprint",
                                                            "astrobox",      "flashair",  "obico"};
    for (std::string_view host : hosts)
        if (host == host_type)
            return true;
    return false;
}

std::optional<UploadName> read_upload_name(const std::string& file_name, const std::string& host_type, std::string& refusal)
{
    UploadName  upload;
    std::string name = file_name;
    if (name.find('\\') != std::string::npos) {
        refusal = "file_name \"" + file_name + "\" has a backslash: separate folders with \"/\", as in \"Models/PETG/Cube.gcode\".";
        return std::nullopt;
    }
    const bool has_folder = name.find('/') != std::string::npos;
    if (has_folder && !host_takes_upload_folders(host_type)) {
        refusal = "file_name \"" + file_name + "\" names a folder, but a '" + host_type +
                  "' print host uploads by file name only and would drop it. Pass a name without \"/\".";
        return std::nullopt;
    }
    if (!split_upload_path(name, upload.folder, true)) {
        refusal = "file_name \"" + file_name + "\" is not a folder path the printer takes: a relative path with \"/\" between "
                  "folders, no empty, \".\" or \"..\" part, no part starting or ending with a space, and none of \\ : \" # ; * < > ? |.";
        return std::nullopt;
    }
    upload.name = name;
    return upload;
}

}}} // namespace Slic3r::GUI::OrcaMCP
