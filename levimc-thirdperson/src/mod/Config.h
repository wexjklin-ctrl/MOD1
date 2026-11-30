#pragma once

#include <filesystem>

namespace thirdperson {

// Camera parameters that replace the vanilla `minecraft:third_person` preset.
// Units are blocks. Stored in <mod config dir>/config.ini (key=value, '#' comments).
struct Config {
    int   preset        = 1;     // 0 = custom (use values below), 1 = shoulder, 2 = center, 3 = long distance
    float radius        = 3.2f;  // distance behind the player
    float viewOffsetX   = 0.65f; // + = camera slides to the right (over-the-shoulder)
    float viewOffsetY   = 0.15f; // + = camera slides up in view space
    float entityOffsetX = 0.0f;
    float entityOffsetY = 0.0f;
    float entityOffsetZ = 0.0f;
    bool  overrideFront = false; // also change `minecraft:third_person_front`
    bool  logPresets    = true;  // log every preset name the game applies (diagnostics)
};

// Reads (and, if missing, creates) the config file. Never throws.
Config loadConfig(std::filesystem::path const& dir);

} // namespace thirdperson
