#include <catch2/catch_test_macros.hpp>

#include "slic3r/GUI/OrcaMCP/OrcaMCPCommon.hpp"
#include "slic3r/GUI/OrcaMCP/OrcaMCPPresetConfigUtils.hpp"

#include <string>
#include <vector>

// The colour guard every MCP entry point puts in front of upstream's parsers, which are lenient in
// ways that turn a typo into a wrong colour instead of an error: can_decode_color only checks the
// length and the '#', and color_decompose_hex_to_rgb ignores anything after the sixth digit.

using Slic3r::GUI::OrcaMCP::is_hex_color;

TEST_CASE("is_hex_color accepts exactly #RRGGBB", "[orcamcp][color]")
{
    CHECK(is_hex_color("#B17C38"));
    CHECK(is_hex_color("#000000"));
    CHECK(is_hex_color("#ffffff"));
    CHECK(is_hex_color("#AbCdEf"));
}

TEST_CASE("is_hex_color rejects what upstream would silently accept", "[orcamcp][color]")
{
    CHECK_FALSE(is_hex_color("#B17C38ff"));         // an alpha byte, unless the caller allows it
    CHECK_FALSE(is_hex_color("#B17C38 (bronze)"));  // trailing garbage
    CHECK_FALSE(is_hex_color("#GGGGGG"));           // right length, not hex - decodes as black
    CHECK_FALSE(is_hex_color("B17C38"));            // no '#'
    CHECK_FALSE(is_hex_color("#B17C3"));            // too short
    CHECK_FALSE(is_hex_color("#B17C388"));          // eight digits is neither RGB nor RGBA
    CHECK_FALSE(is_hex_color(""));
    CHECK_FALSE(is_hex_color(" #B17C38"));          // untrimmed
}

TEST_CASE("is_hex_color takes an alpha byte only when asked", "[orcamcp][color]")
{
    CHECK(is_hex_color("#B17C38FF", /*allow_alpha=*/true));
    CHECK(is_hex_color("#B17C38", /*allow_alpha=*/true));
    CHECK_FALSE(is_hex_color("#B17C38FFF", /*allow_alpha=*/true));
    CHECK_FALSE(is_hex_color("#B17C38Fz", /*allow_alpha=*/true));
}

// Whether a colour "moved" is not a string comparison. apply_config gives every slot whose colour
// changed the colour picker's three-key treatment, and that replaces a gradient with one flat
// colour -- so re-submitting a slot's own colour in a different case used to cost that slot its
// second colour.

using Slic3r::GUI::OrcaMCP::color_changed;

TEST_CASE("the same hex colour in a different case is not a change", "[orcamcp][color]")
{
    CHECK_FALSE(color_changed("#ff0000", "#FF0000"));
    CHECK_FALSE(color_changed("#B17C38", "#b17c38"));
    CHECK_FALSE(color_changed("#B17C38FF", "#b17c38ff")); // with an alpha byte
    CHECK_FALSE(color_changed("#B17C38", "#B17C38"));
    CHECK_FALSE(color_changed("", ""));
}

TEST_CASE("a different colour is a change", "[orcamcp][color]")
{
    CHECK(color_changed("#FF0000", "#FF0001"));
    CHECK(color_changed("", "#FF0000"));            // a slot that had no colour
    CHECK(color_changed("#FF0000", ""));            // a colour being cleared
    CHECK(color_changed("#B17C38", "#B17C38FF"));   // same RGB, but now carrying an alpha byte
}

TEST_CASE("a value that is not a hex colour is compared exactly", "[orcamcp][color]")
{
    // Nothing here can say what "Bronze" means, so it is text: two spellings of it are two values.
    CHECK(color_changed("Bronze", "bronze"));
    CHECK_FALSE(color_changed("Bronze", "Bronze"));
    CHECK(color_changed("#GGGGGG", "#gggggg")); // right shape, not hex - never treated as a colour
}

// What a slot's colour becomes, as the sidebar's picker writes it since upstream #17541: a solid
// head colour in filament_colour, every colour joined with a single space in filament_multi_colour,
// and filament_colour_type "0" for a gradient and "1" otherwise -- the colour count tells a solid
// from a co-extruded strand, the way filament_color_picker_value reads it back.

using Slic3r::GUI::OrcaMCP::ProjectFilamentColor;
using Slic3r::GUI::OrcaMCP::filament_color_kind;
using Slic3r::GUI::OrcaMCP::plan_project_filament_color;

namespace {

ProjectFilamentColor slot_of(std::vector<std::string> colors, const std::string& type)
{
    ProjectFilamentColor slot;
    slot.colors = std::move(colors);
    slot.head   = slot.colors.empty() ? std::string() : slot.colors.front();
    slot.type   = type;
    return slot;
}

} // namespace

TEST_CASE("a co-extruded request writes the picker's multicolour encoding", "[orcamcp][color]")
{
    ProjectFilamentColor next;
    bool                 flattened = true;
    std::string          error;
    REQUIRE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#ff0000", "#00FF00", "#0000ff"}, false, "colors",
                                        next, flattened, error));
    CHECK(next.head == "#FF0000");
    CHECK(next.colors == (std::vector<std::string>{"#FF0000", "#00FF00", "#0000FF"})); // upper-cased, as the picker spells colours
    CHECK(next.type == "1"); // the multicolour type, as a solid's: the count tells them apart
    CHECK(filament_color_kind(next) == "coextruded");
    CHECK_FALSE(flattened);
}

TEST_CASE("a gradient request is saved as the gradient type", "[orcamcp][color]")
{
    ProjectFilamentColor next;
    bool                 flattened = false;
    std::string          error;
    REQUIRE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#FFFFFF", "#000000"}, true, "colors", next,
                                        flattened, error));
    CHECK(next.head == "#FFFFFF");
    CHECK(next.type == "0");
    CHECK(filament_color_kind(next) == "gradient");
    CHECK_FALSE(flattened);
}

TEST_CASE("one colour on a multi-colour slot flattens it and says so", "[orcamcp][color]")
{
    // A gradient loses its blend (type "0") and a co-extruded strand its blocks (type "1" with two
    // colours): both are reported, so no spool quietly drops its second colour.
    for (const char* type : {"0", "1"}) {
        ProjectFilamentColor next;
        bool                 flattened = false;
        std::string          error;
        REQUIRE(plan_project_filament_color(slot_of({"#FF0000", "#00FF00"}, type), {"#B17C38"}, false, "color", next,
                                            flattened, error));
        CHECK(flattened);
        CHECK(next.head == "#B17C38");
        CHECK(next.colors == (std::vector<std::string>{"#B17C38"}));
        CHECK(next.type == "1");
        CHECK(filament_color_kind(next) == "solid");
    }
    // Over a solid there is nothing to flatten.
    ProjectFilamentColor next;
    bool                 flattened = true;
    std::string          error;
    REQUIRE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#B17C38"}, false, "color", next, flattened, error));
    CHECK_FALSE(flattened);
}

TEST_CASE("the colour write refuses what the picker would not take", "[orcamcp][color]")
{
    ProjectFilamentColor next;
    bool                 flattened = false;
    std::string          error;

    // colors is the multi-colour argument: two at the least.
    CHECK_FALSE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#FF0000"}, false, "colors", next, flattened, error));
    CHECK(error.find("two or more") != std::string::npos);
    // ... and no more than the picker's blocks.
    CHECK_FALSE(plan_project_filament_color(slot_of({"#FF0000"}, "1"),
                                            {"#000000", "#111111", "#222222", "#333333", "#444444", "#555555", "#666666", "#777777"},
                                            false, "colors", next, flattened, error));
    CHECK(error.find("7") != std::string::npos);
    // Every entry is a colour, and the refusal names the one that is not.
    CHECK_FALSE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#FF0000", "#00FF00", "#GGGGGG"}, false, "colors",
                                            next, flattened, error));
    CHECK(error.find("colors[2]") != std::string::npos);
    // color is the single one.
    CHECK_FALSE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#FF0000", "#00FF00"}, false, "color", next,
                                            flattened, error));
    CHECK(error.find("colors") != std::string::npos);
    CHECK_FALSE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"white"}, false, "color", next, flattened, error));
    CHECK(error == "color must be #RRGGBB or #RRGGBBAA");
    // A gradient blends between colours; one of them is not a blend.
    CHECK_FALSE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#FF0000"}, true, "color", next, flattened, error));
    CHECK(error.find("gradient") != std::string::npos);
}

TEST_CASE("an alpha byte is written as it was sent", "[orcamcp][color]")
{
    ProjectFilamentColor next;
    bool                 flattened = false;
    std::string          error;
    REQUIRE(plan_project_filament_color(slot_of({"#FF0000"}, "1"), {"#ff000080", "#00ff00"}, false, "colors", next,
                                        flattened, error));
    CHECK(next.head == "#FF000080");
    CHECK(next.colors == (std::vector<std::string>{"#FF000080", "#00FF00"}));
}
