#include "mod/VrMod.h"

#include "mod/Vr.h"

#include "ll/api/mod/RegisterHelper.h"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace vr {

namespace {

std::mutex                gFileMx;
std::filesystem::path     gLogA, gLogB; // <mod config dir>/vr.log and %APPDATA%/vr-mod/vr.log

void fileLog(std::string const& m) {
    std::lock_guard<std::mutex> lk(gFileMx);
    auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    char ts[32] = {};
    std::tm tmv{};
    localtime_s(&tmv, &now);
    std::strftime(ts, sizeof ts, "%H:%M:%S", &tmv);
    for (auto const& p : {gLogA, gLogB}) {
        if (p.empty()) continue;
        std::ofstream f(p, std::ios::app);
        if (f) f << ts << " " << m << "\n";
    }
}

void say(std::string const& m) {
    fileLog(m);
    try { VrMod::getInstance().getSelf().getLogger().info(m); } catch (...) {}
}

} // namespace

VrMod& VrMod::getInstance() {
    static VrMod instance;
    return instance;
}

bool VrMod::load() {
    std::error_code ec;
    try {
        auto dir = getSelf().getConfigDir();
        std::filesystem::create_directories(dir, ec);
        gLogA = dir / "vr.log";
        std::ofstream(gLogA, std::ios::trunc) << "VR mod log (config dir)\n";
    } catch (...) {}
    if (char const* ad = std::getenv("APPDATA")) {
        auto dir = std::filesystem::path(ad) / "vr-mod";
        std::filesystem::create_directories(dir, ec);
        gLogB = dir / "vr.log";
        std::ofstream(gLogB, std::ios::trunc) << "VR mod log (APPDATA)\n";
    }
    say("VR mod loaded (spike v0.1.1). Log files: " + gLogA.string() + " and " + gLogB.string());
    return true;
}

bool VrMod::enable() {
    say("VR mod enable() called.");
    bool ok = false;
    try { ok = xr::install([](std::string const& m) { say(m); }); } catch (...) { say("[VR] exception while installing hooks"); }
    say(std::string("[VR] install() returned ") + (ok ? "true" : "false"));
    return true;
}

bool VrMod::disable() {
    xr::uninstall();
    return true;
}

} // namespace vr

LL_REGISTER_MOD(vr::VrMod, vr::VrMod::getInstance());
