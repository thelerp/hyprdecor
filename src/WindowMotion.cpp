#include "WindowMotion.hpp"
#include "DockTargets.hpp"
#include "Genie.hpp"
#include "HookHelper.hpp"
#ifdef LERP_NATIVE
#include "WindowMath.hpp"
#endif

#include <hyprland/src/animation/AnimationManager.hpp>
#include <hyprland/src/config/shared/animation/AnimationTree.hpp>
#ifndef LERP_NATIVE
#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#endif
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/debug/log/Logger.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/Renderer.hpp>

#include <iostream>
#include <unordered_map>

namespace {
#ifndef LERP_NATIVE
    using Move = Config::Actions::ActionResult (*)(PHLWORKSPACE, bool, std::optional<PHLWINDOW>);
    CFunctionHook* g_move = nullptr;
#endif
    using Draw = void (*)(void*, Render::CRenderContext&, PHLWINDOW, PHLMONITOR, const Render::SWindowRenderPresentation&,
        const Time::steady_tp&, bool, Render::eRenderPassMode, bool, bool);
    CFunctionHook* g_draw = nullptr;
    HANDLE g_handle;
    std::vector<CHyprSignalListener> g_listeners;
    std::unordered_map<PHLWINDOWREF, UP<CGenie>> g_effects;
    std::vector<UP<CGenie>> g_closing;
    struct SOpening {
        PHLWINDOWREF window;
        PHLMONITORREF monitor;
        PHLWORKSPACEREF workspace;
        CBox target;
    };
    std::unordered_map<PHLWINDOWREF, SOpening> g_opening;

    void resetWorkspaceFade(PHLWINDOW window) {
        window->presentation().alpha(Desktop::View::WINDOW_ALPHA_MOVE_TO_WORKSPACE)->setValueAndWarp(1.F);
        window->presentation().alpha(Desktop::View::WINDOW_ALPHA_MOVE_FROM_WORKSPACE)->setValueAndWarp(1.F);
        window->presentation().resetMonitorMovedFrom();
    }

#ifdef LERP_NATIVE
    // hyprlerp offers a pre-hide snapshot during window.minimize; Genie takes over the visual.
    CBox localTarget(PHLWINDOW window) {
        const auto MONITOR = window->m_monitor.lock();
        const auto T = window->minimizeTargetBox();
        if (!MONITOR) return {};
        const auto L = WindowMath::toMonitorLocal({T.x, T.y, T.w, T.h}, {MONITOR->m_position.x, MONITOR->m_position.y});
        return {L.x, L.y, L.w, L.h};
    }

    void nativeMinimize(PHLWINDOW window, bool minimizing) {
        if (!window) return;
        const char* kind = minimizing ? "minimize" : "restore";
        if (!Style::motionEnabled()) {
            LOG(Log::DEBUG, "[hyprdecor] genie fallback ({}): window motion is off", kind);
            return;
        }
        if (minimizing) g_opening.erase(window);
        if (const auto EXISTING = g_effects.find(window); EXISTING != g_effects.end()) {
            window->takeOverMinimizeVisual();
            EXISTING->second->toward(minimizing);
            return;
        }
        SP<Render::IFramebuffer> snapshot;
        if (minimizing) {
            snapshot = window->minimizeSnapshot();
            if (!snapshot) {
                LOG(Log::DEBUG, "[hyprdecor] genie fallback (minimize): the core offered no snapshot");
                return;
            }
        } else {
            window->finishAnimation();
            resetWorkspaceFade(window);
        }
        if (auto effect = CGenie::capture(window, localTarget(window), minimizing ? 0.F : 1.F, snapshot)) {
            window->takeOverMinimizeVisual();
            effect->toward(minimizing);
            g_effects.insert_or_assign(window, std::move(effect));
            LOG(Log::DEBUG, "[hyprdecor] genie played ({})", kind);
        } else
            LOG(Log::DEBUG, "[hyprdecor] genie fallback ({}): capture failed", kind);
    }
#else
    bool minimized(PHLWORKSPACE workspace) {
        return workspace && workspace->addressableName() == "special:minimized";
    }

    Config::Actions::ActionResult move(PHLWORKSPACE workspace, bool silent, std::optional<PHLWINDOW> selected) {
        const auto W = selected.value_or(Desktop::focusState()->window());
        const bool MIN = validMapped(W) && minimized(workspace) && !minimized(W->m_workspace);
        const bool RESTORE = validMapped(W) && !minimized(workspace) && minimized(W->m_workspace);
        if (MIN || RESTORE) g_opening.erase(W);
        const bool MOTION = (MIN || RESTORE) && Style::motionEnabled();
        UP<CGenie> captured;
        if (MOTION && MIN && !g_effects.contains(W))
            if (const auto TARGET = DockTargets::find(W)) captured = CGenie::capture(W, *TARGET, 0.F);

        // Run the real move once so focus, mode, workspace, and box stay authoritative.
        auto result = HookHelper::original<Move>(g_move)(workspace, silent, selected);
        if (!result || !MOTION || !validMapped(W) || W->m_workspace != workspace) return result;

        auto existing = g_effects.find(W);
        if (existing != g_effects.end() && (!RESTORE || existing->second->sameDestination(W))) {
            existing->second->toward(MIN);
        } else {
            if (existing != g_effects.end()) g_effects.erase(existing);
            if (RESTORE)
                if (const auto TARGET = DockTargets::find(W)) {
                    // Capture the finished layout box instead of mid-travel from the hidden workspace.
                    W->finishAnimation();
                    resetWorkspaceFade(W);
                    captured = CGenie::capture(W, *TARGET, 1.F);
                }
            if (captured) {
                captured->toward(MIN);
                g_effects.emplace(W, std::move(captured));
            }
        }
        if (g_effects.contains(W)) resetWorkspaceFade(W);
        return result;
    }
#endif

    void finishShadow(PHLWINDOW window) {
        const auto CONFIG = Config::animationTree()->getAnimationPropertyConfig("fadeShadow");
        // Warp the shadow fade to final appearance; iterate a copy since warp() unlinks entries.
        const auto ACTIVE = Animation::mgr()->m_vActiveAnimatedVariables;
        for (const auto& weak : ACTIVE) {
            const auto VAR = weak.get();
            if (!VAR || VAR->m_Type != AVARTYPE_FLOAT || VAR->getConfig().lock() != CONFIG) continue;
            if (sc<CAnimatedVariable<float>*>(VAR)->m_Context.pWindow == window) VAR->warp();
        }
    }

    void launch(PHLWINDOW window, const CBox& target) {
        // Capture on first render with initial fade neutralized; restore on failure.
        window->finishAnimation();
        const auto& FADE = window->presentation().alpha(Desktop::View::WINDOW_ALPHA_FADE);
        const float FROM = FADE->value(), GOAL = FADE->goal();
        const float DIM = window->presentation().dimPercent();
        // Skip startup dim on the focused window so the snapshot is not stuck dark.
        if (window == Desktop::focusState()->window()) window->presentation().warpDimPercent(0.F);
        FADE->setValueAndWarp(1.F);
        finishShadow(window);
        if (auto effect = CGenie::capture(window, target, 1.F)) {
            effect->toward(false);
            g_effects.insert_or_assign(window, std::move(effect));
        } else {
            FADE->setValueAndWarp(FROM);
            *FADE = GOAL;
            window->presentation().warpDimPercent(DIM);
            window->presentation().refreshValues();
        }
    }

    void closed(PHLWINDOW window) {
        if (!window) return;
        g_opening.erase(window);
        const auto TARGET = DockTargets::find(window, true);
        UP<CGenie> effect;
        if (const auto IT = g_effects.find(window); IT != g_effects.end()) {
            if (TARGET) effect = std::move(IT->second);
            g_effects.erase(IT);
        } else if (TARGET) {
            effect = CGenie::capture(window, *TARGET, 0.F);
        }
        if (effect && Style::motionEnabled() && effect->valid()) {
            // Zero native fadeout alpha so only the detached Genie draws during unmap.
            window->presentation().alpha(Desktop::View::WINDOW_ALPHA_FADE)->setValueAndWarp(0.F);
            effect->close();
            g_closing.push_back(std::move(effect));
        }
        DockTargets::forget(window);
    }

    bool normal(const Render::CRenderContext& ctx) {
        return !ctx.m_renderingSnapshot && !ctx.m_renderingCapture && ctx.m_mode == Render::RENDER_MODE_NORMAL;
    }

    void draw(void* renderer, Render::CRenderContext& ctx, PHLWINDOW window, PHLMONITOR monitor,
        const Render::SWindowRenderPresentation& presentation, const Time::steady_tp& time, bool decorate,
        Render::eRenderPassMode mode, bool ignorePosition, bool standalone) {
        if (normal(ctx) && WindowMotion::suppressed(window)) return;
        HookHelper::original<Draw>(g_draw)(renderer, ctx, window, monitor, presentation, time, decorate, mode, ignorePosition, standalone);
    }

    void beforeFrame(PHLMONITOR monitor) {
        const bool ENABLED = Style::motionEnabled();
        std::erase_if(g_opening, [&](const auto& entry) {
            if (entry.first.expired()) return true;
            const auto& OPEN = entry.second;
            const auto W = OPEN.window.lock();
            if (!ENABLED || !validMapped(W) || !W->m_workspace || W->m_monitor != OPEN.monitor || W->m_workspace != OPEN.workspace || !W->m_workspace->visible()) return true;
            if (OPEN.monitor.lock() != monitor) return false;
            launch(W, OPEN.target);
            return true;
        });
        std::erase_if(g_effects, [ENABLED](const auto& entry) {
            return entry.first.expired() || !ENABLED || !entry.second->valid() || entry.second->finished();
        });
        std::erase_if(g_closing, [ENABLED](const auto& effect) {
            return !ENABLED || !effect->valid() || effect->finished();
        });
        for (const auto& [_, effect] : g_effects)
            if (effect->monitor() == monitor) monitor->m_solitaryClient.reset();
        for (const auto& effect : g_closing)
            if (effect->monitor() == monitor) monitor->m_solitaryClient.reset();
    }

    void paint(const Event::SRenderStageEvent& event) {
        if (event.stage != RENDER_POST_WINDOWS || !event.context || !normal(event.context->get())) return;
        for (const auto& [_, effect] : g_effects)
            if (effect->monitor() == event.monitor) effect->paint(event.context->get());
        for (const auto& effect : g_closing)
            if (effect->monitor() == event.monitor) effect->paint(event.context->get());
    }
}

void WindowMotion::init(HANDLE handle) {
    g_handle = handle;
    const bool ok =
#ifdef LERP_NATIVE
        (g_draw = HookHelper::install(handle, "renderWindow", "Render::IHyprRenderer::renderWindow(", (void*)draw)) != nullptr;
#else
        HookHelper::installAll(handle, {
            {"moveToWorkspace", "Config::Actions::moveToWorkspace(Hyprutils::Memory::CSharedPointer<", (void*)move, &g_move},
            {"renderWindow", "Render::IHyprRenderer::renderWindow(", (void*)draw, &g_draw},
        });
#endif
    if (!ok) {
        std::cerr << "[hyprdecor] Genie hooks unavailable; using ordinary window actions\n";
        return;
    }
    DockTargets::init(handle);
    auto& events = Event::bus()->m_events;
    g_listeners.emplace_back(events.render.preChecks.listen(beforeFrame));
    g_listeners.emplace_back(events.render.stage.listen(paint));
    g_listeners.emplace_back(events.window.openLate.listen([](PHLWINDOW w) {
        // Pure fades lack a geometry animation, so fire map-end callbacks manually.
        if (!w->positionAnimation()->isBeingAnimated()) w->positionAnimation()->onAnimationEnd();
        if (!w->sizeAnimation()->isBeingAnimated()) w->sizeAnimation()->onAnimationEnd();
        // Snapshot dock target at map time before this window gets its own icon.
        if (Style::motionEnabled())
            if (const auto TARGET = DockTargets::find(w)) g_opening.insert_or_assign(w, SOpening{w, w->m_monitor, w->m_workspace, *TARGET});
    }));
    g_listeners.emplace_back(events.window.close.listen(closed));
#ifdef LERP_NATIVE
    g_listeners.emplace_back(events.window.minimize.listen(nativeMinimize));
#endif
    g_listeners.emplace_back(events.monitor.removed.listen([](PHLMONITOR m) {
        DockTargets::forget(m);
        std::erase_if(g_opening, [&](const auto& entry) { return entry.first.expired() || entry.second.monitor.lock() == m; });
        std::erase_if(g_effects, [&](const auto& entry) { return entry.first.expired() || entry.second->monitor() == m; });
        std::erase_if(g_closing, [&](const auto& effect) { return effect->monitor() == m; });
        CGenie::releaseMonitor(m);
    }));
    g_listeners.emplace_back(events.config.reloaded.listen([] { g_opening.clear(); g_effects.clear(); g_closing.clear(); }));
}

bool WindowMotion::suppressed(PHLWINDOW window) {
    return window && g_effects.contains(window) && Style::motionEnabled();
}

void WindowMotion::exit() {
    g_listeners.clear();
    g_opening.clear();
    g_effects.clear();
    g_closing.clear();
    DockTargets::clear();
    CGenie::clearPass();
#ifdef LERP_NATIVE
    HookHelper::remove(g_handle, g_draw);
#else
    HookHelper::removeAll(g_handle, {&g_move, &g_draw});
#endif
}
