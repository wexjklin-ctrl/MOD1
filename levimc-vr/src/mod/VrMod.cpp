#include "mod/VrMod.h"

#include "mod/Vr.h"

#include "ll/api/mod/RegisterHelper.h"

namespace vr {

VrMod& VrMod::getInstance() {
    static VrMod instance;
    return instance;
}

bool VrMod::load() {
    getSelf().getLogger().info("VR mod loaded (spike).");
    return true;
}

bool VrMod::enable() {
    xr::install([](std::string const& m) { VrMod::getInstance().getSelf().getLogger().info(m); });
    return true;
}

bool VrMod::disable() {
    xr::uninstall();
    return true;
}

} // namespace vr

LL_REGISTER_MOD(vr::VrMod, vr::VrMod::getInstance());
