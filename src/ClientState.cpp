#include "ClientState.hpp"
#include "HookHelper.hpp"
#include "Zoom.hpp"

#include <fstream>

#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/desktop/view/window/WindowBackend.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/protocols/XDGShell.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <span>
#include <unordered_map>

using CToplevel = SP<CXdgToplevel>;

namespace {
    // CXDGToplevelResource keeps m_resource private.
    CToplevel CXDGToplevelResource::* toplevelResourceMember();
    template <CToplevel CXDGToplevelResource::* MEMBER>
    struct SToplevelResourceAccess {
        friend CToplevel CXDGToplevelResource::* toplevelResourceMember() { return MEMBER; }
    };
    template struct SToplevelResourceAccess<&CXDGToplevelResource::m_resource>;

    using OnFullscreen = void (*)(void*, const Desktop::View::SClientFullscreenRequest&);
    using SendCaps     = void (*)(void*, wl_array*);

    HANDLE         g_handle   = nullptr;
    CFunctionHook* g_capsHook = nullptr;
    CFunctionHook* g_fsHook   = nullptr;

    // Ignore startup maximize acks and dedupe rapid double-click requests.
    constexpr auto SETTLE = std::chrono::milliseconds(1000);
    constexpr auto DEDUPE = std::chrono::milliseconds(150);

    std::unordered_map<PHLWINDOWREF, std::chrono::steady_clock::time_point> g_openedAt;
    std::unordered_map<PHLWINDOWREF, std::chrono::steady_clock::time_point> g_lastRequest;
    std::unordered_map<PHLWINDOWREF, CHyprSignalListener>                   g_minimize;
    std::unordered_map<PHLWINDOWREF, bool>                                  g_honest;
    std::vector<CHyprSignalListener>                                        g_listeners;

    void pruneExpired() {
        std::erase_if(g_minimize, [](const auto& kv) { return kv.first.expired(); });
        std::erase_if(g_openedAt, [](const auto& kv) { return kv.first.expired(); });
        std::erase_if(g_lastRequest, [](const auto& kv) { return kv.first.expired(); });
        std::erase_if(g_honest, [](const auto& kv) { return kv.first.expired(); });
    }

    // Append MINIMIZE in-place; GTK 4.20+ ignores a second wm_capabilities event.
    void hkSendCaps(void* self, wl_array* caps) {
        if (caps) {
            const auto view = caps->data ? std::span<const uint32_t>(static_cast<const uint32_t*>(caps->data), caps->size / sizeof(uint32_t))
                                         : std::span<const uint32_t>{};
            if (!std::ranges::contains(view, XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE))
                if (auto* slot = sc<uint32_t*>(wl_array_add(caps, sizeof(uint32_t))))
                    *slot = XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE;
        }
        if (g_capsHook)
            HookHelper::original<SendCaps>(g_capsHook)(self, caps);
    }

    void sendCapabilities(CToplevel resource) {
        if (!resource || resource->version() < 5)
            return;
        wl_array arr;
        wl_array_init(&arr);
        for (const auto cap : {XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN, XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE,
                               XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE}) {
            if (auto* slot = sc<uint32_t*>(wl_array_add(&arr, sizeof(uint32_t))))
                *slot = cap;
        }
        resource->sendWmCapabilities(&arr);
        wl_array_release(&arr);
    }

    bool settling(const PHLWINDOW& window) {
        if (!window)
            return false;
        const auto it = g_openedAt.find(window);
        return it != g_openedAt.end() && std::chrono::steady_clock::now() - it->second < SETTLE;
    }

    bool duplicate(const PHLWINDOW& window) {
        if (!window)
            return false;
        const auto now = std::chrono::steady_clock::now();
        const auto it  = g_lastRequest.find(window);
        const bool dup = it != g_lastRequest.end() && now - it->second < DEDUPE;
        g_lastRequest[window] = now;
        return dup;
    }

    bool isHonest(const PHLWINDOW& window) {
        if (!window)
            return false;
        const auto it = g_honest.find(window);
        return it != g_honest.end() && it->second;
    }

    void zoomRequest(PHLWINDOW window) {
        if (!window || !window->mapped() || settling(window) || duplicate(window))
            return;
        if (Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_FULLSCREEN)
            return;
        Zoom::toggle(window);
    }

    SP<CXDGToplevelResource> toplevelOf(PHLWINDOW window) {
        const auto surface = window ? window->resource() : nullptr;
        const auto role    = surface ? dynamicPointerCast<CXDGSurfaceRole>(surface->m_role) : nullptr;
        const auto xdg     = role ? role->m_xdgSurface.lock() : nullptr;
        return xdg ? xdg->m_toplevel.lock() : nullptr;
    }

    // GTK 4 keeps permanent maximized state to suppress client shadow margins.
    bool honestClient(PHLWINDOW window) {
        if (!window || window->backend().isX11())
            return false;
        const auto pid = window->backend().pid();
        if (pid <= 0)
            return false;
        std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
        if (!maps)
            return false;
        for (std::string line; std::getline(maps, line);)
            if (line.find("libgtk-4.so") != std::string::npos)
                return false;
        return true;
    }

    void attach(PHLWINDOW window) {
        if (!window)
            return;
        pruneExpired();
        g_openedAt[window] = std::chrono::steady_clock::now();
        g_honest[window]   = honestClient(window);
        const auto toplevel = toplevelOf(window);
        if (!toplevel)
            return;
        PHLWINDOWREF weak = window;
        g_minimize[window] = toplevel->m_events.stateChanged.listen([weak] {
            const auto w = weak.lock();
            if (!w || !w->mapped() || !w->resource())
                return;
            if (const auto top = toplevelOf(w); top && top->m_state.requestsMinimize.value_or(false))
                ClientState::minimize(w);
        });
        ClientState::syncMaximized(window);
    }

    void detach(PHLWINDOW window) {
        if (!window)
            return;
        g_minimize.erase(window);
        g_openedAt.erase(window);
        g_lastRequest.erase(window);
        g_honest.erase(window);
        pruneExpired();
    }

    // Withhold maximize from stock Hyprland (which only updates client state) and toggle zoom instead.
    void hkRequestFullscreen(void* self, const Desktop::View::SClientFullscreenRequest& request) {
        const auto window = static_cast<Desktop::View::CWindow*>(self)->m_self.lock();
        auto       rest   = request;
        rest.maximized.reset();
        if (g_fsHook)
            HookHelper::original<OnFullscreen>(g_fsHook)(self, rest);

        if (window && request.maximized.has_value() &&
            request.origin == Desktop::View::SClientFullscreenRequest::ORIGIN_BACKEND)
            zoomRequest(window);
    }
}

void ClientState::syncMaximized(PHLWINDOW window) {
    if (!window || !isHonest(window))
        return;
    PHLWINDOWREF weak = window;
    g_pEventLoopManager->doLater([weak] {
        const auto w = weak.lock();
        if (!w || !w->mapped() || !isHonest(w))
            return;
        const auto top = toplevelOf(w);
        if (!top)
            return;
        const bool zoomed = Zoom::isSoft(w) ||
            Fullscreen::controller()->getFullscreenModes(w).internal == Fullscreen::FSMODE_MAXIMIZED;
        top->setMaximized(zoomed);
    });
}

void ClientState::minimize(PHLWINDOW window) {
    if (!window || !window->m_workspace || window->m_workspace->addressableName() == "special:minimized")
        return;
    const auto origin = window->m_workspace;
    const auto id     = origin->numberedID();
    if (!id || *id == 0)
        return;

    constexpr std::string_view prefix = "lerp-minimized-from-";
    for (const auto& tag : window->m_ruleApplicator->m_tagKeeper.getTags())
        if (tag.starts_with(prefix))
            (void)Config::Actions::tag("-" + tag, window);
    const auto tag = std::string(prefix) + std::to_string(*id);
    (void)Config::Actions::tag("+" + tag, window);
    if (!Config::Actions::moveToWorkspace("special:minimized", true, window)) {
        (void)Config::Actions::tag("-" + tag, window);
        return;
    }
    (void)Config::Actions::changeWorkspace(origin);
}

void ClientState::init(HANDLE handle) {
    g_handle = handle;

    g_fsHook = HookHelper::install(handle, "requestClientFullscreen", "Desktop::View::CWindow::requestClientFullscreen(", (void*)hkRequestFullscreen);
    if (!g_fsHook) {
        std::cerr << "[hyprdecor] client maximize hook unavailable\n";
        return;
    }

    g_capsHook = HookHelper::install(handle, "sendWmCapabilities", "CXdgToplevel::sendWmCapabilities(", (void*)hkSendCaps);

    auto& events = Event::bus()->m_events;
    g_listeners.emplace_back(events.window.open.listen([](PHLWINDOW w) { attach(w); }));
    g_listeners.emplace_back(events.window.close.listen([](PHLWINDOW w) { detach(w); }));
    for (const auto& window : Desktop::windowState()->windows()) {
        if (!window || !window->mapped())
            continue;
        attach(window);
        if (const auto top = toplevelOf(window))
            sendCapabilities((*top).*toplevelResourceMember());
    }
}

void ClientState::exit() {
    g_listeners.clear();
    g_minimize.clear();
    g_openedAt.clear();
    g_lastRequest.clear();
    g_honest.clear();
    HookHelper::removeAll(g_handle, {&g_capsHook, &g_fsHook});
    g_handle = nullptr;
}
