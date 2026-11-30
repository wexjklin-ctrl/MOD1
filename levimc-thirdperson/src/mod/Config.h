#pragma once

#include <filesystem>

namespace thirdperson {

// Offsets applied to the vanilla third-person camera (view space, units = blocks).
// Stored in <mod config dir>/config.ini (key=value, '#' comments).
struct Config {
    int   preset         = 1;     // 0 = custom (use values below), 1 = shoulder, 2 = center, 3 = long distance
    float viewOffsetX    = 0.65f; // + = camera slides to the right (over-the-shoulder)
    float viewOffsetY    = 0.15f; // + = camera slides up
    float distanceOffset = -0.8f; // + = camera farther from the player, - = closer
    bool  logCamera      = true;  // write a few diagnostic lines to the log
};

// Reads (and, if missing, creates) the config file. Never throws.
Config loadConfig(std::filesystem::path const& dir);

} // namespace thirdperson
