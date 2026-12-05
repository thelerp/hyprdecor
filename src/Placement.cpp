#include "Placement.hpp"
#include "StateFile.hpp"
#include "TitleBar.hpp"
#include "Style.hpp"
#include "WindowMath.hpp"
#include "WorkspaceMode.hpp"
#include "Zoom.hpp"

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/rule/Engine.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRule.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/layout/target/WindowTarget.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Monitor.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <unordered_map>

using namespace Desktop::Rule;

namespace {
    struct SRemembered {
        bool     floating = true;
        Vector2D size;
    };

    std::unordered_map<std::string, SRemembered> g_remembered;

    void save() {
        StateFile::saveAtomic(StateFile::path("remembered"), [](std::ostream& out) {
            for (const auto& [app, r] : g_remembered)
                out << r.floating << ' ' << sc<int>(r.size.x) << ' ' << sc<int>(r.size.y) << ' ' << app << '\n';
        });
    }

    std::optional<CBox> floatingBox(PHLWINDOW window) {
        if (!window->m_workspace || !window->m_workspace->space())
            return std::nullopt;

        const auto space = window->m_workspace->space();
        space->recheckWorkArea();
        const auto area = space->workArea(true);
        const auto bar  = CTitleBar::wanted(window) && !CTitleBar::hiddenFor(window) ? Style::height() : 0.0;

        const auto it         = g_remembered.find(window->metadata().initialAppID());
        const bool remembered = it != g_remembered.end() && it->second.size.x > 0 && it->second.size.y > 0;
        std::optional<WindowMath::Vec2> own;
        if (!remembered)
            if (const auto desired = window->layoutTarget()->desiredGeometry())
                own = WindowMath::Vec2{desired->size.x, desired->size.y};

        const auto cap = Style::sizeCap();
        const auto box = WindowMath::floatingBox({area.x, area.y, area.w, area.h}, bar, {cap.x, cap.y},
            remembered ? std::make_optional(WindowMath::Vec2{it->second.size.x, it->second.size.y}) : std::nullopt, own);
        return CBox{{box.x, box.y}, {box.w, box.h}};
    }

    void recordManaged(PHLWINDOW window) {
        auto& r    = g_remembered[window->metadata().initialAppID()];
        r.floating = Zoom::originallyFloating(window);
        if (window->isFloating() && !Fullscreen::controller()->isFullscreen(window) && !Zoom::isSoft(window))
            r.size = window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL);
    }
}

bool Placement::managed(PHLWINDOW window) {
    if (window->metadata().initialAppID().empty() || window->backend().traits().overrideRedirect || window->backend().parent() ||
        window->backend().traits().fullscreen || window->suggestsFloat())
        return false;

    static constexpr std::array DECIDING = {WINDOW_RULE_EFFECT_FLOAT,  WINDOW_RULE_EFFECT_TILE,       WINDOW_RULE_EFFECT_SIZE,
                                            WINDOW_RULE_EFFECT_MOVE,   WINDOW_RULE_EFFECT_CENTER,     WINDOW_RULE_EFFECT_FULLSCREEN,
                                            WINDOW_RULE_EFFECT_MAXIMIZE, WINDOW_RULE_EFFECT_FULLSCREENSTATE};
    bool byDefault = false;
    for (const auto& r : ruleEngine()->rules()) {
        if (r->type() != RULE_TYPE_WINDOW)
            continue;
        const auto rule = reinterpretPointerCast<CWindowRule>(r);
        // Include exec rules (`exec [float; size …]`) as user-owned rules.
        if (!rule->matches(window, true))
            continue;
        if (rule->name() == Placement::DEFAULT_RULE)
            byDefault = true;
        else if (std::ranges::any_of(DECIDING, [&](auto e) { return rule->effectsSet().contains(e); }))
            return false;
    }
    return byDefault;
}

void Placement::load() {
    std::ifstream in(StateFile::path("remembered"));
    for (std::string line; std::getline(in, line);)
        if (const auto r = WindowMath::parseRemembered(line))
            g_remembered[r->app] = SRemembered{r->floating, Vector2D{r->size.x, r->size.y}};
}

void Placement::place(PHLWINDOW window) {
    if (!Placement::managed(window))
        return;

    const auto mode = WorkspaceMode::mode(window->m_workspace);
    const auto it   = g_remembered.find(window->metadata().initialAppID());
    const bool tile = mode ? !*mode : (it != g_remembered.end() && !it->second.floating);
    if (tile) {
        window->windowTarget()->setFloatingInitial(false);
        return;
    }

    const auto box     = floatingBox(window);
    const auto monitor = window->m_workspace ? window->m_workspace->m_monitor.lock() : nullptr;
    if (!box || !monitor)
        return;

    // Rule positions are monitor-relative.
    const auto pos   = box->pos() - monitor->logicalBox().pos();
    auto&      rules = window->m_ruleApplicator->static_;
    rules.size       = Math::SExpressionVec2{std::to_string(sc<int>(box->w)), std::to_string(sc<int>(box->h))};
    rules.position   = Math::SExpressionVec2{std::to_string(sc<int>(pos.x)), std::to_string(sc<int>(pos.y))};
}

void Placement::floatingChanged(PHLWINDOW window) {
    if (!Placement::managed(window))
        return;
    if (window->isFloating() && !Fullscreen::controller()->isFullscreen(window)) {
        if (const auto box = floatingBox(window))
            g_layoutManager->setTargetGeom(*box, window->layoutTarget());
    } else if (!window->isFloating() && !g_layoutManager->dragController()->wasDraggingWindow()) {
        // Keep the pre-tile floating size; skip tiles dropped from a drag.
        const auto last = window->layoutTarget()->lastFloatingSize();
        if (last.x > 0 && last.y > 0)
            g_remembered[window->metadata().initialAppID()].size = last;
    }
    if (window->mapped()) {
        recordManaged(window);
        save();
    }
}

void Placement::remember(PHLWINDOW window) {
    if (!window->mapped() || !Placement::managed(window))
        return;
    recordManaged(window);
    save();
}

void Placement::rememberAll() {
    bool any = false;
    for (const auto& w : Desktop::windowState()->windows()) {
        if (!w->mapped() || !Placement::managed(w))
            continue;
        recordManaged(w);
        any = true;
    }
    if (any)
        save();
}
