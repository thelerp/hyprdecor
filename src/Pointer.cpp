#include "TitleBar.hpp"
#ifdef LERP_NATIVE
#include "NativeWindow.hpp"
#else
#include "Zoom.hpp"
#endif
#include "Style.hpp"
#ifndef LERP_NATIVE
#include "ClientState.hpp"
#endif

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/desktop/state/ViewHitTester.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/protocols/LayerShell.hpp>
#include <hyprland/src/state/MonitorState.hpp>

#include <linux/input-event-codes.h>

#include <algorithm>

namespace {
    void toggleMaximize(PHLWINDOW window) {
#ifdef LERP_NATIVE
        NativeWindow::toggleMaximize(window);
#else
        Zoom::toggle(window);
#endif
    }

    void minimizeWindow(PHLWINDOW window) {
#ifdef LERP_NATIVE
        NativeWindow::minimize(window);
#else
        ClientState::minimize(window);
#endif
    }

    void animate(PHLWINDOW window) {
        if (const auto bar = window ? CTitleBar::of(window) : nullptr)
            bar->animate();
    }

    std::optional<Time::steady_dur> after(int ms) {
        return std::chrono::milliseconds(ms);
    }

    bool underShell(const Vector2D& pos) {
        const auto monitor = State::monitorState()->query().vec(pos).run();
        if (!monitor)
            return true;
        Vector2D local;
        PHLLS    layer;
        for (const auto level : {ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY})
            if (Desktop::viewState()->hitTest().layerSurfaceAt(pos, &monitor->m_layerSurfaceLayers[level], &local, &layer))
                return true;
        return false;
    }

    // Topmost barred window at pos, falling through to one directly below a gap.
    PHLWINDOW windowAt(const Vector2D& pos) {
        if (underShell(pos))
            return nullptr;
        const auto props = Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING;
        auto       window = Desktop::viewState()->hitTest().windowAt(pos, props);
        if (!window)
            window = Desktop::viewState()->hitTest().windowAt({pos.x, pos.y + Style::height()}, props);
        return window && CTitleBar::of(window) ? window : nullptr;
    }

    void wait(PHLWINDOW window) {
        if (g_state->waiting.lock() == window)
            return;
        g_state->waiting = window;
        g_state->dwell->updateTimeout(window ? after(Style::dwell()) : std::nullopt);
    }

    void settle() {
        const auto out = g_state->revealed.lock();
        if (!out || g_state->hovered.lock() == out)
            g_state->linger->updateTimeout(std::nullopt);
        else if (!g_state->linger->armed())
            g_state->linger->updateTimeout(after(Style::linger()));
    }

    void onDwell() {
        const auto w   = g_state->waiting.lock();
        const auto bar = w ? CTitleBar::of(w) : nullptr;
        g_state->waiting.reset();
        if (!bar || !bar->revealsAt(g_state->pointer) || !g_state->held.empty())
            return;
        g_state->reveal(w);
        g_state->hover(w, bar->buttonAt(g_state->pointer) != -1);
    }

    void onLinger() {
        const auto out = g_state->revealed.lock();
        if (out && g_state->hovered.lock() != out)
            g_state->reveal(nullptr);
    }

    SP<CEventLoopTimer> timer(void (*fire)()) {
        auto t = makeShared<CEventLoopTimer>(std::nullopt, [fire](SP<CEventLoopTimer>, void*) { fire(); }, nullptr);
        g_pEventLoopManager->addTimer(t);
        return t;
    }
}

void SState::hover(PHLWINDOW window, bool buttons) {
    const auto old = hovered.lock();
    if (old == window && overButtons == buttons)
        return;
    if (old != window)
        armed = -1;
    hovered     = window;
    overButtons = buttons;
    animate(old);
    animate(window);
}

void SState::reveal(PHLWINDOW window) {
    const auto old = revealed.lock();
    linger->updateTimeout(std::nullopt);
    if (old == window)
        return;
    revealed = window;
    animate(old);
    animate(window);
}

void Pointer::init() {
    g_state->dwell  = timer(onDwell);
    g_state->linger = timer(onLinger);
}

void Pointer::exit() {
    for (const auto& t : {g_state->dwell, g_state->linger})
        if (t)
            g_pEventLoopManager->removeTimer(t);
}

void Pointer::move(const Vector2D& pos, Event::SCallbackInfo& info) {
    g_state->pointer = pos;
    if (info.cancelled) {
        g_state->hover(nullptr, false);
        wait(nullptr);
        settle();
        return;
    }

    if (const auto w = g_state->dragging.lock()) {
        if (std::ranges::contains(g_state->held, BTN_LEFT) && validMapped(w)) {
            if (const auto bar = CTitleBar::of(w))
                bar->placeUnderGrab(pos);
            g_layoutManager->beginDragTarget(w->layoutTarget(), MBIND_MOVE);
        }
        g_state->dragging.reset();
    }

    const auto window = windowAt(pos);
    const auto bar    = window ? CTitleBar::of(window) : nullptr;
    const bool out    = bar && (bar->above() || g_state->revealed.lock() == window);
    auto       on     = out && bar->onBar(pos) ? window : nullptr;
    // Ignore newly entered bars while a button is held (e.g. text selection dragged upward).
    const bool holding = !g_state->held.empty();
    if (holding && on != g_state->hovered.lock())
        on = nullptr;

    g_state->hover(on, on && bar->buttonAt(pos) != -1);
    wait(!on && !holding && bar && bar->revealsAt(pos) ? window : nullptr);
    settle();
    if (g_state->armed != -1 && (!on || bar->buttonAt(pos) != g_state->armed))
        g_state->armed = -1;
}

void Pointer::button(const IPointer::SButtonEvent& e) {
    if (e.state == WL_POINTER_BUTTON_STATE_PRESSED)
        g_state->held.push_back(e.button);
    else
        std::erase(g_state->held, e.button);
}

void Pointer::modeChanged(PHLWINDOW window, bool floated) {
    const auto bar = CTitleBar::of(window);
    if (!bar)
        return;
    if (g_state->hovered.lock() == window)
        g_state->hover(nullptr, false);
    if (g_state->revealed.lock() == window)
        g_state->reveal(nullptr);
    if (g_state->waiting.lock() == window)
        wait(nullptr);
    bar->reposition();
    if (floated)
        bar->keepOnScreen();
    bar->animate();
}

bool CTitleBar::onInputOnDeco(const eInputType type, const Vector2D& pos, std::any data) {
    if (type != INPUT_TYPE_BUTTON || !shown() || !barBox().containsPoint(pos))
        return false;

    const auto& e = std::any_cast<const IPointer::SButtonEvent&>(data);
    if (e.button != BTN_LEFT)
        return true;

    if (e.state != WL_POINTER_BUTTON_STATE_PRESSED) {
        const int armed = g_state->armed;
        g_state->armed  = -1;
        g_state->dragging.reset();
        if (armed != -1 && armed == buttonAt(pos))
            act(armed);
        return true;
    }

    const auto w = m_window.lock();
    if (!w)
        return false;
    if (!Desktop::focusState()->isWindowActive(w))
        Desktop::focusState()->rawWindowFocus(w, Desktop::FOCUS_REASON_CLICK);
    if (w->isFloating())
        Desktop::windowState()->raise(w);

    const int btn = buttonAt(pos);
    g_state->hover(w, btn != -1);
    g_state->armed = btn;
    if (btn != -1) {
        m_lastClickMs = 0; // a button click is not half of a title double-click
        return true;
    }

    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
    if (m_lastClickMs != 0 && now - m_lastClickMs < 400 &&
        std::abs(pos.x - m_lastClickPos.x) < 12 && std::abs(pos.y - m_lastClickPos.y) < 12) {
        m_lastClickMs = 0;
        g_state->dragging.reset();
        toggleMaximize(w);
        return true;
    }

    m_lastClickMs     = now;
    m_lastClickPos    = pos;
    g_state->dragging = w;
    const auto bar    = barBox();
    g_state->grab     = {bar.w > 0 ? (pos.x - bar.x) / bar.w : 0.5, pos.y - bar.y};
    return true;
}

void CTitleBar::act(int button) {
    const auto w = m_window.lock();
    if (!w)
        return;
    switch (button) {
        case 0: (void)Config::Actions::closeWindow(w); break;
        case 1: minimizeWindow(w); break;
        case 2: toggleMaximize(w); break;
    }
}
