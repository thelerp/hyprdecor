#include "TitleBar.hpp"
#include "Style.hpp"
#include "WindowMath.hpp"
#ifndef LERP_NATIVE
#include "Zoom.hpp"
#endif

#include <hyprland/src/animation/AnimationManager.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/render/Renderer.hpp>

namespace {
    bool isFullscreen(PHLWINDOW window) {
        return window && Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_FULLSCREEN;
    }

    bool isMaximized(PHLWINDOW window) {
#ifdef LERP_NATIVE
        return window && Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_MAXIMIZED;
#else
        return window && (Zoom::isSoft(window) || Fullscreen::controller()->getFullscreenModes(window).internal == Fullscreen::FSMODE_MAXIMIZED);
#endif
    }
}

CTitleBar::CTitleBar(PHLWINDOW window) : IHyprWindowDecoration(window), m_window(window) {
    m_above = goesAbove();
    Animation::mgr()->createAnimation(m_above ? 1.F : 0.F, m_roll, Style::rollOut(), AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(0.F, m_reveal, Style::fade(), AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(0.F, m_hover, Style::hover(), AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(0.F, m_focus, Style::fade(), AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(Style::system(), m_color, Style::fade(), AVARDAMAGE_NONE);

    const auto damage = [this](auto) { damageEntire(); };
    // Rolling changes reserved extents above the window so the shadow tracks it.
    m_roll->setUpdateCallback([this](auto) { reposition(); });
    m_reveal->setUpdateCallback(damage);
    m_hover->setUpdateCallback(damage);
    m_focus->setUpdateCallback(damage);
    m_color->setUpdateCallback(damage);

    listen();
}

CTitleBar* CTitleBar::of(PHLWINDOW window) {
    if (!window)
        return nullptr;
    for (const auto& deco : window->presentation().decorations())
        if (const auto bar = dynamic_cast<CTitleBar*>(deco.get()))
            return bar;
    return nullptr;
}

bool CTitleBar::decorated() const {
    const auto w = m_window.lock();
    return validMapped(w) && w->m_ruleApplicator->decorate().valueOrDefault() && !hiddenFor(w);
}

bool CTitleBar::goesAbove() const {
    const auto w = m_window.lock();
    return w && w->isFloating() && decorated() && !isFullscreen(w);
}

bool CTitleBar::above() const {
    return m_roll->value() > 0;
}

bool CTitleBar::shown() const {
    return decorated() && (above() || g_state->revealed.lock() == m_window.lock());
}

SDecorationPositioningInfo CTitleBar::getPositioningInfo() {
    const auto w = m_window.lock();
    m_above      = goesAbove() || (Style::always() && decorated() && w && !isFullscreen(w));

    SDecorationPositioningInfo info;
    info.policy   = DECORATION_POSITION_STICKY;
    info.priority = 10005; // inside the border
    if (!Style::bars() || !decorated()) {
        info.edges          = 0;
        info.reserved       = false;
        info.desiredExtents = {{0.0, 0.0}, {0.0, 0.0}};
        return info;
    }
    if (m_above || above()) {
        // Reserve only once fully rolled out so rolling never resizes a tile or maximized window.
        info.edges          = DECORATION_EDGE_TOP;
        info.reserved       = m_above && m_roll->value() >= 1;
        info.desiredExtents = {{0.0, Style::height() * m_roll->value()}, {0.0, 0.0}};
    } else
        info.edges = DECORATION_EDGE_TOP | DECORATION_EDGE_BOTTOM | DECORATION_EDGE_LEFT | DECORATION_EDGE_RIGHT;
    return info;
}

void CTitleBar::onPositioningReply(const SDecorationPositioningReply&) {}

void CTitleBar::reposition() {
    g_pDecorationPositioner->repositionDeco(this);
    damageEntire();
    const auto w = m_window.lock();
    if (isMaximized(w) && w->layoutTarget() && w->layoutTarget()->space())
        w->layoutTarget()->space()->recalculate();
}

void CTitleBar::placeUnderGrab(const Vector2D& pointer) {
    const auto w      = m_window.lock();
    const auto target = w ? w->layoutTarget() : nullptr;
    if (!target || !w->isFloating())
        return;
#ifdef LERP_NATIVE
    const bool softRestoring = false;
#else
    const bool softRestoring = Zoom::restore(w, true);
#endif
    const bool fsRestoring = !softRestoring && Fullscreen::controller()->isFullscreen(w);
    if (fsRestoring)
        Fullscreen::controller()->setFullscreenMode(w, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);

    // Only reposition after un-maximizing; normal and snapped drags stay under the grab.
    if (!softRestoring && !fsRestoring)
        return;

    const auto size = fsRestoring ? target->lastFloatingSize() : target->position().size();
    if (size.x <= 0 || size.y <= 0)
        return;
    const auto grab = g_state->grab;
    g_layoutManager->setTargetGeom({pointer.x - grab.x * size.x, pointer.y - grab.y + Style::height(), size.x, size.y}, target);
    target->warpPositionSize();
}

void CTitleBar::keepOnScreen() {
    const auto w      = m_window.lock();
    const auto target = w ? w->layoutTarget() : nullptr;
    if (!m_above || !target || !target->space() || Fullscreen::controller()->isFullscreen(w) ||
        g_layoutManager->dragController()->target() == target)
        return;

    const auto area = target->space()->workArea(true);
    auto       box  = target->position();
    const auto top  = area.y + Style::height();
    if (box.y >= top)
        return;
    box.h = std::min(box.h, area.y + area.h - top);
    box.y = top;
    g_layoutManager->setTargetGeom(box, target);
}

CBox CTitleBar::windowBox() const {
    const auto w = m_window.lock();
    if (!validMapped(w))
        return {};
    auto box = w->getWindowMainSurfaceBox();
    if (w->m_workspace && !(w->m_state & Desktop::View::WINDOW_STATE_PINNED))
        box.translate(w->m_workspace->m_renderOffset->value());
    return box;
}

CBox CTitleBar::barBox() const {
    if (!validMapped(m_window.lock()))
        return {};
    const auto win = windowBox();
    const auto box = WindowMath::barBox({win.x, win.y, win.w, win.h}, above(), Style::height(), m_roll->value());
    return {box.x, box.y, box.w, box.h};
}

CBox CTitleBar::buttonBox(int button) const {
    const auto                  bar = barBox();
    const WindowMath::BarMetrics metrics{Style::height(), Style::button(), Style::gap(), Style::inset(), Style::buttonsRight()};
    const auto                  box = WindowMath::buttonBox({bar.x, bar.y, bar.w, bar.h}, metrics, button);
    return {box.x, box.y, box.w, box.h};
}

CBox CTitleBar::edgeBox() const {
    const auto win = windowBox();
    return {win.x, win.y - Style::height(), win.w, Style::height() + Style::edge()};
}

bool CTitleBar::onBar(const Vector2D& pos) const {
    return decorated() && (barBox().containsPoint(pos) || revealsAt(pos));
}

bool CTitleBar::revealsAt(const Vector2D& pos) const {
    return decorated() && !m_above && edgeBox().containsPoint(pos);
}

int CTitleBar::buttonAt(const Vector2D& pos) const {
    if (!Style::bars())
        return -1;
    for (int i = 0; i < Style::BUTTONS; ++i)
        if (buttonBox(i).expand(Style::gap() / 2).containsPoint(pos))
            return i;
    return -1;
}

void CTitleBar::animate() {
    const auto w = m_window.lock();
    if (!w)
        return;
    const auto ease = [](PHLANIMVAR<float>& var, float to, const SP<Style::Config>& config) {
        if (var->goal() == to)
            return;
        var->setConfig(config);
        *var = to;
    };
    const float out = m_above ? 1.F : 0.F;
    // Maximized windows reserve full bar height or none, so warp the roll.
    if (isMaximized(w)) {
        if (m_roll->value() != out || m_roll->goal() != out)
            m_roll->setValueAndWarp(out);
    } else
        ease(m_roll, out, m_above ? Style::rollOut() : Style::rollIn());
    ease(m_reveal, decorated() && !m_above && g_state->revealed.lock() == w ? 1.F : 0.F, Style::fade());
    ease(m_hover, g_state->hovered.lock() == w && g_state->overButtons ? 1.F : 0.F, Style::hover());
    ease(m_focus, Desktop::focusState()->window() == w ? 1.F : 0.F, Style::fade());
}

eDecorationType CTitleBar::getDecorationType() {
    return DECORATION_CUSTOM;
}

void CTitleBar::updateWindow(PHLWINDOW) {
    damageEntire();
}

void CTitleBar::damageEntire() {
    const auto w = m_window.lock();
    if (!validMapped(w))
        return;
    const auto win = windowBox();
    g_pHyprRenderer->damageBox({win.x, win.y - Style::height(), win.w, 2 * Style::height() + w->presentation().rounding()});
}

eDecorationLayer CTitleBar::getDecorationLayer() {
    // Under surface when above so window corners cover the bar; overlay otherwise.
    return above() ? DECORATION_LAYER_UNDER : DECORATION_LAYER_OVERLAY;
}

uint64_t CTitleBar::getDecorationFlags() {
    // Hidden overlay bars span the window box, so only accept input while shown.
    return DECORATION_PART_OF_MAIN_WINDOW | (shown() ? DECORATION_ALLOWS_MOUSE_INPUT : 0);
}

std::string CTitleBar::getDisplayName() {
    return "TitleBar";
}
