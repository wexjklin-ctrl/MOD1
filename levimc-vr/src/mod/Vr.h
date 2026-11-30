#pragma once

#include <functional>
#include <string>

namespace vr::xr {

using LogFn = std::function<void(std::string const&)>;

// Hooks the game's Direct3D 12 presentation and starts an OpenXR session on the game's device and queue.
bool install(LogFn log);
void uninstall();

} // namespace vr::xr
