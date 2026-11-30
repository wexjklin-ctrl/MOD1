#include "mod/CameraHook.h"

#include "mod/ThirdPersonMod.h"

#include "ll/api/memory/Hook.h"

#include "mc/client/game/IClientInstance.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/game/LevelRendererPlayer.h"
#include "mc/deps/core/math/Matrix.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>

// Port of the "Dynamic Third Person Camera" addon (scripts/main.js) to a client-side camera.
// The addon ran every game tick on the server and sent `camera @s set dtp:dynamic_third_person ease .. pos .. rot ..`.
// Here the same per-tick logic runs on the client and its result replaces the vanilla "third person back" camera
// (the F5 view). Where the addon switched to `minecraft:first_person` (dynamic first person), we switch the
// player's perspective option to first person and back.

namespace thirdperson::camera {

namespace {

constexpr float kPi  = 3.14159265358979f;
constexpr float kD2R = kPi / 180.f;
constexpr float kR2D = 180.f / kPi;

struct V3 {
    float x = 0, y = 0, z = 0;
};
V3    operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3    operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3    operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float len(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
float dist(V3 a, V3 b) { return len(a - b); }
V3    norm(V3 a) {
    float l = len(a);
    return l > 1e-6f ? a * (1.f / l) : V3{0, 0, 1};
}
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 toV3(glm::vec3 const& v) { return {v.x, v.y, v.z}; }

float wrap180(float a) {
    a = std::fmod(a + 180.f, 360.f);
    if (a < 0) a += 360.f;
    return a - 180.f;
}

// Minecraft (Bedrock) look direction for yaw/pitch in degrees.
V3 dirFromRot(float pitch, float yaw) {
    float cp = std::cos(pitch * kD2R);
    return {-std::sin(yaw * kD2R) * cp, -std::sin(pitch * kD2R), std::cos(yaw * kD2R) * cp};
}

Config gCfg;

void log(std::string const& m) { ThirdPersonMod::getInstance().getSelf().getLogger().info(m); }

// ---- state of the addon's per-player tables (one local player) ----------------------------------------------
struct State {
    bool   init            = false;
    float  transisionRot   = 0;
    float  transisionLean  = 0;
    int    lean            = 1;
    float  mountSpeed      = 0;
    float  aimDistState    = 0;
    int    playerFpp       = 0;
    int    indoorTicks     = 0;
    float  playerLook      = 32.f;
    float  prevYaw         = 0;
    bool   haveRotView     = false;
    float  rotViewY        = 0; // vertical smooth (absolute y relative to eye, see below)
    // result of the last tick, expressed relative to the eye so that it follows the player every frame
    bool   wantFpp         = false;
    V3     offset;              // camera position - eye
    float  rotPitch        = 0, rotYaw = 0;
    float  ease            = 0.1f;
    // smoothed (eased) camera as it is actually shown
    bool   haveCam         = false;
    V3     camOff;
    float  camPitch        = 0, camYaw = 0;
};
State gS;

// ---- perspective mode bookkeeping -----------------------------------------------------------------------
bool gWantThird    = false; // user is in our third-person mode (F5 once)
bool gForcedFpp    = false; // we switched the option to first person (dynamic FPP)
int  gLastPersp    = -1;
int  gOurLastSet   = -1;
int  gFrameCount   = 0;
int  gApplied      = 0;
int  gConvention   = 0;     // 0 unknown, 1 column vectors (glm), 2 row vectors (transposed)
std::chrono::steady_clock::time_point gLastTick, gLastFrame;
bool gHaveTime = false;

bool clipRay(BlockSource& region, V3 from, V3 dirUnit, float maxDist, V3& hit) {
    if (maxDist <= 0.01f) return false;
    Vec3 a{from.x, from.y, from.z};
    V3   toV = from + dirUnit * maxDist;
    Vec3 b{toV.x, toV.y, toV.z};
    auto always = [](::BlockSource const&, ::Block const&, bool) { return true; };
    ::HitResult r = region.clip(a, b, false, ::ShapeType::Collision, static_cast<int>(maxDist) + 2, true, false, nullptr, always, false);
    if (r.mType != ::HitResultType::Tile) return false;
    hit = {r.mPos.x, r.mPos.y, r.mPos.z};
    return true;
}

struct Inputs {
    V3    eye, feet, view, vel;
    float pitch, yaw;
    bool  sneaking, riding, inWater;
    bool  aiming;      // using an item (bow/crossbow/...)
    bool  spyglass;
    BlockSource* region;
    ::Level*     level;
};

// One game tick (20 Hz) of the addon's logic. Fills gS.wantFpp / gS.offset / gS.rot* / gS.ease.
void tick(Inputs const& in) {
    Config const& c = gCfg;
    State&        s = gS;
    V3 const&     loc = in.eye;
    V3 const&     pos = in.feet;
    float         rotX = in.pitch, rotY = in.yaw;

    if (!s.init) {
        s.init = true; s.prevYaw = rotY; s.playerLook = 32.f; s.lean = 1;
    }
    s.playerFpp = std::max(s.playerFpp - 1, 0);

    V3    vel     = in.vel;
    float speed   = len(vel);

    bool fpp = false;

    // --- dynamic first person: enclosed space (8 rays around the head) ---
    if (c.dynamicFpp) {
        static const V3 dirs[8] = {{1, 1, 0}, {-1, 1, 0}, {0, 1, 1}, {0, 1, -1}, {1, 1, 1}, {1, 1, -1}, {-1, 1, -1}, {-1, 1, 1}};
        int air = 0;
        V3  origin{pos.x, pos.y + 2.f, pos.z};
        for (auto const& d : dirs) {
            V3 h;
            if (clipRay(*in.region, origin, norm(d), 4.f, h)) ++air;
            if (air == 4) break;
        }
        if (air > 3) s.indoorTicks = 10;
        if (s.indoorTicks > 0) { fpp = true; s.playerFpp = 10; --s.indoorTicks; }
    }

    float rotTemp = std::floor(std::atan2(vel.z, vel.x) * kR2D - 90.f);
    if (rotTemp < -180.f) rotTemp += 360.f;
    float deltaRot = std::fabs(rotTemp - std::floor(rotY));
    deltaRot       = std::min(deltaRot, 360.f - deltaRot);

    float dirTransision = 1.f;
    float perspective   = std::min(std::max(wrap180(s.prevYaw - rotY), -10.f), 10.f);
    if (s.transisionRot > 0) { if (perspective < s.transisionRot) dirTransision = 0.3f; }
    else if (s.transisionRot < 0) { if (perspective > s.transisionRot) dirTransision = 0.3f; }
    if (c.advanceCamRot) {
        dirTransision *= std::min(speed * 3.f, 1.f) * 0.9f + 0.1f;
        s.transisionRot = std::min(std::max((s.transisionRot + perspective * dirTransision * 0.5f) * (0.9975f + std::min(speed * 3.f, 1.f) * 0.0025f), -15.f), 15.f);
    }
    s.prevYaw = rotY;

    // camera_option
    float optX = 0, optY = 2, optDist = 1, optRotY = 0, optEase = 0.1f;

    if (c.rideFpp && in.riding) { fpp = true; s.playerFpp = std::max(s.playerFpp, 2); }

    float set = (c.rideSpeed / 10.f - 1.f) * 0.09f;
    if (in.riding && c.rideSpeed != 0.f) {
        optEase       = 0.2f;
        s.mountSpeed  = std::min((s.mountSpeed + speed * (0.46f + set * 4.f)) * (0.9f + set), c.rideDist);
        optDist       = 1.f + s.mountSpeed;
    }

    if (c.advanceCamRot) {
        float t = std::max(std::min(s.transisionRot, 10.f), -10.f) * 0.75f;
        optX += t; optRotY += t;
    }
    optX += c.addX;
    optY += c.addY;
    optDist += std::sqrt((c.addX + 0.01f) * (c.addX + 0.01f) + (c.addY + 0.01f) * (c.addY + 0.01f)) * 0.1f;

    if (in.sneaking && c.peek) {
        if (c.advanceCamRot && s.lean == 0) {
            if (s.transisionRot > 1) s.lean = -1;
            else if (s.transisionRot < -1) s.lean = 1;
        }
        s.transisionLean = (s.transisionLean + perspective) * 0.9f;
        if (s.transisionLean > 10) s.lean = 1;
        else if (s.transisionLean < -10) s.lean = -1;
        optX    = -7.f * s.lean;
        optY    = 3.f;
        optRotY = -5.f * s.lean;
        optDist += c.peekDist;
        optEase = 0.3f;
    } else {
        s.lean = 0;
    }

    bool aim = in.aiming;
    if (aim && c.scope == 1) {
        s.aimDistState += 0.02f;
        if (in.spyglass) { fpp = true; s.playerFpp = std::max(s.playerFpp, 1); }
        optX    = (-6.f - std::min(s.aimDistState, 1.f) * 2.f) * ((s.transisionRot > 0 && c.advanceCamRot) ? -1.f : 1.f);
        optY    = 1.f;
        optRotY = (s.transisionRot < 0 && c.advanceCamRot) ? 5.f : -5.f;
        optDist -= std::min(s.aimDistState, 1.f) * (1.f + c.aimDist * 0.1f);
        optDist += (1.f + c.aimDist);
        optDist = std::max(optDist, 1.3f);
        optEase = 0.2f;
    } else {
        s.aimDistState = 0;
    }
    if (aim && c.scope == 2) { fpp = true; s.playerFpp = std::max(s.playerFpp, 2); }

    float rx = (rotX + 45.f + optY * 10.f) * kD2R;
    float ry = (rotY + optX * 10.f) * kD2R;
    V3    ra{0, std::cos(rx) - std::sin(rx), std::sin(rx) + std::cos(rx)};
    ra = {std::cos(ry) * ra.x - std::sin(ry) * ra.z, ra.y, std::sin(ry) * ra.x + std::cos(ry) * ra.z};

    optDist += c.addDist / 10.f;
    if (c.follow) optDist += (std::min(deltaRot, 180.f) / 180.f) * speed;

    V3    viewRes   = {-(in.view.x + ra.x), -(in.view.y + ra.y), -(in.view.z + ra.z)};
    float compiled  = len(viewRes);
    V3    locRes    = loc + viewRes * optDist;
    viewRes         = viewRes * (1.f / compiled);
    float distBlock = compiled * optDist * 2.f;
    float locToCam  = distBlock, locToPos = distBlock;
    {
        V3 hit;
        if (clipRay(*in.region, loc, viewRes, distBlock, hit)) {
            locToCam = dist(hit, loc);
            locToPos = dist(hit, pos);
            locRes   = hit - viewRes;
        }
    }
    if (c.dynamicFpp && (locToCam < 1.5f || locToPos < 1.f)) { fpp = true; s.playerFpp = std::max(s.playerFpp, 2); }

    float rotResX = rotX, rotResY = rotY + optRotY;
    optEase += (1.f - std::min(deltaRot, 180.f) / 180.f) * speed * 0.5f;

    float smoothY = 0.5f;
    if (c.verticalSmooth) {
        if (!s.haveRotView) { s.haveRotView = true; s.rotViewY = locRes.y; }
        smoothY *= c.verticalSmoothSpd / 10.f;
        if (vel.y == 0.f) smoothY = 10.f;
        float k = std::min((std::fabs(vel.y) * 0.9f + 0.1f) * smoothY, 1.f);
        s.rotViewY = s.rotViewY * (1.f - k) + locRes.y * k;
        locRes.y   = s.rotViewY;
    }

    s.wantFpp = fpp || s.playerFpp > 0;
    if (s.wantFpp) return;

    if (rotResX > 0) {
        rotResX = std::min(rotResX, 90.f);
        float t = std::pow(std::sin(rotResX / 90.f * kPi / 2.f), 2.f);
        locRes.x = locRes.x * (1.f - t) + pos.x * t;
        locRes.z = locRes.z * (1.f - t) + pos.z * t;
    }

    if (c.pbt) {
        float selectDist = s.playerLook, selectSpeed = 0.01f;
        bool  found = false;
        ::HitResult const& hr = in.level->getHitResult();
        if (hr.mType == ::HitResultType::Entity) {
            selectDist = dist({hr.mPos.x, hr.mPos.y, hr.mPos.z}, loc);
            found      = true;
        } else {
            V3 hit;
            if (clipRay(*in.region, loc, in.view, 128.f, hit)) { selectDist = dist(hit, loc); found = true; }
        }
        if (found) selectSpeed = 0.01f + (1.f - std::fabs(selectDist - s.playerLook) / 128.f) * 0.04f;
        s.playerLook = s.playerLook * (1.f - selectSpeed) + selectDist * selectSpeed;
        V3    target = loc + in.view * s.playerLook;
        V3    d      = locRes - target;
        float dxz    = std::sqrt(d.x * d.x + d.z * d.z);
        float ny     = std::atan2(d.x, -d.z) * kR2D;
        if (ny < -180.f) ny += 360.f;
        rotResY = ny;
        rotResX = std::atan2(dxz, -d.y) * kR2D - 90.f;
    }

    if (c.follow) optEase = c.followStrength / 100.f;
    else if (optEase > 0.5f) optEase = 0.5f;

    s.offset   = locRes - loc;
    s.rotPitch = rotResX;
    s.rotYaw   = rotResY;
    s.ease     = std::max(optEase, 0.02f);
}

// Rewrites the view matrix so that the camera sits at newPos looking along newDir (world space), keeping whatever
// conventions the engine uses (checked at runtime against its own camera vectors).
bool applyCamera(::mce::Camera& camera, V3 const& newPos, float newPitch, float newYaw, V3 const& playerView) {
    glm::mat4& V = camera.viewMatrixStack.get().getTop()._m.get();
    V3         P = toV3(camera.mPosition.get());
    V3         R = toV3(camera.mRight.get()), U = toV3(camera.mUp.get()), F = toV3(camera.mForward.get());

    auto toCam = [](glm::mat4 const& m, V3 p) { glm::vec4 r = m * glm::vec4(p.x, p.y, p.z, 1.f); return V3{r.x, r.y, r.z}; };
    if (gConvention == 0) {
        float a = len(toCam(V, P)), b = len(toCam(glm::transpose(V), P));
        gConvention = a <= b ? 1 : 2;
        log("view matrix convention: " + std::string(gConvention == 1 ? "column" : "row") + " (|V*P|=" + std::to_string(a)
            + " |Vt*P|=" + std::to_string(b) + ")");
    }

    V3 Y{0, 1, 0};
    V3 Lold = norm(cross(Y, playerView));
    float sF = (F.x * playerView.x + F.y * playerView.y + F.z * playerView.z) >= 0 ? 1.f : -1.f;
    float sR = (R.x * Lold.x + R.y * Lold.y + R.z * Lold.z) >= 0 ? 1.f : -1.f;
    float sU = U.y >= 0 ? 1.f : -1.f;

    V3 d  = dirFromRot(newPitch, newYaw);
    V3 L  = norm(cross(Y, d));
    V3 Un = cross(d, L);
    V3 F2 = d * sF, R2 = L * sR, U2 = Un * sU;

    glm::mat3 B (glm::vec3(R.x, R.y, R.z), glm::vec3(U.x, U.y, U.z), glm::vec3(F.x, F.y, F.z));
    glm::mat3 B2(glm::vec3(R2.x, R2.y, R2.z), glm::vec3(U2.x, U2.y, U2.z), glm::vec3(F2.x, F2.y, F2.z));
    glm::mat3 rotInv = B * glm::transpose(B2);

    auto T = [](V3 t) { glm::mat4 m(1.f); m[3] = glm::vec4(t.x, t.y, t.z, 1.f); return m; };
    glm::mat4 Rm(rotInv);

    glm::mat4 Vc = gConvention == 1 ? V : glm::transpose(V);
    glm::mat4 V2 = Vc * T(P) * Rm * T(newPos * -1.f);
    V = gConvention == 1 ? V2 : glm::transpose(V2);
    camera.updateViewMatrixDependencies();
    return true;
}

void setPersp(::IClientInstance& ci, int v) {
    ci.getOptions().setPlayerViewPerspective(v);
    gOurLastSet = v;
    gLastPersp  = v;
}

} // namespace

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

    ::IClientInstance& ci     = this->mClientInstance;
    ::LocalPlayer*     player = ci.getLocalPlayer();
    ::BlockSource*     region = ci.getRegion();
    if (!player || !region) return;
    ++gFrameCount;

    int persp = ci.getOptions().getPlayerViewPerspective();

    // --- who changed the perspective? (F5 cycles 0 -> 1 -> 2 -> 0) ---
    if (persp != gLastPersp) {
        bool byUs = (persp == gOurLastSet && gOurLastSet != -1 && gLastPersp != -1 && gForcedFpp != (persp == 1 ? false : true));
        (void)byUs;
        if (gLastPersp != -1) {
            if (gForcedFpp && persp == 1) {
                // F5 pressed while we show dynamic first person: leave our mode (go to the front view like vanilla).
                gForcedFpp = false;
                gWantThird = false;
                setPersp(ci, 2);
                persp = 2;
            } else {
                gWantThird = (persp == 1);
                gForcedFpp = false;
            }
        }
        if (gCfg.logCamera) log("perspective option is now " + std::to_string(persp) + " (mod third person " + (gWantThird ? "ON" : "off") + ")");
        gLastPersp = persp;
        gS = State{};
    }
    if (!gWantThird) return;

    // --- gather inputs ---
    Inputs in;
    Vec3   ip = player->getInterpolatedPosition(a);
    in.eye    = {ip.x, ip.y, ip.z};
    Vec3 fp   = player->getFeetPos();
    in.feet   = {fp.x, fp.y, fp.z};
    Vec3 vv   = player->getViewVector(a);
    in.view   = norm({vv.x, vv.y, vv.z});
    Vec3 pd   = player->getPosDelta();
    in.vel    = {pd.x, pd.y, pd.z};
    in.yaw    = wrap180(std::atan2(-in.view.x, in.view.z) * kR2D);
    in.pitch  = -std::asin(std::max(-1.f, std::min(1.f, in.view.y))) * kR2D;
    in.sneaking = player->isSneaking();
    in.riding   = player->getVehicle() != nullptr;
    in.inWater  = player->isInWater();
    {
        auto const& item = player->getCarriedItem();
        std::string nm   = item ? item.getRawNameId() : std::string();
        in.aiming        = player->getItemUseDuration() > 0 || nm == "crossbow";
        in.spyglass      = in.aiming && nm == "spyglass";
    }
    in.region = region;
    in.level  = &player->getLevel();

    // --- run the addon's tick logic at 20 Hz ---
    auto now = std::chrono::steady_clock::now();
    if (!gHaveTime) { gLastTick = now; gLastFrame = now; gHaveTime = true; }
    float dt = std::chrono::duration<float>(now - gLastFrame).count();
    gLastFrame = now;
    dt = std::min(std::max(dt, 0.f), 0.25f);
    int ticks = 0;
    while (std::chrono::duration<float>(now - gLastTick).count() >= 0.05f && ticks < 3) {
        gLastTick += std::chrono::milliseconds(50);
        tick(in);
        ++ticks;
    }
    if (ticks == 3) gLastTick = now;
    if (!gS.init) { tick(in); }

    // --- dynamic first person: switch the real perspective option ---
    if (gS.wantFpp && !gForcedFpp && persp == 1) {
        gForcedFpp = true;
        setPersp(ci, 0);
        if (gCfg.logCamera) log("dynamic first person: ON");
        return;
    }
    if (!gS.wantFpp && gForcedFpp && persp == 0) {
        gForcedFpp = false;
        setPersp(ci, 1);
        if (gCfg.logCamera) log("dynamic first person: off");
        gS.haveCam = false;
    }
    if (persp != 1 || gS.wantFpp) return;

    // --- ease towards the target like the engine does with `ease <t> linear` restarted every tick ---
    float tp = gS.offset.x, _unused = 0; (void)tp; (void)_unused;
    if (!gS.haveCam) {
        gS.haveCam = true; gS.camOff = gS.offset; gS.camPitch = gS.rotPitch; gS.camYaw = gS.rotYaw;
    } else {
        float f     = std::min(0.05f / gS.ease, 1.f);
        float alpha = 1.f - std::pow(1.f - f, dt / 0.05f);
        gS.camOff   = gS.camOff + (gS.offset - gS.camOff) * alpha;
        gS.camPitch += (gS.rotPitch - gS.camPitch) * alpha;
        gS.camYaw   += wrap180(gS.rotYaw - gS.camYaw) * alpha;
    }
    V3 pos = in.eye + gS.camOff;
    applyCamera(camera, pos, gS.camPitch, gS.camYaw, in.view);

    if (gCfg.logCamera && gApplied < 5) {
        ++gApplied;
        V3 vp = toV3(camera.mPosition.get());
        log("camera applied: eye=(" + std::to_string(in.eye.x) + "," + std::to_string(in.eye.y) + "," + std::to_string(in.eye.z)
            + ") newPos=(" + std::to_string(pos.x) + "," + std::to_string(pos.y) + "," + std::to_string(pos.z)
            + ") vanillaCamPos=(" + std::to_string(vp.x) + "," + std::to_string(vp.y) + "," + std::to_string(vp.z)
            + ") rot=(" + std::to_string(gS.camPitch) + "," + std::to_string(gS.camYaw) + ")");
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
