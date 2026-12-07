// Offline checks for the plugin's pure geometry and state parsing.
// Built by tests/run.sh; no Hyprland headers or running compositor.

#include "WindowMath.hpp"

#include <cmath>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

namespace {
    int checks   = 0;
    int failures = 0;

    void check(bool ok, const std::string& name) {
        ++checks;
        if (!ok) {
            ++failures;
            std::cerr << "FAIL: " << name << '\n';
        }
    }

    void near(double actual, double expected, const std::string& name) {
        check(std::abs(actual - expected) < 1e-9, name + " (got " + std::to_string(actual) + ", want " + std::to_string(expected) + ")");
    }

    void box(const WindowMath::Rect& actual, const WindowMath::Rect& expected, const std::string& name) {
        near(actual.x, expected.x, name + ".x");
        near(actual.y, expected.y, name + ".y");
        near(actual.w, expected.w, name + ".w");
        near(actual.h, expected.h, name + ".h");
    }

    void placement() {
        using namespace WindowMath;

        const Rect area{0, 0, 1920, 1080};
        const Vec2 cap{0.7, 0.8};

        const auto fitted = fittedSize({3000, 2000}, {area.w, area.h}, cap, 28);
        near(fitted.x, 1344, "placement.cap.width");
        near(fitted.y, 836, "placement.cap.height-with-bar");
        const auto small = fittedSize({400, 300}, {area.w, area.h}, cap, 28);
        near(small.x, 400, "placement.own-below-cap.width");
        near(small.y, 300, "placement.own-below-cap.height");

        box(floatingBox(area, 28, cap, Vec2{800, 600}, std::nullopt), {560, 254, 800, 600}, "placement.remembered");
        box(floatingBox(area, 28, cap, std::nullopt, Vec2{3000, 2000}), {288, 136, 1344, 836}, "placement.own-capped");
        box(floatingBox(area, 28, cap, std::nullopt, std::nullopt), {288, 136, 1344, 836}, "placement.no-own");
        box(floatingBox(area, 28, cap, std::nullopt, Vec2{400, 300}), {760, 404, 400, 300}, "placement.own-small");
        box(floatingBox(area, 28, cap, Vec2{3000, 2000}, std::nullopt), {0, 28, 1920, 1052}, "placement.remembered-clamped");
        box(floatingBox(area, 28, cap, Vec2{0, 0}, Vec2{400, 300}), {760, 404, 400, 300}, "placement.zero-remembered-falls-back");

        const Rect offset{100, 50, 1280, 720};
        box(floatingBox(offset, 28, cap, Vec2{640, 480}, std::nullopt), {420, 184, 640, 480}, "placement.work-area-origin");

        // A size and an origin are rounded together, as Hyprland's boxes are.
        box(floatingBox(area, 28, cap, Vec2{800.5, 600.5}, std::nullopt), {560, 254, 801, 601}, "placement.rounding");
    }

    void titleBar() {
        using namespace WindowMath;

        const BarMetrics metrics{28, 12, 8, 12, false};
        const Rect       bar{100, 200, 800, 28};

        near(buttonRowWidth(metrics), 52, "titlebar.row-width");
        box(buttonBox(bar, metrics, 0), {112, 208, 12, 12}, "titlebar.left.close");
        box(buttonBox(bar, metrics, 1), {132, 208, 12, 12}, "titlebar.left.minimize");
        box(buttonBox(bar, metrics, 2), {152, 208, 12, 12}, "titlebar.left.zoom");

        const BarMetrics right{28, 12, 8, 12, true};
        check(buttonSlot(0, true) == 2, "titlebar.slot.close-far-right");
        check(buttonSlot(1, true) == 0, "titlebar.slot.minimize-left");
        check(buttonSlot(2, true) == 1, "titlebar.slot.zoom-middle");
        check(buttonSlot(0, false) == 0, "titlebar.slot.left-close");
        box(buttonBox(bar, right, 0), {876, 208, 12, 12}, "titlebar.right.close");
        box(buttonBox(bar, right, 1), {836, 208, 12, 12}, "titlebar.right.minimize");
        box(buttonBox(bar, right, 2), {856, 208, 12, 12}, "titlebar.right.zoom");

        const Rect window{100, 200, 800, 600};
        box(barBox(window, false, 28, 1), {100, 200, 800, 28}, "titlebar.over-window");
        box(barBox(window, true, 28, 1), {100, 172, 800, 28}, "titlebar.above-window");
        box(barBox(window, true, 28, 0.5), {100, 186, 800, 14}, "titlebar.rolling-out");
    }

    void parsers() {
        using namespace WindowMath;

        const auto remembered = parseRemembered("1 800 600 firefox");
        check(remembered.has_value(), "parser.remembered.valid");
        check(remembered && remembered->floating, "parser.remembered.floating");
        check(remembered && remembered->size.x == 800 && remembered->size.y == 600, "parser.remembered.size");
        check(remembered && remembered->app == "firefox", "parser.remembered.app");

        const auto tiled = parseRemembered("0 400 300 org.example.App");
        check(tiled && !tiled->floating, "parser.remembered.tiled");
        check(tiled && tiled->app == "org.example.App", "parser.remembered.dotted-app");

        const auto spaced = parseRemembered("1 800 600 App With Spaces");
        check(spaced && spaced->app == "App With Spaces", "parser.remembered.app-with-spaces");

        check(!parseRemembered("1 800 600 ").has_value(), "parser.remembered.empty-app");
        check(!parseRemembered("1 800").has_value(), "parser.remembered.incomplete");
        check(!parseRemembered("").has_value(), "parser.remembered.empty-line");
        check(!parseRemembered("floating 1 2 app").has_value(), "parser.remembered.bad-flag");

        const auto mode = parseWorkspaceMode("1 \"1\"");
        check(mode && mode->floating && mode->workspace == "1", "parser.workspace.floating");
        const auto special = parseWorkspaceMode("0 \"special:minimized\"");
        check(special && !special->floating && special->workspace == "special:minimized", "parser.workspace.tiled-special");
        const auto spacedWorkspace = parseWorkspaceMode("1 \"work space\"");
        check(spacedWorkspace && spacedWorkspace->workspace == "work space", "parser.workspace.quoted-space");
        check(!parseWorkspaceMode("1 \"\"").has_value(), "parser.workspace.empty-name");
        check(!parseWorkspaceMode("").has_value(), "parser.workspace.empty-line");

        // The writer's std::quoted form reads back, including an embedded quote.
        std::ostringstream saved;
        saved << 1 << ' ' << std::quoted("work\"space");
        const auto roundTrip = parseWorkspaceMode(saved.str());
        check(roundTrip && roundTrip->floating && roundTrip->workspace == "work\"space", "parser.workspace.quoted-round-trip");
    }

    void motifHints() {
        using WindowMath::motifWantsTitleBar;

        check(motifWantsTitleBar(0x0, 0x0), "motif.no-decor-flag-defaults-ssd");
        check(motifWantsTitleBar(0x1, 0x0), "motif.only-functions-flag-defaults-ssd");
        check(!motifWantsTitleBar(0x2, 0x0), "motif.steam-csd-no-decor");
        check(!motifWantsTitleBar(0x2, 0x2), "motif.border-only-no-title");
        check(motifWantsTitleBar(0x2, 0x1), "motif.decor-all");
        check(motifWantsTitleBar(0x2, 0x8), "motif.decor-title");
        check(motifWantsTitleBar(0x2, 0x7f), "motif.all-bits-set");
    }
}

void genieTarget() {
    const auto local = WindowMath::toMonitorLocal({1920 + 100, 1040, 48, 48}, {1920, 0});
    check(local.x == 100 && local.y == 1040 && local.w == 48 && local.h == 48, "genie.target.second-monitor");
    const auto origin = WindowMath::toMonitorLocal({10, 20, 5, 6}, {0, 0});
    check(origin.x == 10 && origin.y == 20 && origin.w == 5 && origin.h == 6, "genie.target.first-monitor");
    const auto negative = WindowMath::toMonitorLocal({-1000, 50, 30, 30}, {-1920, 0});
    check(negative.x == 920 && negative.y == 50, "genie.target.negative-origin");
}

int main() {
    genieTarget();
    placement();
    titleBar();
    parsers();
    motifHints();

    std::cout << "window-math: " << checks << " checks, " << failures << " failed\n";
    return failures == 0 ? 0 : 1;
}
