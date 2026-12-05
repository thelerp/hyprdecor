#ifdef LERP_NATIVE
#include "NativeWindow.hpp"
#else
#include "Placement.hpp"
#include "Stacking.hpp"
#endif
#include "Style.hpp"
#include "TitleBar.hpp"
#include "WindowMotion.hpp"
#include "WorkspaceMode.hpp"
#ifndef LERP_NATIVE
#include "ClientState.hpp"
#include "ResizeSync.hpp"
#include "Zoom.hpp"
#endif

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/output/Monitor.hpp>

#include <ranges>
#include <lua.hpp>

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

static void onOpen(PHLWINDOW window) {
    if (CTitleBar::of(window) || !CTitleBar::wanted(window) || CTitleBar::hiddenFor(window) || !Style::bars())
        return;
    auto       bar = makeShared<CTitleBar>(window);
    const auto BAR = bar.get();
    HyprlandAPI::addWindowDecoration(PHANDLE, window, std::move(bar));
    std::erase_if(g_state->decorated, [](const auto& w) { return w.expired(); });
    g_state->decorated.emplace_back(window);
    BAR->keepOnScreen();
    BAR->animate();
}

static void decorateOpen() {
    for (const auto& w : Desktop::windowState()->windows())
        if (w->mapped() && !w->isHidden())
            onOpen(w);
}

static void removeAllBars() {
    for (const auto& ref : g_state->decorated)
        if (const auto W = ref.lock())
            if (const auto BAR = CTitleBar::of(W))
                W->presentation().removeDecoration(BAR);
    g_state->decorated.clear();
}

// Removing the decoration returns reserved space; zero extents alone leaves a strip.
static void applyBars() {
    if (!Style::bars()) {
        removeAllBars();
        return;
    }
    decorateOpen();
}

static void applyHidden() {
    for (const auto& ref : g_state->decorated) {
        const auto W = ref.lock();
        if (W && (CTitleBar::hiddenFor(W) || !CTitleBar::wanted(W)))
            if (const auto BAR = CTitleBar::of(W))
                W->presentation().removeDecoration(BAR);
    }
    std::erase_if(g_state->decorated, [](const auto& ref) {
        const auto W = ref.lock();
        return !W || !CTitleBar::of(W);
    });
    if (Style::bars())
        decorateOpen();
}

static void setAppList(lua_State* L, std::vector<std::string>& out) {
    const std::string ids = luaL_optstring(L, 1, "");
    out.clear();
    for (const auto ID : std::views::split(ids, ','))
        if (!std::ranges::empty(ID))
            out.emplace_back(std::string_view{ID});
    applyHidden();
}

static void forEachBar(const std::function<void(CTitleBar*)>& fn) {
    for (const auto& ref : g_state->decorated)
        if (const auto W = ref.lock(); W && W->mapped())
            if (const auto BAR = CTitleBar::of(W))
                fn(BAR);
}

static void paintOverFullscreen(const Event::SRenderStageEvent& event) {
    if (event.stage != RENDER_LAST_MOMENT || !event.monitor || !event.context)
        return;
    for (const auto& ref : g_state->decorated) {
        const auto W = ref.lock();
        const auto BAR = W ? CTitleBar::of(W) : nullptr;
        if (BAR && !WindowMotion::suppressed(W) && BAR->overFullscreen(event.monitor))
            BAR->paint(event.context->get(), event.monitor, 1.F, W->presentation().renderPresentation());
    }
}

static void animate(PHLWINDOW window) {
    if (const auto BAR = window ? CTitleBar::of(window) : nullptr)
        BAR->animate();
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    if (std::string{__hyprland_api_get_hash()} != __hyprland_api_get_client_hash()) {
        HyprlandAPI::addNotification(PHANDLE, "[hyprdecor] Built for another Hyprland; rebuild it with build-hyprdecor", CHyprColor{1.0, 0.2, 0.2, 1.0},
                                     5000);
        throw std::runtime_error("[hyprdecor] version mismatch");
    }

    g_state = makeUnique<SState>();
#ifdef LERP_NATIVE
    // hyprlerp places, maximizes, stacks and minimizes natively.
    NativeWindow::init(PHANDLE);
    WorkspaceMode::init(PHANDLE);
    Style::init(PHANDLE);
    Pointer::init();
#else
    Placement::load();
    WorkspaceMode::init(PHANDLE);
    Zoom::init(PHANDLE);
    Style::init(PHANDLE);
    ClientState::init(PHANDLE);
    Pointer::init();
    // Keep draw and hit-test z-order aligned across tiled and floating windows.
    Stacking::init(PHANDLE);
#endif
    WindowMotion::init(PHANDLE);
#ifndef LERP_NATIVE
    // hyprlerp synchronises interactive resize natively.
    ResizeSync::init(PHANDLE);
#endif
    g_state->resample = makeShared<CEventLoopTimer>(std::nullopt, [](SP<CEventLoopTimer>, void*) { forEachBar([](CTitleBar* bar) { bar->retry(); }); }, nullptr);
    g_pEventLoopManager->addTimer(g_state->resample);

    // Lua callbacks force decoration re-layout since option writes do not notify plugins.
    auto registerLua = [](const char* name, lua_CFunction fn) {
        if (!HyprlandAPI::addLuaFunction(PHANDLE, "hyprdecor", name, fn))
            throw std::runtime_error(std::string{"[hyprdecor] could not register "} + name);
    };
    registerLua("hidden_for", [](lua_State* L) { setAppList(L, g_state->hiddenFor); return 0; });
    registerLua("forced_for", [](lua_State* L) { setAppList(L, g_state->forcedFor); return 0; });
    registerLua("restyle", [](lua_State*) {
        Style::restyle();
        forEachBar([](CTitleBar* bar) {
            bar->resample();
            bar->reposition();
            bar->damageEntire();
        });
        return 0;
    });

    auto& events = Event::bus()->m_events;
    g_state->listeners = {
#ifndef LERP_NATIVE
        events.window.openEarly.listen([](PHLWINDOW w) { Placement::place(w); }),
        events.window.close.listen([](PHLWINDOW w) {
            Placement::remember(w);
            Zoom::onClose(w);
        }),
        events.exit.listen([] { Placement::rememberAll(); }),
#endif
        events.window.open.listen([](PHLWINDOW w) {
            WorkspaceMode::onOpen(w);
            onOpen(w);
        }),
        events.window.title.listen([](PHLWINDOW w) {
            if (const auto BAR = w ? CTitleBar::of(w) : nullptr)
                BAR->damageEntire();
        }),
        // Never call alterZOrder() here: its synthetic pointer move recurses into title-bar drags.
        events.window.active.listen([](PHLWINDOW w, Desktop::eFocusReason reason) {
            if ((static_cast<uint32_t>(reason) & static_cast<uint32_t>(Desktop::FOCUS_REASON_CLICK)) ||
                reason == Desktop::FOCUS_REASON_DISPATCH_FOCUSWINDOW ||
                reason == Desktop::FOCUS_REASON_KEYBIND ||
                reason == Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD)
                Desktop::windowState()->raise(w);
            animate(g_state->active.lock());
            animate(w);
            g_state->active = w;
        }),
        events.window.floating.listen([](PHLWINDOW w) {
            // Ignore temporary float while dragging a tile; persist real float toggles immediately.
            if (g_layoutManager->dragController()->target() != w->layoutTarget()) {
                // Clear fullscreen/maximize on float toggle so Hyprland does not restore it later.
                if (Fullscreen::controller()->isFullscreen(w))
                    Fullscreen::controller()->setFullscreenMode(w, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
#ifndef LERP_NATIVE
                Placement::floatingChanged(w);
#endif
            }
            Pointer::modeChanged(w, true);
        }),
        events.window.moveToWorkspace.listen([](PHLWINDOW w, PHLWORKSPACE workspace) {
            WorkspaceMode::onMove(w, workspace);
#ifndef LERP_NATIVE
            Zoom::onMove(w);
#endif
        }),
        events.window.fullscreen.listen([](PHLWINDOW w) {
#ifndef LERP_NATIVE
            Zoom::onFullscreen(w);
            ClientState::syncMaximized(w);
#endif
            WorkspaceMode::onFullscreen(w);
            Pointer::modeChanged(w, false);
        }),
        events.window.updateRules.listen([](PHLWINDOW w) {
            if (const auto BAR = CTitleBar::of(w)) {
                BAR->reposition();
                BAR->animate();
            }
        }),
        events.config.reloaded.listen([] {
            Style::reloaded();
            applyBars();
            forEachBar([](CTitleBar* bar) {
                bar->resample();
                bar->damageEntire();
            });
#ifndef LERP_NATIVE
            Zoom::reflowAll();
#endif
        }),
        // Disable direct scanout while a title bar is shown over a fullscreen window.
        events.render.preChecks.listen([](PHLMONITOR m) {
            forEachBar([&](CTitleBar* bar) {
                if (bar->overFullscreen(m))
                    m->m_solitaryClient.reset();
            });
        }),
        events.render.stage.listen(paintOverFullscreen),
        events.input.mouse.move.listen([](Vector2D pos, Event::SCallbackInfo& info) { Pointer::move(pos, info); }),
        events.input.mouse.button.listen([](IPointer::SButtonEvent e, Event::SCallbackInfo&) { Pointer::button(e); }),
    };

    decorateOpen();
    WorkspaceMode::applyAll();

    // Reload config so Hyprland applies newly registered plugin options.
    HyprlandAPI::reloadConfig();

    return {"hyprdecor", "Title bars, window motion, and floating window helpers", "local", "1.0"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    WorkspaceMode::exit();
#ifndef LERP_NATIVE
    Stacking::exit();
    ClientState::exit();
    Zoom::exit();
    ResizeSync::exit();
#endif
    WindowMotion::exit();
    g_state->listeners.clear();
    Pointer::exit();
    g_pEventLoopManager->removeTimer(g_state->resample);
    // Clear retained sub-passes before dlclose destroys decoration vtables.
    auto& ctx = g_pHyprRenderer->context();
    ctx.m_pass.clear();
    if (ctx.m_currentPass && ctx.m_currentPass != &ctx.m_pass) ctx.m_currentPass->clear();

    // Remove all decorations before dlclose, including on hidden or closing windows.
    removeAllBars();
}
