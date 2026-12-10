#include <catch2/catch_all.hpp>
#include "slic3r/Utils/FlashforgeApi.hpp"

#include "flashforge_status_fixtures.hpp"

#include <limits>

using namespace Slic3r::FlashforgeApi;

static const char* kDetail = R"({"code":0,"message":"Success","detail":{
  "status":"printing","printFileName":"benchy.gcode","printProgress":0.42,"printDuration":600,"estimatedTime":1400,
  "platTemp":60.2,"platTargetTemp":60,"chamberTemp":35,"chamberTargetTemp":0,
  "nozzleTemps":[215,30,30,210],"nozzleTargetTemps":[215,0,0,210],"nozzleCnt":4,"nozzleModel":"0.4mm;0.4mm;0.4mm;0.4mm",
  "lightStatus":"open","doorStatus":"close","errorCode":"","firmwareVersion":"1.9.2","name":"C5P","model":"Creator 5 Pro","pid":41,
  "ipAddr":"192.168.1.50","cameraStreamUrl":"http://192.168.1.50:8080/?action=stream",
  "hasMatlStation":true,"matlStationInfo":{"slotCnt":4,"slotInfos":[{"slotId":1,"hasFilament":true,"materialName":"PLA","materialColor":"#FF0000"}]}}})";

TEST_CASE("parse_detail reads a Creator 5 Pro status", "[flashforge]") {
    PrinterStatus s; std::string err;
    REQUIRE(parse_detail(kDetail, s, err));
    CHECK(s.state == "printing");
    CHECK(s.print_file == "benchy.gcode");
    CHECK(s.progress == Catch::Approx(0.42));
    // Projected, not the firmware's estimatedTime: 600 s elapsed at 42 % -> 600 * 0.58 / 0.42 = 829.
    CHECK(s.remaining_s == 829);
    CHECK(s.firmware_estimated_s == 1400);
    CHECK(s.nozzles.size() == 4);
    CHECK(s.nozzles[3].target == 210);
    CHECK(s.light_on);
    CHECK(s.pid == kPidCreator5Pro);
    CHECK(s.slots.size() == 1);
    CHECK(s.slots[0].material_color == "#FF0000");
    CHECK(s.raw["nozzleCnt"] == 4);
    CHECK(s.nozzle_diameter == Catch::Approx(0.4));
}

TEST_CASE("parse_detail reads the bore out of nozzleModel", "[flashforge]") {
    auto bore_of = [](const std::string& nozzle_model) {
        PrinterStatus s; std::string err;
        REQUIRE(parse_detail(R"({"code":0,"detail":{"status":"ready","nozzleModel":")" + nozzle_model + R"("}})", s, err));
        return s.nozzle_diameter;
    };

    // One entry per tool, semicolon separated; the first is the one the Device tab shows.
    CHECK(bore_of("0.4mm;0.4mm;0.4mm;0.4mm") == Catch::Approx(0.4));
    CHECK(bore_of("0.6mm") == Catch::Approx(0.6));
    CHECK(bore_of("0.8MM") == Catch::Approx(0.8));   // unit case is not load bearing
    CHECK(bore_of("0.4") == Catch::Approx(0.4));     // nor is the unit being present at all
    CHECK(bore_of(" 0.25mm ; 0.4mm ") == Catch::Approx(0.25));

    // Anything we cannot read stays 0, which the UI renders as "Unknown" rather than inventing a bore.
    CHECK(bore_of("") == 0.0);
    CHECK(bore_of("standard") == 0.0);
    CHECK(bore_of("0.4mm extra") == 0.0);
    CHECK(bore_of("-0.4mm") == 0.0);
    CHECK(bore_of("400mm") == 0.0);

    // A detail with no nozzleModel at all must not throw.
    PrinterStatus s; std::string err;
    REQUIRE(parse_detail(R"({"code":0,"detail":{"status":"ready"}})", s, err));
    CHECK(s.nozzle_diameter == 0.0);
}

TEST_CASE("parse_detail projects remaining time and never trusts estimatedTime", "[flashforge]") {
    // Firmware 1.9.9 reports estimatedTime == printDuration on a running job, so a console that
    // trusted it read "17 min left" 17 minutes into a nine-hour print. The two live samples that
    // exposed it:
    auto parse = [](const std::string& body) { PrinterStatus s; std::string err; REQUIRE(parse_detail(body, s, err)); return s; };

    auto s = parse(R"({"code":0,"detail":{"status":"printing","printProgress":0.03,"printDuration":1020,"estimatedTime":1020}})");
    CHECK(s.firmware_estimated_s == 1020);             // kept, untouched
    CHECK(s.remaining_s == 32980);                     // 1020 * 0.97 / 0.03 -- about nine hours, which was right

    s = parse(R"({"code":0,"detail":{"status":"printing","printProgress":0.051,"printDuration":1680,"estimatedTime":1680}})");
    CHECK(s.remaining_s == 31261);                     // 1680 * 0.949 / 0.051

    // Under 2 % the denominator is noise: unknown, not a wild number.
    s = parse(R"({"code":0,"detail":{"status":"printing","printProgress":0.01,"printDuration":300,"estimatedTime":300}})");
    CHECK(s.remaining_s == -1);

    // Warm-up: printing but nothing elapsed yet.
    s = parse(R"({"code":0,"detail":{"status":"printing","printProgress":0,"printDuration":0,"estimatedTime":0}})");
    CHECK(s.remaining_s == -1);

    // Paused jobs still project; idle and finished ones do not.
    s = parse(R"({"code":0,"detail":{"status":"pause","printProgress":0.5,"printDuration":3600}})");
    CHECK(s.remaining_s == 3600);
    s = parse(R"({"code":0,"detail":{"status":"ready","printProgress":0,"printDuration":0,"estimatedTime":0}})");
    CHECK(s.remaining_s == -1);
    s = parse(R"({"code":0,"detail":{"status":"completed","printProgress":1.0,"printDuration":9000,"estimatedTime":9000}})");
    CHECK(s.remaining_s == -1);

    // Unknown never leaks into the Bambu payload as a negative minute count.
    CHECK(flashforge_status_to_bambu_payload(s)["print"]["mc_remaining_time"] == 0);
}

TEST_CASE("parse_detail normalises the firmware's short state names", "[flashforge]") {
    // Firmware 1.9.9 says "pause" and "cancel"; the console, the MCP tools and the Bambu-shaped
    // payload all look for "paused" and "cancelled". Verified on hardware 2026-09-15: a pause that
    // succeeded was reported as "pause" and went unrecognised until this mapping existed.
    for (const auto& [raw, expected] : {std::pair<const char*, const char*>{"pause", "paused"},
                                        {"Pause", "paused"},
                                        {"cancel", "cancelled"},
                                        {"paused", "paused"},
                                        {"cancelled", "cancelled"},
                                        {"printing", "printing"}}) {
        nlohmann::json detail = nlohmann::json::parse(kDetail);
        (detail.contains("detail") ? detail["detail"] : detail)["status"] = raw;
        PrinterStatus s; std::string err;
        REQUIRE(parse_detail(detail.dump(), s, err));
        CHECK(s.state == expected);
    }
}

TEST_CASE("a job runs while printing or paused, or getting ready with a file named", "[flashforge]") {
    CHECK(job_running("printing", ""));
    CHECK(job_running("paused", ""));
    // A job's start and end phases come with no job too: a preheat, a filament load from the screen
    // (firmware 2.0.0 says "loading" for one, 2026-10-22), a calibration. Only a file makes them a job's.
    for (const char* state : {"heating", "busy", "loading", "calibrate_doing", "downloading", "unzipping", "pausing", "canceling"}) {
        CAPTURE(state);
        CHECK(job_running(state, "benchy.gcode.3mf"));
        CHECK_FALSE(job_running(state, ""));
    }
    for (const char* state : {"ready", "completed", "cancelled", "error", "sending", "cloud_slicing", "unknown"}) {
        CAPTURE(state);
        CHECK_FALSE(job_running(state, "benchy.gcode.3mf"));
    }
}

TEST_CASE("a job is getting ready until it has printed for a second", "[flashforge]") {
    // 2.0.0 reports "printing" through heating, leveling and calibration, with no print duration yet.
    CHECK(job_getting_ready("printing", "box.gcode.3mf", 0));
    CHECK(job_getting_ready("calibrate_doing", "box.gcode.3mf", 0));
    CHECK_FALSE(job_getting_ready("printing", "box.gcode.3mf", 8));
    CHECK_FALSE(job_getting_ready("paused", "box.gcode.3mf", 0));
    CHECK_FALSE(job_getting_ready("pausing", "box.gcode.3mf", 0));
    CHECK_FALSE(job_getting_ready("calibrate_doing", "", 0)); // a calibration from the screen is no job
    CHECK_FALSE(job_getting_ready("ready", "", 0));
}

TEST_CASE("parse_detail falls back to rightTemp for single nozzle printers", "[flashforge]") {
    PrinterStatus s; std::string err;
    REQUIRE(parse_detail(R"({"code":0,"detail":{"status":"ready","rightTemp":25,"rightTargetTemp":0,"platTemp":24,"platTargetTemp":0}})", s, err));
    REQUIRE(s.nozzles.size() == 1);
    CHECK(s.nozzles[0].current == 25);
}

TEST_CASE("parse_detail rejects error codes and garbage", "[flashforge]") {
    PrinterStatus s; std::string err;
    CHECK_FALSE(parse_detail(R"({"code":401,"message":"check code error"})", s, err));
    CHECK(err.find("401") != std::string::npos);
    CHECK_FALSE(parse_detail("not json", s, err));
}

namespace {

PrinterStatus parsed(const nlohmann::json& detail)
{
    PrinterStatus s; std::string err;
    REQUIRE(parse_detail(flashforge_fixtures::detail_body(detail), s, err));
    return s;
}

// What parse_detail finds implausible in the idle Creator 5 Pro's detail with `fields` changed.
std::vector<std::string> implausible_with(const nlohmann::json& fields)
{
    nlohmann::json detail = flashforge_fixtures::creator_5_pro_detail();
    detail.update(fields);
    return parsed(detail).implausible_telemetry;
}

} // namespace

TEST_CASE("parse_detail names the job and control numbers no reading can be", "[flashforge][FlashforgeTelemetry]") {
    // Firmware 1.9.9, within a second of a print's start: memory in every job and control field.
    const PrinterStatus s = parsed(flashforge_fixtures::unzipping_detail());
    CHECK(s.state == "unzipping");
    CHECK(s.implausible_telemetry == std::vector<std::string>{
        "printProgress 1.1117833352328347e-38", "printDuration 268369921", "targetPrintLayer 8065023",
        "printSpeedAdjust 65660", "zAxisCompensation 2.7561578975419097e-40", "chamberFanSpeed 5177344",
        "coolingFanSpeed 5111810"});
    CHECK(s.remaining_s == -1);
    // The rest of the same report is still read, and what the printer sent is kept as it sent it.
    CHECK(s.nozzles.size() == 4);
    CHECK(s.slots.size() == 4);
    CHECK(s.light_on);
    CHECK(s.raw["printSpeedAdjust"] == 65660);

    // Another start of the same print: every integer in range, the floats integer bits all the same.
    const PrinterStatus downloading = parsed(flashforge_fixtures::downloading_detail());
    CHECK(downloading.state == "downloading");
    CHECK(downloading.implausible_telemetry == std::vector<std::string>{
        "printProgress 1.5414283107572988e-44", "zAxisCompensation 1.2611686178923354e-44"});

    // Four seconds later every number reads right.
    CHECK(parsed(flashforge_fixtures::first_printing_detail()).implausible_telemetry.empty());
    CHECK(parsed(flashforge_fixtures::creator_5_pro_detail()).implausible_telemetry.empty());
}

TEST_CASE("each job and control number is held to what a reading can be", "[flashforge][FlashforgeTelemetry]") {
    using Names = std::vector<std::string>;
    // Fans are percentages.
    CHECK(implausible_with({{"chamberFanSpeed", 100}, {"coolingFanSpeed", 0}, {"coolingLeftFanSpeed", 55}}).empty());
    CHECK(implausible_with({{"chamberFanSpeed", 101}}) == Names{"chamberFanSpeed 101"});
    CHECK(implausible_with({{"coolingLeftFanSpeed", -1}}) == Names{"coolingLeftFanSpeed -1"});
    // Progress is a fraction.
    CHECK(implausible_with({{"printProgress", 1.0}}).empty());
    CHECK(implausible_with({{"printProgress", 1e-6}}).empty());
    CHECK(implausible_with({{"printProgress", 1.5}}) == Names{"printProgress 1.5"});
    // A float under 1e-12 is integer bits read as one, whatever the field: 11 reads as 1.5e-44, and
    // 268369921 (0x0FFF0001, the report's printDuration) as 2.5e-29, a normal float.
    CHECK(implausible_with({{"printProgress", 1e-39}}) == Names{"printProgress 1e-39"});
    CHECK(implausible_with({{"zAxisCompensation", -3e-40}}) == Names{"zAxisCompensation -3e-40"});
    CHECK(implausible_with({{"printProgress", 2.5e-29}}) == Names{"printProgress 2.5e-29"});
    // What float arithmetic on a real reading leaves is far above it: 0.025 - 0.025 in floats is 0 or a
    // step of 1.9e-9, and one byte of a gigabyte file is 1e-9 of it.
    CHECK(implausible_with({{"zAxisCompensation", 1.862645149230957e-09}, {"printProgress", 1e-9}}).empty());
    // A Z offset of a few millimetres, a speed override of any step the printer offers.
    CHECK(implausible_with({{"zAxisCompensation", -0.075}, {"printSpeedAdjust", 166}}).empty());
    CHECK(implausible_with({{"zAxisCompensation", 12.0}}) == Names{"zAxisCompensation 12.0"});
    CHECK(implausible_with({{"printSpeedAdjust", 65660}}) == Names{"printSpeedAdjust 65660"});
    // A job of days, and of thousands of layers.
    CHECK(implausible_with({{"printDuration", 9 * 24 * 3600}, {"estimatedTime", 9 * 24 * 3600},
                            {"printLayer", 4000}, {"targetPrintLayer", 5000}}).empty());
    CHECK(implausible_with({{"estimatedTime", -1}}) == Names{"estimatedTime -1"});
    CHECK(implausible_with({{"printLayer", 8065023}}) == Names{"printLayer 8065023"});
    // A number sent as text is read as parse_detail reads it, and named as it was sent.
    CHECK(implausible_with({{"chamberFanSpeed", "5177344"}}) == Names{"chamberFanSpeed \"5177344\""});
    // A field the printer does not report is not a reading.
    nlohmann::json no_fans = flashforge_fixtures::creator_5_pro_detail();
    no_fans.erase("chamberFanSpeed");
    CHECK(parsed(no_fans).implausible_telemetry.empty());
}

TEST_CASE("flashforge_status_to_bambu_payload leaves out the progress of a report it cannot trust", "[flashforge][FlashforgeTelemetry]") {
    // Left out, the Device tab keeps what it showed; the report's own progress is memory.
    const nlohmann::json unreadable = flashforge_status_to_bambu_payload(parsed(flashforge_fixtures::unzipping_detail()))["print"];
    CHECK_FALSE(unreadable.contains("mc_percent"));
    CHECK_FALSE(unreadable.contains("mc_remaining_time"));
    CHECK(unreadable["bed_temper"] == 27);

    const nlohmann::json readable = flashforge_status_to_bambu_payload(parsed(flashforge_fixtures::first_printing_detail()))["print"];
    CHECK(readable["mc_percent"] == 0);
    CHECK(readable["mc_remaining_time"] == 0);
}

TEST_CASE("control payload shapes", "[flashforge]") {
    auto p = make_control_payload("SN1", "CC1", "jobCtl_cmd", {{"jobID", ""}, {"action", "pause"}});
    CHECK(p["serialNumber"] == "SN1");
    CHECK(p["payload"]["cmd"] == "jobCtl_cmd");
    CHECK(p["payload"]["args"]["action"] == "pause");

    auto t = make_temperature_args(60.0, std::nullopt, {215.0, std::nullopt, std::nullopt, std::nullopt});
    CHECK(t["platform"] == 60);
    CHECK(t["chamber"] == kTempNoChange);
    CHECK(t["nozzles"] == nlohmann::json({215, kTempNoChange, kTempNoChange, kTempNoChange}));
    CHECK(t["rightNozzle"] == 215);   // first tool mirrored into the legacy field
}

// ---------------------------------------------------------------------------
// flashforge_status_to_bambu_payload: the Bambu-shaped push_status the Device
// tab (MonitorPanel / MachineObject::parse_json) already knows how to render.
// ---------------------------------------------------------------------------

static PrinterStatus make_status(const std::string& state, double progress = 0.0)
{
    PrinterStatus s;
    s.state    = state;
    s.progress = progress;
    return s;
}

TEST_CASE("flashforge_status_to_bambu_payload maps gcode_state", "[flashforge]") {
    CHECK(flashforge_status_to_bambu_payload(make_status("printing"))["print"]["gcode_state"] == "RUNNING");
    CHECK(flashforge_status_to_bambu_payload(make_status("paused"))["print"]["gcode_state"] == "PAUSE");
    CHECK(flashforge_status_to_bambu_payload(make_status("completed"))["print"]["gcode_state"] == "FINISH");
    CHECK(flashforge_status_to_bambu_payload(make_status("error"))["print"]["gcode_state"] == "FAILED");
    CHECK(flashforge_status_to_bambu_payload(make_status("ready"))["print"]["gcode_state"] == "IDLE");
    CHECK(flashforge_status_to_bambu_payload(make_status("busy"))["print"]["gcode_state"] == "IDLE");
    CHECK(flashforge_status_to_bambu_payload(make_status("heating"))["print"]["gcode_state"] == "IDLE");
    CHECK(flashforge_status_to_bambu_payload(make_status("cancelled"))["print"]["gcode_state"] == "IDLE");
    CHECK(flashforge_status_to_bambu_payload(make_status("unknown"))["print"]["gcode_state"] == "IDLE");
    // The mapping is case-insensitive: the API has been seen to return "Printing".
    CHECK(flashforge_status_to_bambu_payload(make_status("Printing"))["print"]["gcode_state"] == "RUNNING");
}

TEST_CASE("flashforge_status_to_bambu_payload rounds mc_percent", "[flashforge]") {
    // 0..1 fraction scaled to whole percent, never rounding a partial print up to 100.
    CHECK(flashforge_status_to_bambu_payload(make_status("printing", 0.0))["print"]["mc_percent"] == 0);
    CHECK(flashforge_status_to_bambu_payload(make_status("printing", 0.42))["print"]["mc_percent"] == 42);
    CHECK(flashforge_status_to_bambu_payload(make_status("printing", 0.29))["print"]["mc_percent"] == 29);
    CHECK(flashforge_status_to_bambu_payload(make_status("printing", 0.999))["print"]["mc_percent"] == 99);
    CHECK(flashforge_status_to_bambu_payload(make_status("completed", 1.0))["print"]["mc_percent"] == 100);
    // Out-of-range readings are clamped rather than propagated to the progress bar.
    CHECK(flashforge_status_to_bambu_payload(make_status("printing", -0.5))["print"]["mc_percent"] == 0);
    CHECK(flashforge_status_to_bambu_payload(make_status("printing", 1.5))["print"]["mc_percent"] == 100);
}

TEST_CASE("flashforge_status_to_bambu_payload maps the whole Creator 5 Pro detail", "[flashforge]") {
    PrinterStatus s; std::string err;
    REQUIRE(parse_detail(kDetail, s, err));

    const auto p = flashforge_status_to_bambu_payload(s)["print"];

    CHECK(p["command"] == "push_status");
    CHECK(p["gcode_state"] == "RUNNING");
    CHECK(p["mc_percent"] == 42);
    CHECK(p["mc_remaining_time"] == 13);            // the 829 s projection -> whole minutes, not estimatedTime
    CHECK(p["subtask_name"] == "benchy.gcode");
    CHECK(p["print_error"] == 0);                   // empty errorCode -> 0

    CHECK(p["bed_temper"] == Catch::Approx(60.2));
    CHECK(p["bed_target_temper"] == Catch::Approx(60));
    CHECK(p["chamber_temper"] == Catch::Approx(35));

    // Active nozzle = the first one with a non-zero target (tool 0 here).
    CHECK(p["nozzle_temper"] == Catch::Approx(215));
    CHECK(p["nozzle_target_temper"] == Catch::Approx(215));
    REQUIRE(p["extruder"].size() == 4);
    CHECK(p["extruder"][3]["temp"] == Catch::Approx(210));
    CHECK(p["extruder"][3]["target"] == Catch::Approx(210));

    REQUIRE(p["lights_report"].size() == 1);
    CHECK(p["lights_report"][0]["node"] == "chamber_light");
    CHECK(p["lights_report"][0]["mode"] == "on");

    // Never an `ipcam` block, even though this fixture has a camera URL: it would arm the Bambu
    // RTSP player against an HTTP MJPEG stream. The camera is exposed through our own Device console page.
    CHECK_FALSE(p.contains("ipcam"));

    // Present so the push is not logged as a malformed command reply, and outside the studio
    // command id range so it can never be taken for one.
    CHECK(p["sequence_id"] == "0");

    // Storage is always present on a Flashforge.
    CHECK(p["sdcard"] == true);

    // No nozzle keys from a parse alone: the bore is known but the material is not, and the pair is
    // published only when both are. The agent fills the material in from the machine preset.
    CHECK_FALSE(p.contains("nozzle_diameter"));
    CHECK_FALSE(p.contains("nozzle_type"));
}

TEST_CASE("flashforge_status_to_bambu_payload always reports storage present", "[flashforge]") {
    // Regression: the key used to be absent and the state poked onto the MachineObject instead.
    // DevStorage::ParseV1_0 reads a missing `sdcard` as proof of no card and resets the state to
    // NO_SDCARD on every poll, so the Send print job dialog refused with "Storage needs to be
    // inserted before printing." A Flashforge prints from internal storage that is always there.
    for (const char* state : {"ready", "printing", "paused", "error", "unknown"}) {
        const auto p = flashforge_status_to_bambu_payload(make_status(state))["print"];
        INFO("state = " << state);
        REQUIRE(p.contains("sdcard"));
        CHECK(p["sdcard"] == true);
    }
}

TEST_CASE("flashforge_status_to_bambu_payload publishes a fully known nozzle", "[flashforge]") {
    PrinterStatus s = make_status("ready");

    // The bore comes from the printer, the material from the machine preset. With both in hand the
    // pair is published, which is what SelectMachineDialog needs to let the print through.
    s.nozzle_diameter = 0.4;
    s.nozzle_type     = "hardened_steel";
    auto p = flashforge_status_to_bambu_payload(s)["print"];
    CHECK(p["nozzle_diameter"] == Catch::Approx(0.4));
    CHECK(p["nozzle_type"] == "hardened_steel");

    // Half a nozzle is worse than none: the dialog rejects an undefined type or a zero bore with
    // "Invalid nozzle information", so an incomplete pair is not published at all.
    s.nozzle_type = "";
    p = flashforge_status_to_bambu_payload(s)["print"];
    CHECK_FALSE(p.contains("nozzle_diameter"));
    CHECK_FALSE(p.contains("nozzle_type"));

    s.nozzle_type     = "hardened_steel";
    s.nozzle_diameter = 0.0;
    p = flashforge_status_to_bambu_payload(s)["print"];
    CHECK_FALSE(p.contains("nozzle_diameter"));
    CHECK_FALSE(p.contains("nozzle_type"));
}

TEST_CASE("flashforge_status_to_bambu_payload publishes the material station as one AMS unit", "[flashforge]") {
    PrinterStatus s; std::string err;
    REQUIRE(parse_detail(kDetail, s, err));

    const auto ams = flashforge_status_to_bambu_payload(s)["print"]["ams"];

    // Without this block MachineObject has no filament identity: the Send dialog falls back to the
    // external spool, calls its type unknown, and names no filament in the high-temperature warning.
    REQUIRE(ams["ams"].size() == 1);
    CHECK(ams["ams_exist_bits"] == "1");
    CHECK(ams["ams"][0]["id"] == "0");

    const auto trays = ams["ams"][0]["tray"];
    REQUIRE(trays.size() == 1);            // the fixture reports one slot
    CHECK(trays[0]["id"] == "0");          // slot 1 on the wire is tray 0 in the unit
    CHECK(trays[0]["tray_type"] == "PLA");
    CHECK(trays[0]["tray_color"] == "FF0000FF");
    CHECK(ams["tray_exist_bits"] == "1");
}

TEST_CASE("flashforge_status_to_bambu_payload marks empty station slots", "[flashforge]") {
    PrinterStatus s = make_status("ready");
    s.slots = {{1, false, "", ""},
               {2, true, "ABS", "#8C8C89"},
               {3, false, "", ""},
               {4, false, "", ""}};

    const auto ams   = flashforge_status_to_bambu_payload(s)["print"]["ams"];
    const auto trays = ams["ams"][0]["tray"];
    REQUIRE(trays.size() == 4);

    // Only the loaded slot sets its existence bit; tray 1 is slot 2, so bit 1 -> "2".
    CHECK(ams["tray_exist_bits"] == "2");
    CHECK(trays[1]["tray_type"] == "ABS");
    CHECK(trays[1]["tray_color"] == "8C8C89FF");

    // An empty slot carries the placeholder the parser expects, not a fabricated filament.
    CHECK(trays[0]["tray_type"] == "");
    CHECK(trays[0]["tray_color"] == "00000000");
    CHECK(trays[0]["tray_slot_placeholder"] == "1");
}

TEST_CASE("flashforge_status_to_bambu_payload omits the AMS when there is no station", "[flashforge]") {
    // A printer with no material station keeps the external-spool path it had before.
    const auto p = flashforge_status_to_bambu_payload(make_status("ready"))["print"];
    CHECK_FALSE(p.contains("ams"));
}

TEST_CASE("flashforge_status_to_bambu_payload picks the first heated nozzle", "[flashforge]") {
    PrinterStatus s = make_status("printing");
    s.nozzles = {{25, 0}, {30, 0}, {240, 245}, {28, 0}};
    auto p = flashforge_status_to_bambu_payload(s)["print"];
    CHECK(p["nozzle_temper"] == Catch::Approx(240));
    CHECK(p["nozzle_target_temper"] == Catch::Approx(245));

    // All idle: fall back to tool 0 rather than reporting nothing.
    s.nozzles = {{25, 0}, {30, 0}};
    p = flashforge_status_to_bambu_payload(s)["print"];
    CHECK(p["nozzle_temper"] == Catch::Approx(25));
    CHECK(p["nozzle_target_temper"] == Catch::Approx(0));

    // No nozzle data at all: omit the keys instead of publishing a bogus 0 C.
    s.nozzles.clear();
    p = flashforge_status_to_bambu_payload(s)["print"];
    CHECK_FALSE(p.contains("nozzle_temper"));
    CHECK_FALSE(p.contains("extruder"));
}

TEST_CASE("flashforge_status_to_bambu_payload forwards numeric error codes only", "[flashforge]") {
    PrinterStatus s = make_status("error");
    s.error_code = "";
    CHECK(flashforge_status_to_bambu_payload(s)["print"]["print_error"] == 0);
    s.error_code = "12345";
    CHECK(flashforge_status_to_bambu_payload(s)["print"]["print_error"] == 12345);
    // Non-numeric codes would be read as an HMS code by the UI, so they stay at 0.
    s.error_code = "E-STOP";
    CHECK(flashforge_status_to_bambu_payload(s)["print"]["print_error"] == 0);
}

TEST_CASE("flashforge_status_to_bambu_payload omits absent optional fields", "[flashforge]") {
    PrinterStatus s = make_status("ready");
    const auto p = flashforge_status_to_bambu_payload(s)["print"];
    CHECK_FALSE(p.contains("ipcam"));       // never emitted, with or without a camera URL
    CHECK_FALSE(p.contains("subtask_name"));// no print_file
    CHECK(p["mc_remaining_time"] == 0);
    CHECK(p["lights_report"][0]["mode"] == "off");
}

// --- List parsers: one element we cannot read must not cost us the rest of the response ---

TEST_CASE("parse_gcode_list skips elements that are not a file name", "[flashforge]") {
    // json::value() throws type_error.306 on a non-object, so a single number, null or nested array
    // from an unseen firmware revision used to take down list_gcode_files with an exception.
    const auto response = nlohmann::json::parse(
        R"({"code":0,"gcodeList":[{"gcodeFileName":"good1.gcode"},7,null,["nested.gcode"],{"gcodeFileName":"good2.gcode"}]})");
    CHECK(parse_gcode_list(response) == std::vector<std::string>{"good1.gcode", "good2.gcode"});
}

TEST_CASE("parse_gcode_list accepts plain strings and the gcodeListDetail fallback", "[flashforge]") {
    CHECK(parse_gcode_list(nlohmann::json::parse(R"({"gcodeList":["a.gcode","b.gcode"]})")) ==
          std::vector<std::string>{"a.gcode", "b.gcode"});

    // Objects without a name leave the primary list empty, which is what arms the fallback.
    CHECK(parse_gcode_list(nlohmann::json::parse(R"({"gcodeList":[{"size":1}],"gcodeListDetail":[{"gcodeFileName":"c.gcode"}]})")) ==
          std::vector<std::string>{"c.gcode"});

    CHECK(parse_gcode_list(nlohmann::json::parse(R"({"code":0})")).empty());
    CHECK(parse_gcode_list(nlohmann::json::parse(R"({"gcodeList":"not an array"})")).empty());
    CHECK(parse_gcode_list(nlohmann::json("not an object")).empty());
}

TEST_CASE("parse_material_slots keeps only the well-formed slots", "[flashforge]") {
    const auto slot_infos = nlohmann::json::parse(
        R"([{"slotId":1,"hasFilament":true,"materialName":"PLA","materialColor":"#FF0000"},
            "junk",
            {"slotId":3,"hasFilament":false,"materialName":"","materialColor":""}])");
    const auto slots = parse_material_slots(slot_infos);
    REQUIRE(slots.size() == 2);
    CHECK(slots[0].slot_id == 1);
    CHECK(slots[0].material_name == "PLA");
    CHECK(slots[1].slot_id == 3);
    CHECK_FALSE(slots[1].has_filament);

    CHECK(parse_material_slots(nlohmann::json::object()).empty());
}

TEST_CASE("parse_material_slots numbers a slot that reports no slotId", "[flashforge]") {
    const auto slots = parse_material_slots(nlohmann::json::parse(R"([{"materialName":"PLA"},{"materialName":"PETG"}])"));
    REQUIRE(slots.size() == 2);
    CHECK(slots[0].slot_id == 1);
    CHECK(slots[1].slot_id == 2);
}

TEST_CASE("parse_detail survives a malformed slotInfos element", "[flashforge]") {
    PrinterStatus s; std::string err;
    REQUIRE(parse_detail(R"({"code":0,"detail":{"status":"ready","hasMatlStation":true,"matlStationInfo":{"slotCnt":2,
             "slotInfos":[{"slotId":1,"hasFilament":true,"materialName":"PLA","materialColor":"#00FF00"},42]}}})", s, err));
    REQUIRE(s.slots.size() == 1);
    CHECK(s.slots[0].material_color == "#00FF00");
    CHECK(s.has_material_station);
}

// --- try_parse_json_int: one implementation, and it trims ---

TEST_CASE("try_parse_json_int reads every shape the local API types an integer as", "[flashforge]") {
    int out = -1;
    CHECK((try_parse_json_int(nlohmann::json(7), out) && out == 7));
    CHECK((try_parse_json_int(nlohmann::json(true), out) && out == 1));
    CHECK((try_parse_json_int(nlohmann::json(false), out) && out == 0));
    CHECK((try_parse_json_int(nlohmann::json("42"), out) && out == 42));

    // The padded string is the whole point of item F: the copy that used to live in FlashforgeApi
    // had no trim, so a printer sending " 0 " passed validate_local_api_response in Flashforge.cpp
    // and was rejected as a failure by parse_detail.
    out = -1;
    CHECK((try_parse_json_int(nlohmann::json(" 0 "), out) && out == 0));
    CHECK((try_parse_json_int(nlohmann::json("\t-12\n"), out) && out == -12));

    CHECK_FALSE(try_parse_json_int(nlohmann::json("12abc"), out));
    CHECK_FALSE(try_parse_json_int(nlohmann::json("   "), out));
    CHECK_FALSE(try_parse_json_int(nlohmann::json(), out));
    CHECK_FALSE(try_parse_json_int(nlohmann::json::array({1}), out));
    CHECK_FALSE(try_parse_json_int(nlohmann::json("99999999999999999999"), out)); // out of long range
}

TEST_CASE("parse_detail accepts a padded success code", "[flashforge]") {
    PrinterStatus s; std::string err;
    CHECK(parse_detail(R"({"code":" 0 ","detail":{"status":"ready"}})", s, err));
    CHECK(s.state == "ready");

    CHECK_FALSE(parse_detail(R"({"code":" 401 ","message":"check code error"})", s, err));
    CHECK(err.find("401") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Print options: the switches the printer's start screen offers, on both the
// upload and printGcode, and the stored file's own estimate for the MCP gate.
// ---------------------------------------------------------------------------

TEST_CASE("printGcode carries all three print options", "[flashforge]") {
    PrintOptions options;
    options.leveling         = true;
    options.flow_calibration = true;
    options.time_lapse       = true;
    const auto g = make_print_gcode_payload("SN1", "CC1", "a.gcode", options, nlohmann::json::array({{{"toolId", 0}, {"slotId", 1}}}));
    CHECK(g["fileName"] == "a.gcode");
    CHECK(g["levelingBeforePrint"] == true);
    CHECK(g["flowCalibration"] == true);
    CHECK(g["timeLapseVideo"] == true);
    CHECK(g["useMatlStation"] == true);
    CHECK(g["gcodeToolCnt"] == 1);

    const auto off = make_print_gcode_payload("SN1", "CC1", "a.gcode", PrintOptions{}, nlohmann::json::array());
    CHECK(off["levelingBeforePrint"] == false);
    CHECK(off["flowCalibration"] == false);
    // Not in the printGcode body the firmware was seen to take: a print without a time-lapse sends the
    // keys it always sent, so a firmware that refuses an unknown key still prints it.
    CHECK_FALSE(off.contains("timeLapseVideo"));
    CHECK(off["useMatlStation"] == false);
}

TEST_CASE("upload extended_info round-trips the print options", "[flashforge]") {
    PrintOptions options;
    options.flow_calibration = true;
    const nlohmann::json mappings = nlohmann::json::array({{{"toolId", 0}, {"slotId", 2}}, {{"toolId", 1}, {"slotId", 3}}});

    const auto info = make_upload_extended_info(options, true, mappings);
    CHECK(info.at("levelingBeforePrint") == "0");
    CHECK(info.at("flowCalibration") == "1");
    CHECK(info.at("timeLapseVideo") == "0");
    CHECK(info.at("useMatlStation") == "1");
    CHECK(info.at("gcodeToolCnt") == "2");
    CHECK(nlohmann::json::parse(info.at("materialMappings")) == mappings);
    CHECK(read_upload_print_options(info) == options);

    const auto bare = make_upload_extended_info(PrintOptions{}, false, nlohmann::json::array());
    CHECK(bare.at("useMatlStation") == "0");
    CHECK(bare.at("gcodeToolCnt") == "0");
    CHECK(bare.at("materialMappings") == "[]");
}

TEST_CASE("an extended_info without the option keys reads as all off", "[flashforge]") {
    CHECK(read_upload_print_options({}) == PrintOptions{});
    CHECK(read_upload_print_options({{"flowCalibration", "yes"}}) == PrintOptions{}); // only "1" is on
}

TEST_CASE("a stored file's thumbnail is taken only as base64 of a PNG", "[flashforge]") {
    using nlohmann::json;
    // A PNG's signature and IHDR, padded and unpadded.
    CHECK(parse_gcode_thumbnail(json{{"code", 0}, {"imageData", "iVBORw0KGgoAAAANSUhEUg=="}}) == "iVBORw0KGgoAAAANSUhEUg==");
    CHECK(parse_gcode_thumbnail(json{{"imageData", "iVBORw0KGgoAAAANSUhE"}}) == "iVBORw0KGgoAAAANSUhE");
    // A JPEG, text the page would put in an attribute, a cut-off string, nothing at all.
    CHECK_FALSE(parse_gcode_thumbnail(json{{"imageData", "/9j/4AAQSkZJRgA="}}));
    CHECK_FALSE(parse_gcode_thumbnail(json{{"imageData", "iVBORw0KGgoAAAANSUhE\"><x"}}));
    CHECK_FALSE(parse_gcode_thumbnail(json{{"imageData", "iVBORw0KGgoAAAANSUh"}}));
    CHECK_FALSE(parse_gcode_thumbnail(json{{"imageData", "iVBORw0KGgoAAAANSU==="}}));
    CHECK_FALSE(parse_gcode_thumbnail(json{{"imageData", ""}}));
    CHECK_FALSE(parse_gcode_thumbnail(json{{"imageData", 7}}));
    CHECK_FALSE(parse_gcode_thumbnail(json{{"code", 1}}));
    CHECK_FALSE(parse_gcode_thumbnail(json::array()));
}

TEST_CASE("a stored file's filaments are its slicer's, as the printer lists them", "[flashforge]") {
    using nlohmann::json;
    // As 2.0.0 listed a two-plate test file (2026-10-22): one entry, plate 1's.
    const json list = {{"gcodeList", {"multi.gcode.3mf"}},
                       {"gcodeListDetail", {{{"gcodeFileName", "multi.gcode.3mf"}, {"gcodeToolCnt", 1},
                                             {"gcodeToolDatas", {{{"filamentWeight", 0.33}, {"materialColor", "#1B1B1B"},
                                                                  {"materialName", "PLA"}, {"slotId", 2}, {"toolId", 1}}}}}}}};
    CHECK(stored_file_filaments(list, "multi.gcode.3mf") == json::array({{{"tool_id", 1}, {"type", "PLA"}, {"color", "#1B1B1B"}}}));
    CHECK(stored_file_filaments(list, "other.gcode.3mf").empty());
    CHECK(stored_file_filaments(json{{"gcodeList", {"multi.gcode.3mf"}}}, "multi.gcode.3mf").empty()); // names only
    CHECK(stored_file_filaments(json::array(), "multi.gcode.3mf").empty());
    CHECK(awaiting_confirmation("completed"));
    CHECK(awaiting_confirmation("cancelled"));
    CHECK_FALSE(awaiting_confirmation("ready"));
}

TEST_CASE("parse_gcode_printing_time finds a stored file's time", "[flashforge]") {
    const auto response = nlohmann::json::parse(R"({"code":0,
        "gcodeList":["a.gcode","b.gcode","c.gcode","d.gcode","f.gcode"],
        "gcodeListDetail":[{"gcodeFileName":"a.gcode","printingTime":893},
                           {"gcodeFileName":"b.gcode","printingTime":" 7200 "},
                           {"gcodeFileName":"c.gcode","printingTime":0},
                           {"gcodeFileName":"d.gcode"},
                           {"gcodeFileName":"f.gcode","printingTime":893.6}]})");
    CHECK(parse_gcode_printing_time(response, "a.gcode") == 893L);
    CHECK(parse_gcode_printing_time(response, "b.gcode") == 7200L);           // the API types numbers loosely
    CHECK(parse_gcode_printing_time(response, "f.gcode") == 894L);            // a fraction rounds
    CHECK_FALSE(parse_gcode_printing_time(response, "c.gcode").has_value()); // 0: the printer does not know
    CHECK_FALSE(parse_gcode_printing_time(response, "d.gcode").has_value());
    CHECK_FALSE(parse_gcode_printing_time(response, "e.gcode").has_value()); // not stored
}

TEST_CASE("parse_gcode_printing_time takes a time that is not a positive number for unknown", "[flashforge]") {
    const auto time_of = [](const nlohmann::json& printing_time) {
        const nlohmann::json response = {{"gcodeListDetail", nlohmann::json::array({{{"gcodeFileName", "a.gcode"}, {"printingTime", printing_time}}})}};
        return parse_gcode_printing_time(response, "a.gcode");
    };
    CHECK_FALSE(time_of(true).has_value());   // a flag, not a time: never 1 s
    CHECK_FALSE(time_of(-60).has_value());
    CHECK_FALSE(time_of(-0.5).has_value());
    CHECK_FALSE(time_of("-60").has_value());
    CHECK_FALSE(time_of("12abc").has_value());
    CHECK_FALSE(time_of("nan").has_value());
    CHECK_FALSE(time_of("inf").has_value());
    CHECK_FALSE(time_of(std::numeric_limits<double>::infinity()).has_value());
    CHECK_FALSE(time_of(nullptr).has_value());
    CHECK_FALSE(time_of(nlohmann::json::array({60})).has_value());
}

TEST_CASE("parse_gcode_printing_time reads a gcodeList object too", "[flashforge]") {
    CHECK(parse_gcode_printing_time(nlohmann::json::parse(R"({"gcodeList":[{"gcodeFileName":"a.gcode","printingTime":60}]})"), "a.gcode") == 60L);
    CHECK_FALSE(parse_gcode_printing_time(nlohmann::json::parse(R"({"gcodeList":["a.gcode"]})"), "a.gcode").has_value());
    CHECK_FALSE(parse_gcode_printing_time(nlohmann::json(), "a.gcode").has_value());
}

TEST_CASE("Only a Creator 5 or 5 Pro is known to offer calibration on its start screen", "[flashforge]") {
    CHECK(start_screen_offers_calibration(kPidCreator5));
    CHECK(start_screen_offers_calibration(kPidCreator5Pro));
    // Other local-API machines (Adventurer 5M, AD5X, ...) have not been checked, and a status without
    // a product id says nothing.
    CHECK_FALSE(start_screen_offers_calibration(0));
    CHECK_FALSE(start_screen_offers_calibration(38));
    CHECK_FALSE(start_screen_offers_calibration(-1));
}

TEST_CASE("printer_model_name names the machine for a report", "[flashforge]") {
    PrinterStatus creator;
    creator.model = "Creator 5 Pro";
    creator.pid   = kPidCreator5Pro;
    CHECK(printer_model_name(creator) == "Creator 5 Pro");

    PrinterStatus nameless;
    nameless.pid = 38;
    CHECK(printer_model_name(nameless) == "product id 38");
    CHECK(printer_model_name(PrinterStatus{}) == "unknown");
}
