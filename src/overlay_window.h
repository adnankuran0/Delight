#pragma once

#include <windows.h>
#include <functional>

enum class AppAction
{
    TogglePause,
    CyclePreset,
    ToggleInvertHeight,
    ToggleShadows,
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
    void SetShadowsState(bool enabled);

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
    bool m_paused = false;
    bool m_inverted = false;
    bool m_shadowsEnabled = true;
};
