#include "Stacking.hpp"
#include "HookHelper.hpp"

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/scene/SceneSelection.hpp>

#include <algorithm>
#include <vector>

namespace {
    using RenderWorkspaceWindows = void (*)(void*, Render::CRenderContext&, PHLMONITOR, PHLWORKSPACE, const Time::steady_tp&, Render::eSceneMode);
    using RenderWindow = void (*)(void*, Render::CRenderContext&, PHLWINDOW, PHLMONITOR, const Render::SWindowRenderPresentation&, const Time::steady_tp&, bool, Render::eRenderPassMode, bool, bool);
    using ShouldRender = bool (*)(void*, PHLWINDOW, PHLMONITOR, PHLWORKSPACE, Render::eSceneMode);
    using RenderFadeouts = void (*)(void*, Render::CRenderContext&, PHLMONITOR, Desktop::eFadeoutPlane, PHLWORKSPACE, Render::eSceneMode);
    using WindowAt               = PHLWINDOW (*)(const void*, const Vector2D&, uint16_t, PHLWINDOW);

    HANDLE         g_handle             = nullptr;
    CFunctionHook* g_drawHook           = nullptr;
    CFunctionHook* g_fullscreenDrawHook = nullptr;
    CFunctionHook* g_hitHook            = nullptr;
    RenderWindow   g_renderWindow       = nullptr;
    ShouldRender   g_shouldRender       = nullptr;
    RenderFadeouts g_renderFadeouts     = nullptr;

    void renderWin(void* renderer, Render::CRenderContext& ctx, const PHLWINDOW& w, const PHLMONITOR& monitor,
                   const Time::steady_tp& time, Render::eSceneMode mode, Render::eRenderPassMode pass) {
        g_renderWindow(renderer, ctx, w, monitor, w->presentation().renderPresentation(mode), time, true, pass, false, false);
    }

    std::vector<PHLWINDOW> drawn(void* renderer, const PHLMONITOR& monitor, const PHLWORKSPACE& workspace, Render::eSceneMode mode) {
        std::vector<PHLWINDOW> out;
        const bool             special = workspace->type() == Workspace::eWorkspaceType::SPECIAL;
        for (const auto& w : Desktop::windowState()->windows()) {
            if (w->isHidden() || !w->mapped() || !g_shouldRender(renderer, w, monitor, workspace, mode))
                continue;
            const bool ignoreSpecial = w->presentation().movingFromMonitor() && w->m_workspace && !w->m_workspace->visible();
            if (!ignoreSpecial && special != w->onSpecialWorkspace())
                continue;
            if (w->isFloating() && ((w->m_state & Desktop::View::WINDOW_STATE_PINNED) || (special && w->m_monitor != workspace->m_monitor)))
                continue;
            out.push_back(w);
        }
        return out;
    }

    // Draw in stacking order when any tiled window sits above a floating one; otherwise delegate to Hyprland.
    void hkRenderWorkspaceWindows(void* renderer, Render::CRenderContext& ctx, PHLMONITOR monitor, PHLWORKSPACE workspace, const Time::steady_tp& time, Render::eSceneMode mode) {
        const auto windows       = drawn(renderer, monitor, workspace, mode);
        const bool hasFullscreen = std::ranges::any_of(windows, [](const auto& w) {
            return Fullscreen::controller()->getFullscreenModes(w).internal == Fullscreen::FSMODE_FULLSCREEN;
        });
        const auto firstFloat = std::ranges::find_if(windows, [](const auto& w) { return w->isFloating(); });
        if (hasFullscreen || std::none_of(firstFloat, windows.end(), [](const auto& w) { return !w->isFloating(); })) {
            HookHelper::original<RenderWorkspaceWindows>(g_drawHook)(renderer, ctx, monitor, workspace, time, mode);
            return;
        }

        Event::bus()->m_events.render.stage.emit({RENDER_PRE_WINDOWS, monitor, ctx});
        const auto focused    = Desktop::focusState()->window();
        bool       fadedTiled = false;
        for (auto run = windows.begin(); run != windows.end();) {
            const bool tiled = !(*run)->isFloating();
            const auto end   = std::find_if(run, windows.end(), [tiled](const auto& w) { return w->isFloating() == tiled; });
            if (!tiled) {
                for (auto it = run; it != end; ++it)
                    renderWin(renderer, ctx, *it, monitor, time, mode, Render::RENDER_PASS_ALL);
            } else {
                const auto last = std::find(run, end, focused);
                for (auto it = run; it != end; ++it)
                    if (it != last)
                        renderWin(renderer, ctx, *it, monitor, time, mode, Render::RENDER_PASS_MAIN);
                if (last != end)
                    renderWin(renderer, ctx, *last, monitor, time, mode, Render::RENDER_PASS_MAIN);
                if (!fadedTiled)
                    g_renderFadeouts(renderer, ctx, monitor, Desktop::FADEOUT_PLANE_WINDOW_TILED, workspace, mode);
                fadedTiled = true;
                if (last != end)
                    renderWin(renderer, ctx, *last, monitor, time, mode, Render::RENDER_PASS_POPUP);
            }
            run = end;
        }
        g_renderFadeouts(renderer, ctx, monitor, Desktop::FADEOUT_PLANE_WINDOW_FLOATING, workspace, mode);
    }

    // Repaint a raised maximized window over floats below it, then repaint floats above it.
    void hkRenderWorkspaceWindowsFullscreen(void* renderer, Render::CRenderContext& ctx, PHLMONITOR monitor, PHLWORKSPACE workspace, const Time::steady_tp& time, Render::eSceneMode mode) {
        HookHelper::original<RenderWorkspaceWindows>(g_fullscreenDrawHook)(renderer, ctx, monitor, workspace, time, mode);
        if (!workspace || mode != Render::eSceneMode::MONITOR ||
            Fullscreen::controller()->getFullscreenModes(workspace).internal != Fullscreen::FSMODE_MAXIMIZED)
            return;

        const auto maximized = Fullscreen::controller()->getFullscreenWindow(workspace);
        if (!maximized || !g_shouldRender(renderer, maximized, monitor, workspace, mode))
            return;

        const auto& all   = Desktop::windowState()->windows();
        const auto  maxIt = std::find(all.begin(), all.end(), maximized);
        if (maxIt == all.end())
            return;

        const auto overMax = [&](const PHLWINDOW& w) {
            return w->m_workspace == workspace && w->isFloating() && w->mapped() && !w->isHidden() &&
                   !(w->m_state & Desktop::View::WINDOW_STATE_PINNED) &&
                   !Fullscreen::controller()->isFullscreen(w) && w->shouldRenderOverFullscreen() &&
                   g_shouldRender(renderer, w, monitor, workspace, mode);
        };
        if (std::none_of(all.begin(), maxIt, overMax))
            return;

        renderWin(renderer, ctx, maximized, monitor, time, mode, Render::RENDER_PASS_ALL);
        for (auto it = std::next(maxIt); it != all.end(); ++it)
            if (overMax(*it))
                renderWin(renderer, ctx, *it, monitor, time, mode, Render::RENDER_PASS_ALL);
    }

    // Hit-test top-to-bottom in stacking order to match hkRenderWorkspaceWindows.
    PHLWINDOW hkWindowAt(const void* tester, const Vector2D& pos, uint16_t properties, PHLWINDOW ignore) {
        const auto found = HookHelper::original<WindowAt>(g_hitHook)(tester, pos, properties, ignore);
        if (!found || !found->m_workspace || (found->m_state & Desktop::View::WINDOW_STATE_PINNED) ||
            Fullscreen::controller()->getFullscreenModes(found).internal == Fullscreen::FSMODE_FULLSCREEN)
            return found;

        bool hasTiled = false, hasFloating = false, hasMaximized = false;
        for (const auto& window : Desktop::windowState()->windows()) {
            if (window->m_workspace != found->m_workspace || !window->mapped() || window->isHidden())
                continue;
            const auto fsMode = Fullscreen::controller()->getFullscreenModes(window).internal;
            if (fsMode == Fullscreen::FSMODE_FULLSCREEN)
                return found;
            if (fsMode == Fullscreen::FSMODE_MAXIMIZED)
                hasMaximized = true;
            if (window->isFloating())
                hasFloating = true;
            else
                hasTiled = true;
        }
        if ((!hasTiled && !hasMaximized) || !hasFloating)
            return found;

        const auto& all = Desktop::windowState()->windows();
        for (auto it = all.rbegin(); it != all.rend(); ++it) {
            const auto& w = *it;
            if (!w->mapped() || w->isHidden() || w->m_workspace != found->m_workspace || w == ignore ||
                (w->m_state & Desktop::View::WINDOW_STATE_PINNED) || !w->acceptsInput() ||
                (w->m_ruleApplicator && w->m_ruleApplicator->noFocus().valueOrDefault()) ||
                ((properties & Desktop::View::FLOATING_ONLY) && !w->isFloating()) ||
                ((properties & Desktop::View::FOCUS_PRIORITY) && !w->priorityFocus()))
                continue;
            if (w->getWindowBoxUnified(properties).containsPoint(pos) || (!w->backend().isX11() && w->hasPopupAt(pos)))
                return w;
        }
        return found;
    }
}

void Stacking::init(HANDLE handle) {
    g_handle         = handle;
    g_renderWindow   = reinterpret_cast<RenderWindow>(HookHelper::find(handle, "renderWindow", "Render::IHyprRenderer::renderWindow("));
    g_shouldRender   = reinterpret_cast<ShouldRender>(HookHelper::find(handle, "shouldRenderWindowInScene", "Render::IHyprRenderer::shouldRenderWindowInScene("));
    g_renderFadeouts = reinterpret_cast<RenderFadeouts>(HookHelper::find(handle, "renderFadeouts", "Render::IHyprRenderer::renderFadeouts(", "Render::eSceneMode)"));
    // Hook draw and hit-test together so z-order and clicks never disagree.
    if (g_renderWindow && g_shouldRender && g_renderFadeouts &&
        HookHelper::installAll(handle, {
            {"renderWorkspaceWindows", "Render::IHyprRenderer::renderWorkspaceWindows(", (void*)hkRenderWorkspaceWindows, &g_drawHook, "Render::eSceneMode)"},
            {"renderWorkspaceWindowsFullscreen", "Render::IHyprRenderer::renderWorkspaceWindowsFullscreen(", (void*)hkRenderWorkspaceWindowsFullscreen, &g_fullscreenDrawHook, "Render::eSceneMode)"},
            {"windowAt", "Desktop::CViewHitTester::windowAt(", (void*)hkWindowAt, &g_hitHook},
        }))
        return;
    g_renderWindow   = nullptr;
    g_shouldRender   = nullptr;
    g_renderFadeouts = nullptr;
    g_handle         = nullptr;
    HyprlandAPI::addNotification(handle, "[hyprdecor] Hyprland's drawing could not be hooked; a clicked tiled window stays under floating ones",
                                 CHyprColor{1.0, 0.2, 0.2, 1.0}, 5000);
}

void Stacking::exit() {
    HookHelper::removeAll(g_handle, {&g_drawHook, &g_fullscreenDrawHook, &g_hitHook});
    g_renderWindow   = nullptr;
    g_shouldRender   = nullptr;
    g_renderFadeouts = nullptr;
    g_handle         = nullptr;
}
