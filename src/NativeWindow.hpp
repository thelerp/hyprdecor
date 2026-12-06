#pragma once

#include <hyprland/src/plugins/PluginAPI.hpp>

// Delegates maximize and minimize to hyprlerp's native actions.
namespace NativeWindow {
    void init(HANDLE handle);
    void toggleMaximize(PHLWINDOW window);
    void minimize(PHLWINDOW window);
}
