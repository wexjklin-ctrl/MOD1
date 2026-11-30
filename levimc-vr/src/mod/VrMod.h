#pragma once

#include "ll/api/mod/NativeMod.h"

namespace vr {

class VrMod {
public:
    static VrMod& getInstance();
    VrMod() : mSelf(*ll::mod::NativeMod::current()) {}
    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }
    bool load();
    bool enable();
    bool disable();

private:
    ll::mod::NativeMod& mSelf;
};

} // namespace vr
