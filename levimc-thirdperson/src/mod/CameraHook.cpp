#include "mod/CameraHook.h"

#include "mod/ThirdPersonMod.h"

#include "ll/api/memory/Hook.h"

#include "mc/client/game/IClientInstance.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"

#include <glm/glm.hpp>

#include <memory>
#include <string>

namespace thirdperson::camera {

namespace {

Config gCfg;
int    gLastPerspective = -1;
int    gAppliedFrames   = 0;

void log(std::string const& m) { ThirdPersonMod::getInstance().getSelf().getLogger().info(m); }

} // namespace

// Called every frame to build the world camera. After the vanilla code has produced the camera, and only while the
// player is in the vanilla third-person (back) view, we slide the view by a configurable offset
// (over-the-shoulder / closer / farther). The vanilla perspective button (F5) keeps working as usual.
LL_TYPE_INSTANCE_HOOK(
    SetupCameraHook,
    ll::memory::HookPriority::Normal,
    LevelRendererPlayer,
    &LevelRendererPlayer::setupCamera,
    void,
    ::mce::Camera& camera,
    float          a
) {
    origin(camera, a);

    int perspective = this->mClientInstance.get().getOptions().getPlayerViewPerspective();
    if (gCfg.logCamera && perspective != gLastPerspective) {
        gLastPerspective = perspective;
        log("player view perspective is now " + std::to_string(perspective) + " (0 first, 1 third back, 2 third front)");
    }
    if (perspective != 1) return;

    glm::vec3 right = camera.mRight.get();
    glm::vec3 up    = camera.mUp.get();
    glm::vec3 fwd   = camera.mForward.get();

    // Moving the camera along its forward axis brings it closer to the player, so "farther" is -forward.
    glm::vec3 d = right * gCfg.viewOffsetX + up * gCfg.viewOffsetY - fwd * gCfg.distanceOffset;

    // view = view * T(-d) moves the eye by +d in world space, using the engine's own matrix convention.
    camera.viewMatrixStack.get().getTop().translate(-d.x, -d.y, -d.z);
    camera.updateViewMatrixDependencies();

    if (gCfg.logCamera && gAppliedFrames < 3) {
        ++gAppliedFrames;
        log("third-person camera offset applied d=(" + std::to_string(d.x) + "," + std::to_string(d.y) + ","
            + std::to_string(d.z) + ")");
    }
}

namespace {
std::unique_ptr<ll::memory::HookRegistrar<SetupCameraHook>> gRegistrar;
} // namespace

bool install(Config const& cfg) {
    gCfg = cfg;
    if (gRegistrar) return true;
    gRegistrar = std::make_unique<ll::memory::HookRegistrar<SetupCameraHook>>();
    return true;
}

void uninstall() { gRegistrar.reset(); }

} // namespace thirdperson::camera
