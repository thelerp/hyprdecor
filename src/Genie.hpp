#pragma once

#include "Style.hpp"
#include <hyprland/src/helpers/AnimatedVariable.hpp>
#include <hyprland/src/render/Framebuffer.hpp>

namespace Render { class CRenderContext; }

// A bounded presentation of one live window. Layout, focus, mode and input
// remain Hyprland's; the only retained content is this transition's snapshot.
class CGenie {
  public:
    // A snapshot may be supplied (the compositor's own minimize ghost, taken
    // while the window was still shown); otherwise one is rendered now.
    static UP<CGenie> capture(PHLWINDOW window, const CBox& target, float from, SP<Render::IFramebuffer> snapshot = nullptr);
    ~CGenie();
    void toward(bool minimized);
    void close();
    void paint(Render::CRenderContext& ctx) const;
    bool finished() const;
    bool valid() const;
    bool sameDestination(PHLWINDOW window) const;
    PHLMONITOR monitor() const;
    void damage();
    static void releaseMonitor(PHLMONITOR monitor);
    static void clearPass();

  private:
    CGenie(PHLWINDOW window, const CBox& target, SP<Render::IFramebuffer> snapshot, float from);
    CBox currentBounds() const;

    PHLWINDOWREF m_window;
    PHLMONITORREF m_monitor;
    PHLWORKSPACEREF m_workspace;
    CBox m_source, m_frame, m_target, m_windowBox, m_lastDamaged;
    SP<Render::IFramebuffer> m_snapshot, m_blur;
    SP<Style::Config> m_config;
    PHLANIMVAR<float> m_progress;
    float m_from = 0.F;
    bool m_closing = false, m_private = false;
};
