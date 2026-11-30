#pragma once

#include <filesystem>

namespace thirdperson {

// Mirrors the options of the dynamic-third-person-camera addon (keys "dtp:*" without the prefix).
// Stored in <mod config dir>/config.ini (key=value, '#' comments). preset: 0 custom (values from the file),
// 1 Shoulder, 2 Dynamic, 3 Long distance, 4 Center (same presets as the addon).
struct Config {
    int   preset             = 0;
    bool  dynamicFpp         = true;
    bool  verticalSmooth     = true;
    float verticalSmoothSpd  = 10.f;
    bool  advanceCamRot      = true;
    bool  follow             = false;
    float followStrength     = 15.f;
    int   scope              = 1;   // 0 none, 1 aim mode, 2 first person
    float aimDist            = 1.f;
    bool  pbt                = true; // target stabilizer
    bool  peek               = true;
    float peekDist           = 1.f;
    bool  rideFpp            = true;
    float rideDist           = 2.f;
    float rideSpeed          = 10.f;
    bool  freeLook           = true;
    float addDist            = 0.f;
    float addX               = 0.f;
    float addY               = 0.f;
    bool  logCamera          = true;
};

// Reads (and, if missing, creates) the config file. Never throws.
Config loadConfig(std::filesystem::path const& dir);

} // namespace thirdperson
