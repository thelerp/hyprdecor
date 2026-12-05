#include "WorkspaceMode.hpp"

#include "StateFile.hpp"
#include "WindowMath.hpp"
#ifndef LERP_NATIVE
#include "Zoom.hpp"
#endif

#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/layout/target/WindowTarget.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>

#include <lua.hpp>

#include <fstream>
#include <iomanip>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
    std::unordered_map<std::string, bool> g_modes;
    std::vector<std::pair<PHLWINDOWREF, PHLWORKSPACEREF>> g_pendingMoves;
    SP<CEventLoopTimer> g_moveTimer;

    bool normalWorkspace(PHLWORKSPACE workspace) {
        return workspace && workspace->type() == Workspace::eWorkspaceType::NORMAL;
    }

    std::string key(PHLWORKSPACE workspace) {
        return normalWorkspace(workspace) ? workspace->addressableName() : std::string{};
    }

    void load() {
        std::ifstream input(StateFile::path("workspace-modes"));
        for (std::string line; std::getline(input, line);)
            if (const auto mode = WindowMath::parseWorkspaceMode(line))
                g_modes[mode->workspace] = mode->floating;
    }

    void save() {
        StateFile::saveAtomic(StateFile::path("workspace-modes"), [](std::ostream& output) {
            for (const auto& [workspace, floating] : g_modes)
                output << floating << ' ' << std::quoted(workspace) << '\n';
        });
    }

    bool eligible(PHLWINDOW window, PHLWORKSPACE workspace) {
        if (!window || !window->mapped() || window->isHidden() || window->m_workspace != workspace ||
            (window->m_state & Desktop::View::WINDOW_STATE_PINNED))
            return false;
        if (Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_FULLSCREEN)
            return false;
        return !window->backend().traits().overrideRedirect && !window->backend().parent() && !window->suggestsFloat();
    }

    void setFloating(PHLWINDOW window, bool floating) {
        if (!eligible(window, window ? window->m_workspace : nullptr))
            return;
#ifndef LERP_NATIVE
        if (Zoom::isSoft(window))
            return;
#endif
        // Keep explicit per-window maximize intact until unset.
        if (Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_MAXIMIZED)
            return;
        if (window->isFloating() == floating)
            return;
        (void)Config::Actions::floatWindow(floating ? Config::Actions::TOGGLE_ACTION_ENABLE : Config::Actions::TOGGLE_ACTION_DISABLE, window);
    }

    void applyWorkspace(PHLWORKSPACE workspace, bool floating) {
        if (!normalWorkspace(workspace))
            return;
        // Snapshot the list because toggling float mutates compositor window order.
        const auto windows = Desktop::windowState()->windows();
        for (const auto& window : windows) {
            if (!eligible(window, workspace))
                continue;
#ifndef LERP_NATIVE
            Zoom::prepareForWorkspaceToggle(window);
#endif
            if (Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_MAXIMIZED)
                Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
            setFloating(window, floating);
        }
    }

    void applyWindow(PHLWINDOW window, PHLWORKSPACE workspace) {
        if (!normalWorkspace(workspace) || !eligible(window, workspace))
            return;
        const auto it = g_modes.find(key(workspace));
        if (it != g_modes.end())
            setFloating(window, it->second);
    }

    bool anyFloating(PHLWORKSPACE workspace) {
        for (const auto& window : Desktop::windowState()->windows()) {
            if (!eligible(window, workspace))
                continue;
            if (window->isFloating())
                return true;
            if (Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_MAXIMIZED &&
                window->windowTarget()->floating())
                return true;
        }
        return false;
    }
}

namespace WorkspaceMode {
    void init(HANDLE handle) {
        load();
        g_moveTimer = makeShared<CEventLoopTimer>(std::nullopt, [](SP<CEventLoopTimer>, void*) {
            for (const auto& [windowRef, workspaceRef] : std::exchange(g_pendingMoves, {})) {
                const auto window    = windowRef.lock();
                const auto workspace = workspaceRef.lock();
                if (window && window->m_workspace == workspace)
                    applyWindow(window, workspace);
            }
        }, nullptr);
        g_pEventLoopManager->addTimer(g_moveTimer);
        if (!HyprlandAPI::addLuaFunction(handle, "hyprdecor", "toggle_workspace_mode", [](lua_State*) {
                toggle();
                return 0;
            }))
            throw std::runtime_error("[hyprdecor] could not register toggle_workspace_mode");
    }

    void exit() {
        if (g_moveTimer)
            g_pEventLoopManager->removeTimer(g_moveTimer);
        g_moveTimer.reset();
        g_pendingMoves.clear();
    }

    std::optional<bool> mode(PHLWORKSPACE workspace) {
        const auto name = key(workspace);
        if (name.empty())
            return std::nullopt;
        const auto it = g_modes.find(name);
        return it == g_modes.end() ? std::nullopt : std::make_optional(it->second);
    }

    void toggle() {
        const auto monitor   = Desktop::focusState()->monitor();
        const auto workspace = monitor ? monitor->m_activeWorkspace : nullptr;
        if (!normalWorkspace(workspace))
            return;

        const bool target       = !anyFloating(workspace);
        g_modes[key(workspace)] = target;
        save();
        applyWorkspace(workspace, target);
    }

    void applyAll() {
        for (const auto& window : Desktop::windowState()->windows())
            if (window && window->m_workspace)
                applyWindow(window, window->m_workspace);
    }

    void onOpen(PHLWINDOW window) {
        if (window)
            applyWindow(window, window->m_workspace);
    }

    void onMove(PHLWINDOW window, PHLWORKSPACE workspace) {
        if (!window || !workspace || !g_moveTimer)
            return;
        g_pendingMoves.emplace_back(window, workspace);
        g_moveTimer->updateTimeout(std::chrono::milliseconds(0));
    }

    void onFullscreen(PHLWINDOW window) {
        if (!window || !window->m_workspace || !g_moveTimer ||
            Fullscreen::controller()->getFullscreenModes(window).internal != Fullscreen::FSMODE_NONE)
            return;
        // Defer so transient unmaximize during a workspace transfer settles first.
        g_pendingMoves.emplace_back(window, window->m_workspace);
        g_moveTimer->updateTimeout(std::chrono::milliseconds(0));
    }
}
