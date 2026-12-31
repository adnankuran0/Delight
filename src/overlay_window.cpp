#include "overlay_window.h"
#include "resource.h"
#include <shellapi.h>

namespace
{
    constexpr wchar_t kWindowClassName[] = L"DelightOverlayWindowClass";
    constexpr UINT kTrayIconId = 1;
    constexpr UINT kTrayMessage = WM_APP + 1;

    constexpr UINT kMenuTogglePause = 1001;
    constexpr UINT kMenuCyclePreset = 1002;
    constexpr UINT kMenuInvertHeight = 1003;
    constexpr UINT kMenuReloadShader = 1004;
    constexpr UINT kMenuExit = 1005;
    constexpr UINT kMenuToggleShadows = 1006;

    constexpr UINT kMenuColor = 1009;
    constexpr UINT kBrightnessBase = 1200;
    constexpr int kHotkeyBrighter = 18;
    constexpr int kHotkeyDimmer = 19;
    constexpr int kHotkeyColor = 17;
    constexpr UINT kMenuStartup = 1012;
    constexpr UINT kMenuReset = 1013;
    constexpr UINT kFirstApp = 2000;
    constexpr UINT kMenuAudio = 1011;
    constexpr UINT kMenuMotion = 1008;
    constexpr UINT kMenuRipple = 1007;
    constexpr int kHotkeyRipple = 15;
    constexpr int kHotkeyQuit = 1;
    constexpr int kHotkeyPause = 2;
    constexpr int kHotkeyPreset = 3;
    constexpr int kHotkeyInvert = 4;
    constexpr int kHotkeyReload = 5;
    constexpr int kHotkeyRadiusUp = 6;
    constexpr int kHotkeyRadiusDown = 7;
    constexpr int kHotkeyStrengthUp = 8;
    constexpr int kHotkeyStrengthDown = 9;
    constexpr int kHotkeyShadows = 10;
    constexpr int kHotkeyShadowUp = 11;
    constexpr int kHotkeyShadowDown = 12;
    constexpr int kHotkeyLightZUp = 13;
    constexpr int kHotkeyLightZDown = 14;
}

OverlayWindow::~OverlayWindow()
{
    Destroy();
}

bool OverlayWindow::Create(HINSTANCE hInstance, const RECT& monitorRect, ActionCallback onAction)
{
    m_hInstance = hInstance;
    m_onAction = std::move(onAction);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &OverlayWindow::WndProcStatic;
    wc.hInstance = hInstance;
    wc.lpszClassName = kWindowClassName;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_DELIGHT_ICON));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInstance,
        MAKEINTRESOURCEW(IDI_DELIGHT_ICON),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR
    ));

    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }

    const int width = monitorRect.right - monitorRect.left;
    const int height = monitorRect.bottom - monitorRect.top;

    // Note: Do NOT call SetLayeredWindowAttributes when using WS_EX_NOREDIRECTIONBITMAP.
    const DWORD exStyle = WS_EX_TOPMOST |
                          WS_EX_LAYERED |
                          WS_EX_TRANSPARENT |
                          WS_EX_NOACTIVATE |
                          WS_EX_TOOLWINDOW |
                          WS_EX_NOREDIRECTIONBITMAP;

    m_hwnd = CreateWindowExW(
        exStyle,
        kWindowClassName,
        L"Delight Overlay",
        WS_POPUP,
        monitorRect.left,
        monitorRect.top,
        width,
        height,
        nullptr,
        nullptr,
        hInstance,
        this
    );

    if (!m_hwnd)
    {
        return false;
    }

    // Prevent self-capture feedback loop from IDXGIOutputDuplication.
    m_excludedFromCapture = (SetWindowDisplayAffinity(m_hwnd, WDA_EXCLUDEFROMCAPTURE) != FALSE);

    // The input owner stays hidden. Show each display only when it is active.
    return true;
}

void OverlayWindow::Destroy()
{
    UnregisterHotkeys();
    RemoveTrayIcon();

    if (m_trayIcon)
    {
        DestroyIcon(m_trayIcon);
        m_trayIcon = nullptr;
    }

    if (m_hwnd)
    {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

bool OverlayWindow::AddTrayIcon()
{
    if (!m_hwnd || m_trayIconAdded)
    {
        return m_trayIconAdded;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = kTrayMessage;
    m_trayIcon = static_cast<HICON>(LoadImageW(
        m_hInstance,
        MAKEINTRESOURCEW(IDI_DELIGHT_ICON),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR
    ));
    nid.hIcon = m_trayIcon ? m_trayIcon : LoadIconW(m_hInstance, MAKEINTRESOURCEW(IDI_DELIGHT_ICON));
    lstrcpynW(nid.szTip, L"Delight - Desktop Lighting", ARRAYSIZE(nid.szTip));

    m_trayIconAdded = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    return m_trayIconAdded;
}

void OverlayWindow::RemoveTrayIcon()
{
    if (!m_hwnd || !m_trayIconAdded)
    {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    m_trayIconAdded = false;
}

bool OverlayWindow::RegisterHotkeys()
{
    if (!m_hwnd || m_hotkeysRegistered)
    {
        return m_hotkeysRegistered;
    }

    const UINT mods = MOD_CONTROL | MOD_ALT;
    RegisterHotKey(m_hwnd, kHotkeyQuit, mods, 'Q');
    RegisterHotKey(m_hwnd, kHotkeyPause, mods, 'P');
    RegisterHotKey(m_hwnd, kHotkeyPreset, mods, 'M');
    RegisterHotKey(m_hwnd, kHotkeyInvert, mods, 'I');
    RegisterHotKey(m_hwnd, kHotkeyReload, mods, 'R');
    RegisterHotKey(m_hwnd, kHotkeyRadiusUp, mods, VK_UP);
    RegisterHotKey(m_hwnd, kHotkeyRadiusDown, mods, VK_DOWN);
    RegisterHotKey(m_hwnd, kHotkeyStrengthUp, mods, VK_RIGHT);
    RegisterHotKey(m_hwnd, kHotkeyStrengthDown, mods, VK_LEFT);
    RegisterHotKey(m_hwnd, kHotkeyBrighter, mods, VK_OEM_PLUS);
    RegisterHotKey(m_hwnd, kHotkeyDimmer, mods, VK_OEM_MINUS);
    RegisterHotKey(m_hwnd, kHotkeyColor, mods | MOD_NOREPEAT, 'C');
    RegisterHotKey(m_hwnd, kHotkeyRipple, mods, 'F');
    RegisterHotKey(m_hwnd, kHotkeyShadows, mods, 'S');
    RegisterHotKey(m_hwnd, kHotkeyShadowUp, mods, VK_PRIOR);
    RegisterHotKey(m_hwnd, kHotkeyShadowDown, mods, VK_NEXT);
    RegisterHotKey(m_hwnd, kHotkeyLightZUp, mods, VK_HOME);
    RegisterHotKey(m_hwnd, kHotkeyLightZDown, mods, VK_END);

    m_hotkeysRegistered = true;
    return true;
}

void OverlayWindow::UnregisterHotkeys()
{
    if (!m_hwnd || !m_hotkeysRegistered)
    {
        return;
    }

    UnregisterHotKey(m_hwnd, kHotkeyQuit);
    UnregisterHotKey(m_hwnd, kHotkeyPause);
    UnregisterHotKey(m_hwnd, kHotkeyPreset);
    UnregisterHotKey(m_hwnd, kHotkeyInvert);
    UnregisterHotKey(m_hwnd, kHotkeyReload);
    UnregisterHotKey(m_hwnd, kHotkeyRadiusUp);
    UnregisterHotKey(m_hwnd, kHotkeyRadiusDown);
    UnregisterHotKey(m_hwnd, kHotkeyStrengthUp);
    UnregisterHotKey(m_hwnd, kHotkeyStrengthDown);
    UnregisterHotKey(m_hwnd, kHotkeyBrighter);
    UnregisterHotKey(m_hwnd, kHotkeyDimmer);
    UnregisterHotKey(m_hwnd, kHotkeyColor);
    UnregisterHotKey(m_hwnd, kHotkeyRipple);
    UnregisterHotKey(m_hwnd, kHotkeyShadows);
    UnregisterHotKey(m_hwnd, kHotkeyShadowUp);
    UnregisterHotKey(m_hwnd, kHotkeyShadowDown);
    UnregisterHotKey(m_hwnd, kHotkeyLightZUp);
    UnregisterHotKey(m_hwnd, kHotkeyLightZDown);

    m_hotkeysRegistered = false;
}

ClickRipples OverlayWindow::GetRipples(const RECT& bounds) const
{
    constexpr ULONGLONG fullDurationMs = 1200;
    const auto now = GetTickCount64();
    ClickRipples ripples{};
    for (size_t i = 0; i < m_clicks.size(); ++i)
    {
        const auto& click = m_clicks[i];
        const float scale = click.rightButton ? 0.60f : 1.0f;
        const auto durationMs = static_cast<ULONGLONG>(fullDurationMs * scale);
        const auto elapsed = now - click.time;
        if (click.time && elapsed < durationMs && PtInRect(&bounds, click.position))
        {
            ripples[i] = { static_cast<float>(click.position.x - bounds.left), static_cast<float>(click.position.y - bounds.top),
                           static_cast<float>(elapsed) / durationMs, static_cast<unsigned int>(click.time), scale };
        }
    }
    return ripples;
}

void OverlayWindow::ShowTrayMenu()
{
    if (!m_settings) return;
    auto& settings = *m_settings;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    auto item = [&](UINT id, const wchar_t* label, bool checked = false) {
        AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0), id, label);
    };
    item(kMenuTogglePause, settings.paused ? L"Resume\tCtrl+Alt+P" : L"Pause\tCtrl+Alt+P");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    size_t count;
    auto presets = GetLightingPresets(count);
    auto preset = std::wstring(L"Cycle Preset (") + presets[settings.preset].name + L")\tCtrl+Alt+M";
    item(kMenuCyclePreset, preset.c_str());
    if (HMENU levels = CreatePopupMenu())
    {
        for (int value = Settings::minBrightness; value <= Settings::maxBrightness; value += Settings::brightnessStep)
        {
            auto label = std::to_wstring(value) + (value == 100 ? L"% (Default)" : L"%");
            AppendMenuW(levels, MF_STRING | (settings.brightness == value ? MF_CHECKED : 0),
                        kBrightnessBase + value, label.c_str());
        }
        auto title = L"Brightness (" + std::to_wstring(settings.brightness) + L"%)";
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(levels), title.c_str());
    }
    item(kMenuColor, L"Adaptive Color\tCtrl+Alt+C", settings.light.adaptiveColor);
    item(kMenuAudio, L"Music Visualizer", settings.audio);
    item(kMenuMotion, L"Motion Response", settings.motion);
    item(kMenuRipple, L"Click Ripples\tCtrl+Alt+F", settings.ripple);
    item(kMenuToggleShadows, L"Shadows\tCtrl+Alt+S", settings.light.shadowsEnabled);
    item(kMenuInvertHeight, L"Invert Height Map\tCtrl+Alt+I", settings.light.invertHeight);
    item(kMenuReloadShader, L"Reload Shader\tCtrl+Alt+R");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    const auto apps = ListedApps(settings.excluded);
    if (HMENU submenu = CreatePopupMenu())
    {
        UINT id = kFirstApp;
        for (const auto& name : apps)
        {
            std::wstring label;
            for (auto c : name)
            {
                if (c == L'&') label += L'&';
                label += c;
            }
            AppendMenuW(submenu, MF_STRING | (settings.excluded.count(name) ? MF_CHECKED : 0),
                        id++, label.c_str());
        }
        if (apps.empty()) AppendMenuW(submenu, MF_GRAYED, 0, L"No open apps");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(submenu), L"Excluded Apps");
    }
    const bool startup = StartupEnabled();
    item(kMenuStartup, L"Start with Windows", startup);
    item(kMenuReset, L"Restore Defaults...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    item(kMenuExit, L"Exit\tCtrl+Alt+Q");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(m_hwnd);
    UINT selected = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
                                   pt.x, pt.y, 0, m_hwnd, nullptr);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (selected >= kBrightnessBase + Settings::minBrightness &&
        selected <= kBrightnessBase + Settings::maxBrightness)
    {
        settings.brightness = selected - kBrightnessBase;
        m_onAction(AppAction::BrightnessChanged);
    }
    else if (selected >= kFirstApp && selected - kFirstApp < apps.size())
    {
        const auto& name = *std::next(apps.begin(), selected - kFirstApp);
        if (!settings.excluded.erase(name)) settings.excluded.insert(name);
        m_onAction(AppAction::ExclusionsChanged);
    }
    else if (selected == kMenuStartup)
    {
        if (!SetStartup(!startup))
            MessageBoxExW(nullptr, L"Could not change the startup setting.", L"Delight", MB_ICONERROR, 0x0409);
    }
    else if (selected) SendMessageW(m_hwnd, WM_COMMAND, selected, 0);
}

LRESULT CALLBACK OverlayWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    OverlayWindow* self = nullptr;
    if (msg == WM_NCCREATE)
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<OverlayWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    else
    {
        self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self)
    {
        return self->WndProc(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT OverlayWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_DISPLAYCHANGE:
        m_displayChanged = true;
        m_clicks = {};
        return 0;
    case WM_CREATE:
    {
        if (!m_onAction) return 0;
        RAWINPUTDEVICE mouse = { 1, 2, RIDEV_INPUTSINK, hwnd };
        if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse)))
            m_settings->ripple = false;
        return 0;
    }
    case WM_INPUT:
    {
        if (m_settings && m_settings->ripple && !m_settings->paused && !m_blocked)
        {
            RAWINPUT input = {};
            UINT size = sizeof(input);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &input,
                                &size, sizeof(RAWINPUTHEADER)) == sizeof(input) &&
                input.header.dwType == RIM_TYPEMOUSE &&
                (input.data.mouse.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN)))
            {
                DWORD pos = GetMessagePos();
                POINT point = { static_cast<short>(LOWORD(pos)), static_cast<short>(HIWORD(pos)) };
                const bool right = (input.data.mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN) != 0;
                m_clicks[m_nextClick] = { point, GetTickCount64(), right };
                m_nextClick = (m_nextClick + 1) % m_clicks.size();
            }
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    case WM_NCHITTEST:
        return HTNOWHERE;

    case WM_HOTKEY:
        if (m_onAction)
        {
            switch (static_cast<int>(wParam))
            {
            case kHotkeyQuit:         m_onAction(AppAction::Exit); break;
            case kHotkeyPause:        m_onAction(AppAction::TogglePause); break;
            case kHotkeyPreset:       m_onAction(AppAction::CyclePreset); break;
            case kHotkeyInvert:       m_onAction(AppAction::ToggleInvertHeight); break;
            case kHotkeyReload:       m_onAction(AppAction::ReloadShader); break;
            case kHotkeyRadiusUp:     m_onAction(AppAction::RadiusUp); break;
            case kHotkeyRadiusDown:   m_onAction(AppAction::RadiusDown); break;
            case kHotkeyStrengthUp:   m_onAction(AppAction::StrengthUp); break;
            case kHotkeyStrengthDown: m_onAction(AppAction::StrengthDown); break;
            case kHotkeyBrighter:     m_onAction(AppAction::BrightnessUp); break;
            case kHotkeyDimmer:       m_onAction(AppAction::BrightnessDown); break;
            case kHotkeyColor:        m_onAction(AppAction::ToggleAdaptiveColor); break;
            case kHotkeyRipple:       m_onAction(AppAction::ToggleRipple); break;
            case kHotkeyShadows:      m_onAction(AppAction::ToggleShadows); break;
            case kHotkeyShadowUp:     m_onAction(AppAction::ShadowUp); break;
            case kHotkeyShadowDown:   m_onAction(AppAction::ShadowDown); break;
            case kHotkeyLightZUp:     m_onAction(AppAction::LightHeightUp); break;
            case kHotkeyLightZDown:   m_onAction(AppAction::LightHeightDown); break;
            default: break;
            }
        }
        return 0;

    case kTrayMessage:
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU)
        {
            ShowTrayMenu();
        }
        return 0;

    case WM_COMMAND:
        if (m_onAction)
        {
            switch (LOWORD(wParam))
            {
            case kMenuTogglePause:  m_onAction(AppAction::TogglePause); break;
            case kMenuCyclePreset:  m_onAction(AppAction::CyclePreset); break;
            case kMenuColor:         m_onAction(AppAction::ToggleAdaptiveColor); break;
            case kMenuAudio:         m_onAction(AppAction::ToggleAudio); break;
            case kMenuMotion:        m_onAction(AppAction::ToggleMotion); break;
            case kMenuRipple:        m_onAction(AppAction::ToggleRipple); break;
            case kMenuToggleShadows: m_onAction(AppAction::ToggleShadows); break;
            case kMenuInvertHeight: m_onAction(AppAction::ToggleInvertHeight); break;
            case kMenuReloadShader: m_onAction(AppAction::ReloadShader); break;
            case kMenuReset:         m_onAction(AppAction::RestoreDefaults); break;
            case kMenuExit:         m_onAction(AppAction::Exit); break;
            default: break;
            }
        }
        return 0;

    case WM_DESTROY:
        RemoveTrayIcon();
        if (m_onAction) PostQuitMessage(0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
