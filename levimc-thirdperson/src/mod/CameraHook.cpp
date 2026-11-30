#include "mod/CameraHook.h"

#include "mod/ThirdPersonMod.h"

#include "ll/api/memory/Hook.h"

#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/minecraft_camera/CameraRegistry.h"
#include "mc/deps/shared_types/v1_26_50/camera/CameraPreset.h"
#include "mc/world/level/storage/Experiments.h"

#include <memory>
#include <string>

namespace thirdperson::camera {

namespace {

Config gCfg;
int    gLoggedPresets = 0;

void log(std::string const& m) { ThirdPersonMod::getInstance().getSelf().getLogger().info(m); }

} // namespace

// The game applies every camera preset (minecraft:first_person, minecraft:third_person, ...) to a camera
// entity through this function. We change the numbers of the vanilla third-person preset before it is applied,
// so the vanilla perspective button (F5) switches to our over-the-shoulder camera.
LL_TYPE_STATIC_HOOK(
    ApplyPresetHook,
    ll::memory::HookPriority::Normal,
    CameraRegistry,
    &CameraRegistry::_applyPresetValues,
    void,
    uint64                                       presetIndex,
    ::OwnerPtr<::EntityId>&                      cameraEntity,
    ::SharedTypes::v1_26_50::CameraPreset const& preset,
    ::Experiments const&                         experiments
) {
    std::string const& name = preset.mName.get().mValue;

    if (gCfg.logPresets && gLoggedPresets < 64) {
        ++gLoggedPresets;
        log("camera preset applied: " + name + " (index " + std::to_string(presetIndex) + ")");
    }

    bool isBack  = name == "minecraft:third_person";
    bool isFront = name == "minecraft:third_person_front";
    if (isBack || (isFront && gCfg.overrideFront)) {
        auto& p = const_cast<::SharedTypes::v1_26_50::CameraPreset&>(preset);
        float side = isFront ? -1.0f : 1.0f;
        p.mRadius       = gCfg.radius;
        p.mViewOffset   = ::Vec2{gCfg.viewOffsetX * side, gCfg.viewOffsetY};
        p.mEntityOffset = ::Vec3{gCfg.entityOffsetX, gCfg.entityOffsetY, gCfg.entityOffsetZ};
        log("third-person preset overridden: " + name + " radius=" + std::to_string(gCfg.radius)
            + " viewOffset=(" + std::to_string(gCfg.viewOffsetX * side) + "," + std::to_string(gCfg.viewOffsetY) + ")");
    }

    origin(presetIndex, cameraEntity, preset, experiments);
}

namespace {
std::unique_ptr<ll::memory::HookRegistrar<ApplyPresetHook>> gRegistrar;
} // namespace

bool install(Config const& cfg) {
    gCfg = cfg;
    if (gRegistrar) return true;
    gRegistrar = std::make_unique<ll::memory::HookRegistrar<ApplyPresetHook>>();
    return true;
}

void uninstall() { gRegistrar.reset(); }

} // namespace thirdperson::camera
