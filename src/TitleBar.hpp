#pragma once

#define WLR_USE_UNSTABLE

#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/decorations/IHyprWindowDecoration.hpp>
#include <hyprland/src/render/Texture.hpp>
#include <hyprland/src/helpers/AnimatedVariable.hpp>
#include <hyprland/src/helpers/signal/Signal.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopTimer.hpp>

#include <chrono>
#include <optional>
#include <unordered_map>
#include <vector>

class CTitleBar : public IHyprWindowDecoration {
  public:
    explicit CTitleBar(PHLWINDOW window);

    static bool wanted(PHLWINDOW window);
    enum eDecorationMode : int {
        MODE_X11          = -1,
        MODE_NO_PROTOCOL  = -2,
        MODE_NOT_TOPLEVEL = -3,
        MODE_NO_OBJECT    = -4, // client draws its own frame
    };
    static int  decorationMode(PHLWINDOW window);
    static bool hiddenFor(PHLWINDOW window);
    static bool forcedFor(PHLWINDOW window);

    SDecorationPositioningInfo getPositioningInfo() override;
    void                       onPositioningReply(const SDecorationPositioningReply& reply) override;
    void                       draw(Render::CRenderContext& ctx, PHLMONITOR monitor, float const& a, const Render::SWindowRenderPresentation& presentation) override;
    eDecorationType            getDecorationType() override;
    void                       updateWindow(PHLWINDOW window) override;
    void                       damageEntire() override;
    bool                       onInputOnDeco(const eInputType type, const Vector2D& pos, std::any data) override;
    eDecorationLayer           getDecorationLayer() override;
    uint64_t                   getDecorationFlags() override;
    std::string                getDisplayName() override;

    static CTitleBar* of(PHLWINDOW window);

    bool above() const;
    bool onBar(const Vector2D& pos) const;
    bool revealsAt(const Vector2D& pos) const;
    int  buttonAt(const Vector2D& pos) const;
    void reposition();
    void keepOnScreen();
    void placeUnderGrab(const Vector2D& pointer);
    void animate();
    bool overFullscreen(PHLMONITOR monitor) const;
    void paint(Render::CRenderContext& ctx, PHLMONITOR monitor, float alpha, const Render::SWindowRenderPresentation& presentation);
    void resample();
    void retry();

  private:
    PHLWINDOWREF         m_window;
    bool                 m_above       = false;
    uint64_t             m_lastClickMs = 0;
    Vector2D             m_lastClickPos;

    PHLANIMVAR<float>      m_roll, m_reveal, m_hover, m_focus;
    PHLANIMVAR<CHyprColor> m_color;

    std::optional<CHyprColor>             m_appColor;
    bool                                  m_sampleDue = true;
    std::chrono::steady_clock::time_point m_created   = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_sampled;
    std::vector<CHyprSignalListener>      m_commits;

    SP<Render::ITexture> m_title;
    std::string          m_titleKey;

    bool decorated() const;
    bool goesAbove() const;
    bool shown() const;
    CBox windowBox() const;
    CBox barBox() const;
    CBox edgeBox() const;
    CBox buttonBox(int button) const;
    void act(int button);
    void sample(bool opening);
    void listen();
    void drawGlyph(Render::CRenderContext& ctx, int button, const CBox& box, const CBox& clip, const CHyprColor& color, float alpha);
};

struct SState {
    PHLWINDOWREF hovered;
    bool         overButtons = false;
    PHLWINDOWREF revealed, waiting;
    Vector2D     pointer;
    int          armed = -1;
    PHLWINDOWREF dragging;
    Vector2D     grab;
    PHLWINDOWREF active;
    std::vector<uint32_t> held;

    SP<CEventLoopTimer> dwell, linger, resample;

    // Track every decorated window, including closing ones still fading out, so
    // plugin unload removes every decoration before our vtable disappears.
    std::vector<PHLWINDOWREF> decorated;

    std::vector<std::string> hiddenFor;
    std::vector<std::string> forcedFor;
    std::unordered_map<std::string, SP<Render::ITexture>> glyphs;
    std::vector<CHyprSignalListener> listeners;

    void hover(PHLWINDOW window, bool overButtons);
    void reveal(PHLWINDOW window);
};

namespace Pointer {
    void init();
    void exit();
    void move(const Vector2D& pos, Event::SCallbackInfo& info);
    void button(const IPointer::SButtonEvent& e);
    void modeChanged(PHLWINDOW window, bool floated);
}

inline HANDLE     PHANDLE = nullptr;
inline UP<SState> g_state;
