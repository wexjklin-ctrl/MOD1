#include "mod/ThirdPersonMod.h"

#include "mod/CameraHook.h"
#include "mod/Config.h"

#include "ll/api/mod/RegisterHelper.h"

namespace thirdperson {

ThirdPersonMod& ThirdPersonMod::getInstance() {
    static ThirdPersonMod instance;
    return instance;
}

bool ThirdPersonMod::load() {
    getSelf().getLogger().info("Third Person Camera loaded.");
    return true;
}

bool ThirdPersonMod::enable() {
    Config cfg = loadConfig(getSelf().getConfigDir());
    getSelf().getLogger().info("Config: preset=" + std::to_string(cfg.preset) + " distance_offset=" + std::to_string(cfg.distanceOffset));
    if (camera::install(cfg)) {
        getSelf().getLogger().info("Camera preset hook installed. Press the perspective button (F5) to enter third person.");
    } else {
        getSelf().getLogger().error("Could not install camera hook.");
    }
    return true;
}

bool ThirdPersonMod::disable() {
    camera::uninstall();
    getSelf().getLogger().info("Third Person Camera disabled.");
    return true;
}

} // namespace thirdperson

LL_REGISTER_MOD(thirdperson::ThirdPersonMod, thirdperson::ThirdPersonMod::getInstance());
