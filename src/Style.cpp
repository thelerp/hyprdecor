#include "Style.hpp"

#include <hyprland/src/animation/AnimationManager.hpp>
#include <hyprland/src/config/shared/animation/AnimationTree.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/config/values/types/ColorValue.hpp>
#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>

#include <cmath>
#include <sstream>

namespace {
    using Config::Values::CBoolValue;
    using Config::Values::CColorValue;
    using Config::Values::CFloatValue;
    using Config::Values::CIntValue;
    using Config::Values::CStringValue;

    struct SInkValues {
        SP<CColorValue>                             text;
        std::array<SP<CColorValue>, Style::BUTTONS> buttons;
    };

    SP<CColorValue>           g_bar;
    std::array<SInkValues, 2> g_inks; // 0 = light bar, 1 = dark bar
    SP<CIntValue>             g_hover, g_fade, g_rollOut, g_rollIn, g_dwell, g_linger;
    SP<CIntValue>             g_minimize, g_exposure, g_move, g_close;
    SP<CIntValue>             g_height, g_button, g_gap, g_inset, g_edge, g_fontPoints, g_fontWeight, g_buttons;
    SP<CBoolValue>            g_buttonsRight, g_bars, g_always;
#ifndef LERP_NATIVE
    SP<CFloatValue>           g_widthCap, g_heightCap;
#endif
    SP<CFloatValue>           g_glyphScale;
    SP<CStringValue>          g_fontFamily;
    SP<Style::Config>         g_hoverConfig, g_fadeConfig, g_rollOutConfig, g_rollInConfig, g_minimizeConfig;

    struct SCurve {
        const char*      name;
        SP<CStringValue> value;
        std::string      added = {};
    };
    SCurve g_standard{"windowsStandard"}, g_emphasized{"windowsEmphasized"}, g_motion{"windowsMotion"};

    CHyprColor color(const SP<CColorValue>& value) {
        return CHyprColor{sc<uint64_t>(value->value())};
    }

    double luminance(const CHyprColor& c) {
        const auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
    }

    void addCurve(SCurve& curve) {
        const auto value = curve.value->value();
        if (value == curve.added && Animation::mgr()->bezierExists(curve.name))
            return;
        std::istringstream in(value);
        double             x1, y1, x2, y2;
        const bool         ok = static_cast<bool>(in >> x1 >> y1 >> x2 >> y2);
        Animation::mgr()->addBezierWithName(curve.name, ok ? Vector2D{x1, y1} : Vector2D{0, 0}, ok ? Vector2D{x2, y2} : Vector2D{1, 1});
        curve.added = value;
    }

    SP<Style::Config> config(SP<Style::Config>& cfg, const SP<CIntValue>& ms, SCurve& curve, const char* leaf = "fade") {
        addCurve(curve);
        if (!cfg) {
            cfg             = makeShared<Style::Config>();
            cfg->overridden = true;
            cfg->pValues    = cfg;
        }
        const auto node      = ::Config::animationTree()->getAnimationPropertyConfig(leaf);
        const auto values    = node ? node->pValues.lock() : nullptr;
        cfg->internalBezier  = curve.name;
        cfg->internalEnabled = values ? values->internalEnabled : 1;
        // Hyprland counts animation speed in tenths of a second.
        cfg->internalSpeed   = std::max(0.1F, ms->value() / 100.F);
        return cfg;
    }
}

void Style::init(HANDLE handle) {
    const auto REDRAW = ::Config::Supplementary::REFRESH_WINDOW_STATES;
    const auto add    = [&](auto value) {
        HyprlandAPI::addConfigValueV2(handle, value);
        return value;
    };
    const auto addColor = [&](const char* name, const char* desc, uint64_t def) {
        return add(makeShared<CColorValue>(name, desc, def, ::Config::Values::SColorValueOptions{.refresh = REDRAW}));
    };
    const auto addMs = [&](const char* name, const char* desc, int64_t def) {
        return add(makeShared<CIntValue>(name, desc, def, ::Config::Values::SIntValueOptions{.min = 0}));
    };
    const auto addSize = [&](const char* name, const char* desc, int64_t def) {
        return add(makeShared<CIntValue>(name, desc, def, ::Config::Values::SIntValueOptions{.min = 1}));
    };
    const auto addBool = [&](const char* name, const char* desc, bool def) {
        return add(makeShared<CBoolValue>(name, desc, def, ::Config::Values::SBoolValueOptions{.refresh = REDRAW}));
    };
    const auto addCap = [&](const char* name, const char* desc, float def) {
        return add(makeShared<CFloatValue>(name, desc, def, ::Config::Values::SFloatValueOptions{.min = 0.01F, .max = 1.F}));
    };

    g_buttons = add(makeShared<CIntValue>("plugin:hyprdecor:buttons_style", "Traffic-light look: 0 liquid, 1 flat", 0,
                                          ::Config::Values::SIntValueOptions{.min = 0, .max = 1, .refresh = REDRAW}));
    g_bars         = addBool("plugin:hyprdecor:bars", "Draw the window title bars", true);
    g_always       = addBool("plugin:hyprdecor:always", "Keep the bars out on tiled windows too", false);
    g_height       = addSize("plugin:hyprdecor:height", "Title-bar height in logical pixels", 28);
    g_button       = addSize("plugin:hyprdecor:button_size", "Title-bar button diameter", 12);
    g_glyphScale   = addCap("plugin:hyprdecor:glyph_scale", "Glyph size as a share of its title-bar button", 0.65F);
    g_gap          = addMs("plugin:hyprdecor:button_gap", "Gap between title-bar buttons", 8);
    g_inset        = addMs("plugin:hyprdecor:button_inset", "Title-bar button inset", 12);
    g_buttonsRight = addBool("plugin:hyprdecor:buttons_right", "Put the title-bar buttons on the right", true);
    g_edge         = addMs("plugin:hyprdecor:reveal_edge", "Top edge that reveals an overlaid bar", 4);
    g_fontPoints   = addSize("plugin:hyprdecor:font_size", "Title font size in points", 10);
    g_fontWeight   = addSize("plugin:hyprdecor:font_weight", "Title font weight", 600);
    g_fontFamily   = add(makeShared<CStringValue>("plugin:hyprdecor:font_family", "Title fontconfig family", "sans-serif"));
#ifndef LERP_NATIVE
    g_widthCap     = addCap("plugin:hyprdecor:width_cap", "Initial floating width as a share of the work area", 0.7F);
    g_heightCap    = addCap("plugin:hyprdecor:height_cap", "Initial floating height as a share of the work area", 0.8F);
#endif
    g_minimize     = addMs("plugin:hyprdecor:minimize_duration", "Genie minimize/restore duration in ms", 373);
    g_exposure     = addMs("plugin:hyprdecor:minimize_exposure", "Genie motion blur exposure in ms", 22);
    g_move         = addMs("plugin:hyprdecor:move_duration", "Window geometry transition duration in ms", 479);
    g_close        = addMs("plugin:hyprdecor:close_duration", "Window close duration in ms", 180);
    g_motion.value = add(makeShared<CStringValue>("plugin:hyprdecor:move_curve", "Window geometry curve: x1 y1 x2 y2", "0.25 0.1 0.25 1"));

    g_bar = addColor("plugin:hyprdecor:bar_color", "The system's title bar, where the application's colour cannot be told", 0xFFFFFFFF);
    // Option names must be string literals (ConfigValue stores the pointer).
    constexpr std::array<std::array<const char*, 1 + BUTTONS>, 2> NAMES = {{
        {"plugin:hyprdecor:light_text", "plugin:hyprdecor:light_close", "plugin:hyprdecor:light_minimize", "plugin:hyprdecor:light_zoom"},
        {"plugin:hyprdecor:dark_text", "plugin:hyprdecor:dark_close", "plugin:hyprdecor:dark_minimize", "plugin:hyprdecor:dark_zoom"},
    }};
    static constexpr std::array<uint64_t, BUTTONS> TRAFFIC_LIGHTS = {0xFFFF4D61, 0xFFFFC72E, 0xFF2AD845};
    for (int ink = 0; ink < 2; ++ink) {
        g_inks[ink].text = addColor(NAMES[ink][0], "The title on a bar of this lightness", 0xFF808080);
        for (int i = 0; i < BUTTONS; ++i)
            g_inks[ink].buttons[i] = addColor(NAMES[ink][1 + i], "A button on a bar of this lightness", TRAFFIC_LIGHTS[i]);
    }

    g_hover   = addMs("plugin:hyprdecor:hover_duration", "How long a pointer wash takes, in ms", 120);
    g_fade    = addMs("plugin:hyprdecor:fade_duration", "How long a fade or a colour change takes, in ms", 180);
    g_rollOut = addMs("plugin:hyprdecor:roll_out_duration", "How long a title bar takes to roll out of its window's top edge, in ms", 200);
    g_rollIn  = addMs("plugin:hyprdecor:roll_in_duration", "How long a title bar takes to roll back into its window's top edge, in ms", 138);
    g_dwell   = addMs("plugin:hyprdecor:dwell", "How long the pointer rests at a tiled or fullscreen window's top edge before its bar comes out, in ms", 225);
    g_linger  = addMs("plugin:hyprdecor:linger", "How long a tiled window's bar stays once the pointer is off it, in ms", 250);
    g_standard.value =
        add(makeShared<CStringValue>("plugin:hyprdecor:curve", "The curve fades, colour changes and a bar rolling in are eased on: x1 y1 x2 y2", "0.45 0 0.55 1"));
    g_emphasized.value = add(makeShared<CStringValue>("plugin:hyprdecor:roll_curve", "The curve a bar rolls out on: x1 y1 x2 y2", "0.33 1 0.68 1"));
}

void Style::reloaded() {
    for (auto* curve : {&g_standard, &g_emphasized, &g_motion}) {
        curve->added.clear();
        addCurve(*curve);
    }
    restyle();
}

void Style::restyle() {
    addCurve(g_motion);
    addCurve(g_standard);
    const auto set = [](const char* name, const SP<CIntValue>& ms, const char* curve, const std::string& style = "") {
        const auto values = ::Config::animationTree()->getAnimationPropertyConfig(name)->pValues.lock();
        ::Config::animationTree()->setConfigForNode(name, (!values || values->internalEnabled) && ms->value() > 0,
            std::max(0.1F, ms->value() / 100.F), curve, style);
    };
    set("windowsMove", g_move, g_motion.name);
    // 100% popin fades windows in/out without changing geometry.
    set("windowsIn", g_fade, g_standard.name, "popin 100%");
    set("fadeIn", g_fade, g_standard.name);
    set("windowsOut", g_close, g_standard.name, "popin 100%");
    set("fadeOut", g_close, g_standard.name);
}

bool Style::motionEnabled() {
    static auto enabled = CConfigValue<::Config::INTEGER>("animations:enabled");
    return *enabled && g_minimize->value() > 0 && minimize()->internalEnabled;
}

bool Style::isLight(const CHyprColor& color) {
    return luminance(color) > 0.179;
}

Style::SInk Style::inkOn(const CHyprColor& bar) {
    const auto& src = g_inks[isLight(bar) ? 0 : 1];
    SInk        ink{.text = color(src.text), .buttons = {}};
    for (int i = 0; i < BUTTONS; ++i)
        ink.buttons[i] = color(src.buttons[i]);
    return ink;
}

Style::Buttons Style::buttons() { return g_buttons->value() == 1 ? Buttons::FLAT : Buttons::LIQUID; }

SP<Style::Config> Style::minimize() { return config(g_minimizeConfig, g_minimize, g_standard, "windowsMove"); }
SP<Style::Config> Style::hover() { return config(g_hoverConfig, g_hover, g_standard); }
SP<Style::Config> Style::fade() { return config(g_fadeConfig, g_fade, g_standard); }
SP<Style::Config> Style::rollOut() { return config(g_rollOutConfig, g_rollOut, g_emphasized); }
SP<Style::Config> Style::rollIn() { return config(g_rollInConfig, g_rollIn, g_standard); }

CHyprColor   Style::system() { return color(g_bar); }
int          Style::minimizeExposure() { return g_exposure->value(); }
int          Style::dwell() { return g_dwell->value(); }
int          Style::linger() { return g_linger->value(); }
double       Style::height() { return g_height->value(); }
bool         Style::bars() { return g_bars->value(); }
bool         Style::always() { return g_always->value(); }
double       Style::button() { return g_button->value(); }
double       Style::glyphScale() { return g_glyphScale->value(); }
double       Style::gap() { return g_gap->value(); }
double       Style::inset() { return g_inset->value(); }
bool         Style::buttonsRight() { return g_buttonsRight->value(); }
double       Style::edge() { return g_edge->value(); }
#ifndef LERP_NATIVE
Vector2D     Style::sizeCap() { return {g_widthCap->value(), g_heightCap->value()}; }
#endif
Style::SFont Style::font() { return {g_fontFamily->value(), sc<int>(g_fontPoints->value()), sc<int>(g_fontWeight->value())}; }
