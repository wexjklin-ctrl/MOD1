#include "mod/Config.h"

#include <cstdlib>
#include <fstream>
#include <map>
#include <string>

namespace thirdperson {

namespace {

std::string trim(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

using KV = std::map<std::string, std::string>;

// Same tables as config_preset in the addon's main.js (index 1..4).
KV presetTable(int p) {
    switch (p) {
    case 1: // Shoulder Camera
        return {{"dynamic_fpp", "true"}, {"ride_speed", "10"}, {"free_look", "false"}, {"vertical_smooth", "true"},
                {"vertical_smooth_speed", "10"}, {"pbt", "true"}, {"scope", "1"}, {"peek", "true"},
                {"follow_strength", "20"}, {"advance_cam_rot", "false"}, {"follow", "true"}, {"aim_dist", "-1"},
                {"peek_dist", "0"}, {"add_x", "-7"}, {"add_dist", "-9"}, {"add_y", "0"}, {"ride_dist", "1"},
                {"ride_fpp", "false"}};
    case 2: // Dynamic Camera
        return {{"dynamic_fpp", "true"}, {"ride_speed", "10"}, {"free_look", "true"}, {"vertical_smooth", "true"},
                {"vertical_smooth_speed", "10"}, {"pbt", "true"}, {"scope", "1"}, {"peek", "true"},
                {"follow_strength", "15"}, {"advance_cam_rot", "true"}, {"follow", "false"}, {"peek_dist", "3"},
                {"ride_dist", "2"}, {"add_dist", "0"}, {"add_x", "0"}, {"add_y", "0"}, {"aim_dist", "1"},
                {"ride_fpp", "false"}};
    case 3: // Long Distance Camera
        return {{"dynamic_fpp", "true"}, {"free_look", "true"}, {"vertical_smooth", "true"}, {"pbt", "true"},
                {"advance_cam_rot", "false"}, {"follow", "true"}, {"peek_dist", "0"}, {"add_dist", "40"},
                {"add_x", "0"}, {"aim_dist", "5"}, {"scope", "0"}, {"follow_strength", "43"}, {"add_y", "2"},
                {"ride_dist", "6"}, {"ride_speed", "20"}, {"vertical_smooth_speed", "60"}, {"peek", "false"},
                {"ride_fpp", "false"}};
    case 4: // Center Camera
        return {{"dynamic_fpp", "true"}, {"ride_speed", "10"}, {"free_look", "false"}, {"vertical_smooth", "true"},
                {"vertical_smooth_speed", "10"}, {"pbt", "true"}, {"peek", "true"}, {"advance_cam_rot", "false"},
                {"follow", "true"}, {"peek_dist", "0"}, {"ride_dist", "1"}, {"follow_strength", "16"},
                {"aim_dist", "1"}, {"add_dist", "0"}, {"add_x", "0"}, {"add_y", "1"}, {"scope", "0"},
                {"ride_fpp", "false"}};
    default: return {};
    }
}

bool   b(KV const& m, char const* k, bool d) { auto it = m.find(k); return it == m.end() ? d : (it->second == "true" || it->second == "1"); }
float  f(KV const& m, char const* k, float d) { auto it = m.find(k); return it == m.end() ? d : static_cast<float>(std::atof(it->second.c_str())); }

void writeDefault(std::filesystem::path const& file) {
    std::ofstream o(file);
    if (!o) return;
    o << "# Dynamic Third Person Camera (LeviLauncher client mod) - same options as the addon.\n"
         "# Changes apply on the next game start.\n"
         "# preset: 0 = custom (values below), 1 = Shoulder, 2 = Dynamic, 3 = Long distance, 4 = Center.\n"
         "# With preset != 0 the values below are ignored (same as the addon).\n"
         "preset=0\n"
         "dynamic_fpp=true\n"
         "vertical_smooth=true\n"
         "vertical_smooth_speed=10\n"
         "advance_cam_rot=true\n"
         "follow=false\n"
         "follow_strength=15\n"
         "scope=1\n"
         "aim_dist=1\n"
         "pbt=true\n"
         "peek=true\n"
         "peek_dist=1\n"
         "ride_fpp=true\n"
         "ride_dist=2\n"
         "ride_speed=10\n"
         "free_look=true\n"
         "add_dist=0\n"
         "add_x=0\n"
         "add_y=0\n"
         "log_camera=1\n";
}

} // namespace

Config loadConfig(std::filesystem::path const& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto file = dir / "config.ini";
    std::ifstream in(file);
    if (!in) { writeDefault(file); in.open(file); }

    KV          kv;
    std::string line;
    while (in && std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        if (k.rfind("dtp:", 0) == 0) k = k.substr(4);
        kv[k] = trim(line.substr(eq + 1));
    }
    Config c;
    c.preset    = kv.count("preset") ? std::atoi(kv["preset"].c_str()) : 0;
    c.logCamera = b(kv, "log_camera", true);
    if (c.preset >= 1 && c.preset <= 4) kv = [&] { auto t = presetTable(c.preset); t["log_camera"] = kv["log_camera"]; return t; }();

    c.dynamicFpp        = b(kv, "dynamic_fpp", true);
    c.verticalSmooth    = b(kv, "vertical_smooth", true);
    c.verticalSmoothSpd = f(kv, "vertical_smooth_speed", 10.f);
    c.advanceCamRot     = b(kv, "advance_cam_rot", true);
    c.follow            = b(kv, "follow", false);
    c.followStrength    = f(kv, "follow_strength", 15.f);
    c.scope             = static_cast<int>(f(kv, "scope", 1.f));
    c.aimDist           = f(kv, "aim_dist", 1.f);
    c.pbt               = b(kv, "pbt", true);
    c.peek              = b(kv, "peek", true);
    c.peekDist          = f(kv, "peek_dist", 1.f);
    c.rideFpp           = b(kv, "ride_fpp", true);
    c.rideDist          = f(kv, "ride_dist", 2.f);
    c.rideSpeed         = f(kv, "ride_speed", 10.f);
    c.freeLook          = b(kv, "free_look", true);
    c.addDist           = f(kv, "add_dist", 0.f);
    c.addX              = f(kv, "add_x", 0.f);
    c.addY              = f(kv, "add_y", 0.f);
    return c;
}

} // namespace thirdperson
