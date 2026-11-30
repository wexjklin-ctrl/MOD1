#include "mod/Config.h"

#include <cstdlib>
#include <fstream>
#include <string>

namespace thirdperson {

namespace {

std::string trim(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

void applyPreset(Config& c) {
    switch (c.preset) {
    case 1: // shoulder
        c.radius = 3.2f; c.viewOffsetX = 0.65f; c.viewOffsetY = 0.15f; break;
    case 2: // center
        c.radius = 3.6f; c.viewOffsetX = 0.0f; c.viewOffsetY = 0.1f; break;
    case 3: // long distance
        c.radius = 7.0f; c.viewOffsetX = 0.0f; c.viewOffsetY = 0.5f; break;
    default: break;
    }
}

void writeDefault(std::filesystem::path const& file, Config const& c) {
    std::ofstream o(file);
    if (!o) return;
    o << "# Third Person Camera (LeviLauncher client mod)\n"
         "# Changes apply the next time the game (re)loads camera presets: rejoin the world.\n"
         "# preset: 0 = custom (use the numeric values below), 1 = shoulder, 2 = center, 3 = long distance\n"
         "# With preset != 0 the numeric radius / view_offset values are ignored.\n"
      << "preset=" << c.preset << "\n"
      << "radius=" << c.radius << "\n"
      << "view_offset_x=" << c.viewOffsetX << "\n"
      << "view_offset_y=" << c.viewOffsetY << "\n"
      << "entity_offset_x=" << c.entityOffsetX << "\n"
      << "entity_offset_y=" << c.entityOffsetY << "\n"
      << "entity_offset_z=" << c.entityOffsetZ << "\n"
      << "override_front=" << (c.overrideFront ? 1 : 0) << "\n"
      << "log_presets=" << (c.logPresets ? 1 : 0) << "\n";
}

} // namespace

Config loadConfig(std::filesystem::path const& dir) {
    Config c;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto file = dir / "config.ini";
    std::ifstream in(file);
    if (!in) {
        applyPreset(c);
        writeDefault(file, c);
        return c;
    }
    std::string line;
    bool        presetSeen = false;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));
        float       f = static_cast<float>(std::atof(v.c_str()));
        if (k == "preset") { c.preset = std::atoi(v.c_str()); presetSeen = true; }
        else if (k == "radius") c.radius = f;
        else if (k == "view_offset_x") c.viewOffsetX = f;
        else if (k == "view_offset_y") c.viewOffsetY = f;
        else if (k == "entity_offset_x") c.entityOffsetX = f;
        else if (k == "entity_offset_y") c.entityOffsetY = f;
        else if (k == "entity_offset_z") c.entityOffsetZ = f;
        else if (k == "override_front") c.overrideFront = std::atoi(v.c_str()) != 0;
        else if (k == "log_presets") c.logPresets = std::atoi(v.c_str()) != 0;
    }
    (void)presetSeen;
    if (c.preset != 0) applyPreset(c); // a non-zero preset wins over the numeric values below
    return c;
}

} // namespace thirdperson
