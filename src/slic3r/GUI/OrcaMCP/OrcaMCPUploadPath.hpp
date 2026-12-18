// src/slic3r/GUI/OrcaMCP/OrcaMCPUploadPath.hpp
#pragma once

#include <optional>
#include <string>

namespace Slic3r { namespace GUI { namespace OrcaMCP {

// send_to_printer's file_name may name a folder on the printer's storage, "Models/PETG/Cube.gcode",
// as the Print Host dialog's name field takes one. Pure and any thread; unit-tested in
// tests/slic3rutils/test_mcp_upload_path.cpp.

// Whether a print host's upload sends the name's folder (its "path" field or its destination), so the
// file lands there. Hosts that upload by file name only (Flashforge, Duet, Repetier, ...) would drop it.
bool host_takes_upload_folders(const std::string& host_type);

// The name split into the folder and the file, as upstream's printer agents split it
// (split_upload_path, IPrinterAgent.hpp): relative, "/" between folders, no "..", "." or empty part,
// no character a host or a quoted G-code command cannot take.
struct UploadName
{
    std::string folder; // "" for the storage's root
    std::string name;
    std::string path() const { return folder.empty() ? name : folder + "/" + name; }
};

// The name, or why it is refused (a folder on a host that drops it, a folder upstream's rule refuses).
// An empty file_name is the plate's own output name, read elsewhere: answered as is.
std::optional<UploadName> read_upload_name(const std::string& file_name, const std::string& host_type, std::string& refusal);

}}} // namespace Slic3r::GUI::OrcaMCP
