#include <catch2/catch_test_macros.hpp>

#include "slic3r/GUI/OrcaMCP/OrcaMCPUploadPath.hpp"

using namespace Slic3r::GUI::OrcaMCP;

TEST_CASE("an upload name with a folder splits into folder and file on a host that takes folders", "[McpUploadPath][orcamcp]")
{
    std::string refusal;
    const auto  upload = read_upload_name("Models/PETG/Cube.gcode", "moonraker", refusal);
    REQUIRE(upload);
    CHECK(upload->folder == "Models/PETG");
    CHECK(upload->name == "Cube.gcode");
    CHECK(upload->path() == "Models/PETG/Cube.gcode");
    CHECK(refusal.empty());
}

TEST_CASE("an upload name without a folder is taken on every host", "[McpUploadPath][orcamcp]")
{
    for (const char* host : {"flashforge", "octoprint", "duet"}) {
        std::string refusal;
        const auto  upload = read_upload_name("Cube.gcode", host, refusal);
        REQUIRE(upload);
        CHECK(upload->folder.empty());
        CHECK(upload->name == "Cube.gcode");
    }
    std::string refusal;
    const auto  empty = read_upload_name("", "flashforge", refusal);
    REQUIRE(empty);
    CHECK(empty->name.empty());
}

TEST_CASE("a folder is refused on a host that uploads by file name only", "[McpUploadPath][orcamcp]")
{
    for (const char* host : {"flashforge", "duet", "repetier", "3dprinteros"}) {
        std::string refusal;
        CHECK_FALSE(read_upload_name("Models/Cube.gcode", host, refusal));
        CHECK(refusal.find("drop it") != std::string::npos);
    }
}

TEST_CASE("a folder path upstream's rule refuses is refused", "[McpUploadPath][orcamcp]")
{
    for (const char* name : {"/abs/Cube.gcode", "../Cube.gcode", "a/../Cube.gcode", "a//Cube.gcode", "a/./Cube.gcode",
                             "Models/", "Mo:dels/Cube.gcode", " a/Cube.gcode", "a/ Cube.gcode", "a\\Cube.gcode"}) {
        std::string refusal;
        CHECK_FALSE(read_upload_name(name, "octoprint", refusal));
        CHECK_FALSE(refusal.empty());
    }
}

TEST_CASE("the hosts that take folders are those whose upload sends the folder", "[McpUploadPath][orcamcp]")
{
    for (const char* host : {"octoprint", "prusalink", "prusaconnect", "moonraker", "crealityprint", "astrobox", "flashair", "obico"})
        CHECK(host_takes_upload_folders(host));
    for (const char* host : {"flashforge", "duet", "repetier", "mks", "esp3d", "ultimaker", "simplyprint", "elegoolink", "3dprinteros", ""})
        CHECK_FALSE(host_takes_upload_folders(host));
}
