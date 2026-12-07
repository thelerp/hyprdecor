#include "TitleBar.hpp"
#include "WindowMath.hpp"

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/X11Backend.hpp>
#include <hyprland/src/protocols/ServerDecorationKDE.hpp>
#include <hyprland/src/protocols/XDGDecoration.hpp>
#include <hyprland/src/protocols/XDGShell.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/xwayland/XSurface.hpp>
#include <hyprland/src/xwayland/XWayland.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>

namespace {
    using CX11Backend  = Desktop::View::CX11Backend;
    using CDecorations = std::unordered_map<wl_resource*, UP<CXDGDecoration>>;
    using CKdeDecos    = std::vector<UP<CServerDecorationKDE>>;

    // Explicit template instantiations legally access private protocol members ([temp.spec.general]).
    template <typename Tag, typename Ptr, Ptr Member>
    struct MemberAccess {
        friend Ptr getMember(Tag) { return Member; }
    };

    struct X11SurfaceTag {};
    WP<CXWaylandSurface> CX11Backend::* getMember(X11SurfaceTag);
    template struct MemberAccess<X11SurfaceTag, WP<CXWaylandSurface> CX11Backend::*, &CX11Backend::m_xwaylandSurface>;

#ifndef NO_XWAYLAND
    struct XwmConnTag {};
    UP<CXCBConnection> CXWM::* getMember(XwmConnTag);
    template struct MemberAccess<XwmConnTag, UP<CXCBConnection> CXWM::*, &CXWM::m_connection>;

    bool motifWantsTitleBar(xcb_window_t xid) {
        if (!xid || !g_pXWayland || !g_pXWayland->m_wm)
            return true;
        const auto&       connPtr = (*g_pXWayland->m_wm).*getMember(XwmConnTag{});
        xcb_connection_t* conn    = connPtr ? static_cast<xcb_connection_t*>(*connPtr) : nullptr;
        const auto        atom    = HYPRATOMS.find("_MOTIF_WM_HINTS");
        if (!conn || atom == HYPRATOMS.end() || !atom->second)
            return true;

        const auto cookie = xcb_get_property(conn, 0, xid, atom->second, XCB_ATOM_ANY, 0, 5);
        std::unique_ptr<xcb_get_property_reply_t, decltype(&std::free)> reply(
            xcb_get_property_reply(conn, cookie, nullptr), &std::free);
        if (!reply || reply->format != 32 || reply->value_len < 3)
            return true;

        const auto* hints = static_cast<const uint32_t*>(xcb_get_property_value(reply.get()));
        return WindowMath::motifWantsTitleBar(hints[0], hints[2]);
    }
#else
    bool motifWantsTitleBar(uint32_t) {
        return true;
    }
#endif

    struct XdgDecosTag {};
    CDecorations CXDGDecorationProtocol::* getMember(XdgDecosTag);
    template struct MemberAccess<XdgDecosTag, CDecorations CXDGDecorationProtocol::*, &CXDGDecorationProtocol::m_decorations>;

    struct KdeDecosTag {};
    CKdeDecos CServerDecorationKDEProtocol::* getMember(KdeDecosTag);
    template struct MemberAccess<KdeDecosTag, CKdeDecos CServerDecorationKDEProtocol::*, &CServerDecorationKDEProtocol::m_decos>;
}

int CTitleBar::decorationMode(PHLWINDOW window) {
    if (window->backend().isX11())
        return MODE_X11;
    const auto surface  = window->resource();
    const auto role     = surface ? dynamicPointerCast<CXDGSurfaceRole>(surface->m_role) : nullptr;
    const auto xdg      = role ? role->m_xdgSurface.lock() : nullptr;
    const auto toplevel = xdg ? xdg->m_toplevel.lock() : nullptr;
    if (!toplevel)
        return MODE_NOT_TOPLEVEL;

    if (PROTO::xdgDecoration) {
        for (const auto& [resource, decoration] : (*PROTO::xdgDecoration).*getMember(XdgDecosTag{}))
            if (CXDGToplevelResource::fromResource(resource) == toplevel)
                return decoration->mostRecentlyRequested;
    }
    if (PROTO::serverDecorationKDE) {
        for (const auto& deco : (*PROTO::serverDecorationKDE).*getMember(KdeDecosTag{})) {
            if (!deco || deco->m_surf != surface)
                continue;
            return deco->m_mostRecentlyRequested == ORG_KDE_KWIN_SERVER_DECORATION_MANAGER_MODE_SERVER
                       ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                       : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
        }
    }
    return PROTO::xdgDecoration ? MODE_NO_OBJECT : MODE_NO_PROTOCOL;
}

bool CTitleBar::wanted(PHLWINDOW window) {
    if (forcedFor(window))
        return true;
    const int mode = decorationMode(window);
    switch (mode) {
        case MODE_X11: {
            const auto surface = (static_cast<CX11Backend&>(window->backend()).*getMember(X11SurfaceTag{})).lock();
            if (!surface || window->backend().traits().overrideRedirect || window->backend().traits().suggestsNoBorder)
                return false;
            const auto& types  = surface->m_atoms;
            const bool  normal = types.empty() || std::ranges::contains(types, HYPRATOMS["_NET_WM_WINDOW_TYPE_NORMAL"]) ||
                std::ranges::contains(types, HYPRATOMS["_NET_WM_WINDOW_TYPE_DIALOG"]);
            return normal && motifWantsTitleBar(surface->m_xID);
        }
        case MODE_NO_PROTOCOL:
        case MODE_NOT_TOPLEVEL:
            return true;
        case MODE_NO_OBJECT:
            // xdg-decoration defaults to client-side when no decoration object was created.
            return false;
        default:
            return mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
    }
}

bool CTitleBar::hiddenFor(PHLWINDOW window) {
    return std::ranges::contains(g_state->hiddenFor, window->metadata().appID());
}

bool CTitleBar::forcedFor(PHLWINDOW window) {
    return std::ranges::contains(g_state->forcedFor, window->metadata().appID());
}
