#pragma once

#include <windows.h>
#include <functional>
#include "settings.h"

enum class AppAction
{
    BrightnessUp,
    BrightnessDown,
    BrightnessChanged,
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
    ToggleAudio,
    ToggleMotion,
    ToggleRipple,
    ExclusionsChanged,
    RestoreDefaults,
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

    void BindSettings(Settings& settings) { m_settings = &settings; }
    void ClearClicks() { m_clicks = {}; }
    void SetBlocked(bool blocked) { m_blocked = blocked; if (blocked) ClearClicks(); }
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
    Settings* m_settings = nullptr;
    bool m_blocked = false;
};
