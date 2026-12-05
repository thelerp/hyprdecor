#pragma once

#define WLR_USE_UNSTABLE

#include <hyprland/src/plugins/PluginAPI.hpp>

// Unified z-order draw and hit-test hooks across tiled and floating windows (stock Hyprland).
namespace Stacking {
    void init(HANDLE handle);
    void exit();
}
