#include "Zoom.hpp"
#include "ClientState.hpp"
#include "StateFile.hpp"
#include "WindowLookup.hpp"

#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>

#include <cstdint>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
    struct SRestore {
        CBox box;
        bool floating = true;
    };
    struct SPending {
        PHLWINDOWREF window;
        PHLWORKSPACE workspace;
        SRestore restore;
        bool inherited = false;
    };

    std::unordered_map<PHLWINDOWREF, SRestore> g_soft;
    std::unordered_map<PHLWINDOWREF, std::optional<SRestore>> g_native;
    std::vector<SPending> g_pending;
    std::vector<PHLWINDOWREF> g_reflow;
    SP<CEventLoopTimer> g_deferred;

    void pruneExpired() {
        std::erase_if(g_soft, [](const auto& kv) { return kv.first.expired(); });
        std::erase_if(g_native, [](const auto& kv) { return kv.first.expired(); });
    }

    void setSoftTag(PHLWINDOW window, bool on);

    std::string instance() {
        const char* value = getenv("HYPRLAND_INSTANCE_SIGNATURE");
        return value ? value : "";
    }

    void saveSoft() {
        pruneExpired();
        StateFile::saveAtomic(StateFile::path("soft-max-windows"), [](std::ostream& out) {
            out << "instance " << std::quoted(instance()) << '\n';
            for (const auto& window : Desktop::windowState()->windows()) {
                const auto it = g_soft.find(window);
                if (it == g_soft.end()) continue;
                const auto& r = it->second;
                out << std::hex << reinterpret_cast<std::uintptr_t>(window.get()) << std::dec << ' '
                    << std::quoted(window->metadata().initialAppID()) << ' ' << r.floating << ' '
                    << r.box.x << ' ' << r.box.y << ' ' << r.box.w << ' ' << r.box.h << '\n';
            }
        });
    }

    void loadSoft() {
        std::ifstream in(StateFile::path("soft-max-windows"));
        std::string firstLine;
        if (!std::getline(in, firstLine) || !firstLine.starts_with("instance ")) return;
        std::istringstream header(firstLine.substr(9));
        std::string saved;
        if (!(header >> std::quoted(saved)) || saved.empty() || saved != instance()) return;
        std::uintptr_t address;
        std::string app;
        SRestore r;
        while (in >> std::hex >> address >> std::dec >> std::quoted(app) >> r.floating >> r.box.x >> r.box.y >> r.box.w >> r.box.h) {
            for (const auto& window : Desktop::windowState()->windows()) {
                if (reinterpret_cast<std::uintptr_t>(window.get()) != address || window->metadata().initialAppID() != app)
                    continue;
                g_soft[window] = r;
                setSoftTag(window, true);
                break;
            }
        }
    }

    void setSoftTag(PHLWINDOW window, bool on) {
        (void)Config::Actions::tag(on ? "+lerp-soft-max" : "-lerp-soft-max", window);
        ClientState::syncMaximized(window);
    }

    void fillWorkArea(PHLWINDOW window) {
        if (!window || !window->mapped() || !window->m_workspace || !window->m_workspace->space() || !window->layoutTarget())
            return;
        const auto space = window->m_workspace->space();
        space->recheckWorkArea();
        auto area = space->workArea(true);
        const auto reserved = window->getFullWindowReservedArea();
        area.x += reserved.topLeft.x;
        area.y += reserved.topLeft.y;
        area.w -= reserved.topLeft.x + reserved.bottomRight.x;
        area.h -= reserved.topLeft.y + reserved.bottomRight.y;
        g_layoutManager->setTargetGeom(area, window->layoutTarget());
    }

    void makeSoft(PHLWINDOW window, SRestore restore) {
        if (!window || !window->mapped() || !window->m_workspace ||
            Fullscreen::controller()->getFullscreenModes(window).internal != Fullscreen::FSMODE_NONE)
            return;
        g_soft[window] = restore;
        setSoftTag(window, true);
        if (!window->isFloating())
            (void)Config::Actions::floatWindow(Config::Actions::TOGGLE_ACTION_ENABLE, window);
        fillWorkArea(window);
        saveSoft();
    }

    void keepWindowsBehindMax(PHLWINDOW maximized) {
        // Keep backdrop windows visible instead of fading to 0 during fullscreen transitions.
        for (const auto& window : Desktop::windowState()->windows()) {
            if (!window || window == maximized || window->m_workspace != maximized->m_workspace ||
                !window->mapped() || window->isHidden() ||
                (window->m_state & Desktop::View::WINDOW_STATE_PINNED))
                continue;
            auto& alpha = window->presentation().alpha(Desktop::View::WINDOW_ALPHA_FULLSCREEN);
            *alpha = 1.F;
            alpha->warp();
        }
    }

    void flushDeferred() {
        for (const auto& pending : std::exchange(g_pending, {})) {
            if (!pending.inherited)
                continue;
            if (const auto window = pending.window.lock(); window && window->m_workspace == pending.workspace) {
                g_soft[window] = pending.restore;
                Zoom::restore(window);
            }
        }
        for (const auto& weak : std::exchange(g_reflow, {}))
            if (const auto window = weak.lock(); Zoom::isSoft(window))
                fillWorkArea(window);
    }
}

void Zoom::init(HANDLE handle) {
    g_deferred = makeShared<CEventLoopTimer>(std::nullopt, [](SP<CEventLoopTimer>, void*) { flushDeferred(); }, nullptr);
    g_pEventLoopManager->addTimer(g_deferred);
    loadSoft();
    if (!HyprlandAPI::addLuaFunction(handle, "hyprdecor", "toggle_maximize", [](lua_State* L) {
            toggle(windowFromArg(L));
            return 0;
        }))
        throw std::runtime_error("[hyprdecor] could not register toggle_maximize");
    for (const auto& window : Desktop::windowState()->windows())
        if (window && Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_MAXIMIZED)
            g_native.emplace(window, std::nullopt);
}

void Zoom::exit() {
    if (g_deferred)
        g_pEventLoopManager->removeTimer(g_deferred);
    g_deferred.reset();
    g_pending.clear();
    g_reflow.clear();
    g_soft.clear();
    g_native.clear();
}

void Zoom::onFullscreen(PHLWINDOW window) {
    if (!window || !window->m_workspace)
        return;
    const auto mode = Fullscreen::controller()->getFullscreenModes(window).internal;
    if (mode == Fullscreen::FSMODE_MAXIMIZED) {
        if (const auto it = g_soft.find(window); it != g_soft.end()) {
            g_native[window] = it->second;
            g_soft.erase(it);
            setSoftTag(window, false);
            saveSoft();
        } else
            g_native.try_emplace(window, std::nullopt);

        bool replaced = false;
        std::erase_if(g_pending, [&](const SPending& pending) {
            const auto former = pending.window.lock();
            if (!former || former == window || pending.workspace != window->m_workspace)
                return false;
            makeSoft(former, pending.restore);
            replaced = true;
            return true;
        });
        if (replaced)
            Desktop::windowState()->raise(window);
        keepWindowsBehindMax(window);
        return;
    }

    const auto it = g_native.find(window);
    if (it == g_native.end())
        return;
    const auto inherited = it->second;
    g_native.erase(it);
    if (mode != Fullscreen::FSMODE_NONE || !window->layoutTarget())
        return;

    const auto restore = inherited.value_or(SRestore{window->layoutTarget()->position(), window->isFloating()});
    g_pending.push_back({window, window->m_workspace, restore, inherited.has_value()});
    g_deferred->updateTimeout(std::chrono::milliseconds(0));
}

void Zoom::onClose(PHLWINDOW window) {
    if (!window)
        return;
    g_soft.erase(window);
    g_native.erase(window);
    pruneExpired();
    std::erase_if(g_pending, [&](const SPending& p) { return p.window.expired() || p.window.lock() == window; });
    saveSoft();
}

void Zoom::onMove(PHLWINDOW window) {
    if (!isSoft(window))
        return;
    g_reflow.emplace_back(window);
    g_deferred->updateTimeout(std::chrono::milliseconds(0));
}

bool Zoom::isSoft(PHLWINDOW window) {
    return window && g_soft.contains(window);
}

bool Zoom::originallyFloating(PHLWINDOW window) {
    const auto it = window ? g_soft.find(window) : g_soft.end();
    return it == g_soft.end() ? (window && window->isFloating()) : it->second.floating;
}

bool Zoom::restore(PHLWINDOW window, bool keepFloating) {
    const auto it = window ? g_soft.find(window) : g_soft.end();
    if (it == g_soft.end()) return false;
    const auto restore = it->second;
    g_soft.erase(it);
    setSoftTag(window, false);
    saveSoft();
    if (!window->mapped() || !window->layoutTarget()) return true;
    g_layoutManager->setTargetGeom(restore.box, window->layoutTarget());
    if (!keepFloating && !restore.floating)
        (void)Config::Actions::floatWindow(Config::Actions::TOGGLE_ACTION_DISABLE, window);
    return true;
}

void Zoom::prepareForWorkspaceToggle(PHLWINDOW window) {
    if (!window) return;
    if (!restore(window))
        if (auto it = g_native.find(window); it != g_native.end())
            it->second.reset();
}

void Zoom::toggle(PHLWINDOW window) {
    if (!window) return;
    if (restore(window)) return;
    (void)Config::Actions::fullscreenWindow(Fullscreen::FSMODE_MAXIMIZED, true, window);
}

void Zoom::reflowAll() {
    pruneExpired();
    for (const auto& window : Desktop::windowState()->windows())
        if (isSoft(window)) fillWorkArea(window);
}
