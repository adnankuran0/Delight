#pragma once

#include <windows.h>
#include <functional>
#include "click_ripple.h"

enum class AppAction
{
    TogglePause,
    CyclePreset,
    ToggleInvertHeight,
    ToggleShadows,
    ToggleAdaptiveColor,
    ReloadShader,
    RadiusUp,
    RadiusDown,
    StrengthUp,
    StrengthDown,
    ShadowUp,
    ShadowDown,
    LightHeightUp,
    LightHeightDown,
    Exit
};

class OverlayWindow
{
public:
    using ActionCallback = std::function<void(AppAction)>;

    OverlayWindow() = default;
    ~OverlayWindow();

    OverlayWindow(const OverlayWindow&) = delete;
    OverlayWindow& operator=(const OverlayWindow&) = delete;

    bool Create(HINSTANCE hInstance, const RECT& monitorRect, ActionCallback onAction);
    void Destroy();

    bool AddTrayIcon();
    void RemoveTrayIcon();

    bool RegisterHotkeys();
    void UnregisterHotkeys();

    void SetPausedState(bool paused);
    void SetInvertState(bool inverted);
    void SetAdaptiveColor(bool enabled) { m_adaptiveColor = enabled; }
    void SetShadowsState(bool enabled);

    bool AudioEnabled() const { return m_audioEnabled; }
    bool MotionEnabled() const { return m_motionEnabled; }
    ClickRipples GetRipples(const RECT& bounds) const;
    bool TakeDisplayChange() { bool changed = m_displayChanged; m_displayChanged = false; return changed; }

    HWND GetHwnd() const { return m_hwnd; }
    bool IsExcludedFromCapture() const { return m_excludedFromCapture; }

private:
    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void ShowTrayMenu();

    HWND m_hwnd = nullptr;
    HINSTANCE m_hInstance = nullptr;
    HICON m_trayIcon = nullptr;
    ActionCallback m_onAction;
    bool m_excludedFromCapture = false;
    bool m_trayIconAdded = false;
    bool m_hotkeysRegistered = false;
    struct Click
    {
        POINT position;
        ULONGLONG time;
        bool rightButton;
    };
    std::array<Click, std::tuple_size_v<ClickRipples>> m_clicks = {};
    size_t m_nextClick = 0;
    bool m_displayChanged = false;
    bool m_audioEnabled = true;
    bool m_motionEnabled = true;
    bool m_rippleEnabled = true;
    bool m_paused = false;
    bool m_inverted = false;
    bool m_adaptiveColor = true;
    bool m_shadowsEnabled = true;
};
