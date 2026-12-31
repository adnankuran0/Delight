#include "overlay_window.h"
#include "desktop_capture.h"
#include "audio_pulse.h"
#include "kick_detector_test.h"
#include "renderer.h"

#include <windows.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <memory>
#include <vector>

namespace
{
    bool FullscreenForeground()
    {
        HWND hwnd = GetForegroundWindow();
        if (!hwnd || hwnd == GetShellWindow() || hwnd == GetDesktopWindow() ||
            IsIconic(hwnd) || !IsWindowVisible(hwnd)) return false;
        wchar_t name[64]{};
        GetClassNameW(hwnd, name, 64);
        if (!wcscmp(name, L"WorkerW") || !wcscmp(name, L"Progman") ||
            !wcscmp(name, L"Shell_TrayWnd")) return false;
        MONITORINFO info{sizeof(info)};
        RECT client{};
        POINT origin{};
        if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info) ||
            !GetClientRect(hwnd, &client) || !ClientToScreen(hwnd, &origin)) return false;
        OffsetRect(&client, origin.x, origin.y);
        const auto& r = info.rcMonitor;
        return client.left <= r.left && client.top <= r.top &&
               client.right >= r.right && client.bottom >= r.bottom;
    }

    struct IdleFade
    {
        POINT cursor{};
        ULONGLONG activity = 0, sampleAt = 0, lastTick = 0;
        float opacity = 1.0f;
        bool fullscreen = false;

        void Update(ULONGLONG now, POINT pt, bool full, bool changed)
        {
            if (!lastTick || cursor.x != pt.x || cursor.y != pt.y || changed || fullscreen)
                activity = now;
            cursor = pt;
            fullscreen = full;
            const bool sleep = full || now - activity >= 10000;
            const float elapsed = lastTick ? static_cast<float>(now - lastTick) : 0.f;
            lastTick = now;
            opacity = std::clamp(opacity + elapsed / (sleep ? -1500.f : 350.f), 0.f, 1.f);
        }


    };

    bool TestIdleFade()
    {
        IdleFade fade;
        POINT pt{};
        fade.Update(100, pt, false, false);
        fade.Update(10099, pt, false, false);
        if (fade.opacity != 1.f) return false;
        fade.Update(10849, pt, false, false);
        if (fade.opacity != 0.5f) return false;
        fade.Update(11599, pt, false, false);
        if (fade.opacity != 0.f) return false;
        fade.Update(11949, pt, false, true);
        if (fade.opacity != 1.f) return false;
        fade.Update(21948, pt, false, false);
        if (fade.opacity != 1.f) return false;
        fade.Update(23448, pt, false, false);
        if (fade.opacity != 0.f) return false;
        ++pt.x;
        fade.Update(23798, pt, false, false);
        if (fade.opacity != 1.f) return false;
        fade.Update(25298, pt, true, true);
        ++pt.x;
        fade.Update(25648, pt, true, true);
        if (fade.opacity != 0.f) return false;
        fade.Update(25998, pt, false, false);
        return fade.opacity == 1.f;
    }

    struct LightMotion
    {
        using Clock = std::chrono::steady_clock;
        Clock::time_point last{};
        float x = 0, y = 0, vx = 0, vy = 0;

        void Update(float& cx, float& cy, float& radius)
        {
            const auto now = Clock::now();
            const float dt = std::chrono::duration<float>(now - last).count();
            last = now;
            if (dt > 0.15f)
            {
                x = cx;
                y = cy;
                vx = vy = 0;
                return;
            }

            // Exact critically damped spring step for a fixed target over this frame.
            constexpr float omega = 48.0f;
            const float decay = std::exp(-omega * dt);
            auto follow = [&](float& position, float& velocity, float target)
            {
                const float offset = position - target;
                const float impulse = (velocity + omega * offset) * dt;
                position = target + (offset + impulse) * decay;
                velocity = (velocity - omega * impulse) * decay;
            };
            follow(x, vx, cx);
            follow(y, vy, cy);
            cx = x;
            cy = y;

            // Spring velocity smooths cursor sampling noise and decays at rest.
            const float speed = std::hypot(vx, vy);
            radius *= 1.0f - 0.45f * std::clamp((speed - 200.0f) / 1800.0f, 0.0f, 1.0f);
        }
    };

    void WriteOutputLine(const std::string& text)
    {
        std::string line = text + "\r\n";
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut && hOut != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            if (WriteFile(hOut, line.data(), static_cast<DWORD>(line.size()), &written, nullptr))
            {
                return;
            }
        }
        OutputDebugStringA(line.c_str());
    }

    struct Display
    {
        OverlayWindow window;
        Renderer renderer;
        DesktopCapture capture;
        RECT bounds{};
        std::chrono::nanoseconds period{16666667};
    };
    using Displays = std::vector<std::unique_ptr<Display>>;

    Display* DisplayAt(const Displays& displays, POINT pt)
    {
        for (const auto& display : displays)
            if (PtInRect(&display->bounds, pt)) return display.get();
        return nullptr;
    }

    void SelectDisplay(Display*& active, Display* next, LightMotion& motion)
    {
        if (next == active) return;
        if (active) ShowWindow(active->window.GetHwnd(), SW_HIDE);
        active = next;
        motion = {};
    }

    bool TestDisplayRouting(const Displays& displays)
    {
        Display* active = nullptr;
        LightMotion motion;
        for (const auto& display : displays)
        {
            const RECT& rect = display->bounds;
            for (POINT pt : {POINT{rect.left, rect.top}, POINT{rect.right - 1, rect.bottom - 1}})
            {
                SelectDisplay(active, DisplayAt(displays, pt), motion);
                if (active != display.get()) return false;
                ShowWindow(active->window.GetHwnd(), SW_SHOWNOACTIVATE);
                for (const auto& other : displays)
                    if (!!IsWindowVisible(other->window.GetHwnd()) != (other.get() == active))
                        return false;
            }
        }
        SelectDisplay(active, nullptr, motion);
        return !displays.empty();
    }

    std::string AdapterName(IDXGIAdapter1* adapter)
    {
        DXGI_ADAPTER_DESC1 desc{};
        char name[512]{};
        if (FAILED(adapter->GetDesc1(&desc))) return "unknown";
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
        return name;
    }

    bool BuildDisplays(HINSTANCE instance, Displays& displays, bool testTransfer = false)
    {
        using Microsoft::WRL::ComPtr;
        displays.clear();
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

        ComPtr<IDXGIFactory6> factory6;
        ComPtr<IDXGIAdapter1> preferred;
        DXGI_ADAPTER_DESC1 high{};
        if (SUCCEEDED(factory.As(&factory6)) &&
            SUCCEEDED(factory6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(&preferred))) &&
            (FAILED(preferred->GetDesc1(&high)) || (high.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)))
            preferred.Reset();

        bool complete = true;
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT a = 0; SUCCEEDED(factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf())); ++a)
        {
            ComPtr<IDXGIOutput> output;
            for (UINT i = 0; SUCCEEDED(adapter->EnumOutputs(i, output.ReleaseAndGetAddressOf())); ++i)
            {
                DXGI_OUTPUT_DESC desc{};
                if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop) continue;
                DXGI_ADAPTER_DESC1 local{};
                const bool remote = preferred && SUCCEEDED(adapter->GetDesc1(&local)) &&
                    (local.AdapterLuid.LowPart != high.AdapterLuid.LowPart ||
                     local.AdapterLuid.HighPart != high.AdapterLuid.HighPart);
                const auto before = displays.size();
                for (int attempt = 0; attempt <= (remote && !testTransfer ? 1 : 0); ++attempt)
                {
                    const bool transfer = testTransfer || (remote && attempt == 0);
                    auto renderAdapter = remote && transfer ? preferred.Get() : adapter.Get();
                    auto display = std::make_unique<Display>();
                    auto& renderer = display->renderer;
                    auto& capture = display->capture;
                    auto& window = display->window;
                    const RECT rect = desc.DesktopCoordinates;
                    DEVMODEW mode{};
                    mode.dmSize = sizeof(mode);
                    if (EnumDisplaySettingsW(desc.DeviceName, ENUM_CURRENT_SETTINGS, &mode) &&
                        mode.dmDisplayFrequency > 1)
                        display->period = std::chrono::nanoseconds(1000000000LL / mode.dmDisplayFrequency);
                    std::string error;
                    if (!renderer.CreateDevice(renderAdapter) ||
                        !capture.Initialize(output.Get(), renderer.GetDevice(), renderer.GetContext(), transfer ? adapter.Get() : nullptr) ||
                        !window.Create(instance, rect, {}) ||
                        !renderer.InitializeSwapChainAndDComp(window.GetHwnd(), rect.right - rect.left, rect.bottom - rect.top) ||
                        !renderer.LoadShaders(&error))
                    {
                        WriteOutputLine("displayInit=FAIL adapter=" + std::to_string(a) +
                                        " output=" + std::to_string(i) + " " + error);
                        continue;
                    }
                    display->bounds = rect;
                    displays.push_back(std::move(display));
                    WriteOutputLine("captureGPU=" + AdapterName(adapter.Get()) +
                                    " renderGPU=" + AdapterName(renderAdapter) +
                                    " transfer=" + (transfer ? "yes" : "no"));
                    break;
                }
                if (displays.size() == before) complete = false;
            }
        }
        return complete && !displays.empty();
    }

    bool TestDisplay(Display& display, LightParams params)
    {
        auto& renderer = display.renderer;
        auto& capture = display.capture;
        auto& window = display.window;
        const RECT monitorRect = display.bounds;
        const UINT monitorW = monitorRect.right - monitorRect.left;
        const UINT monitorH = monitorRect.bottom - monitorRect.top;
        params.rotation = capture.Rotation();
        ShowWindow(window.GetHwnd(), SW_SHOWNOACTIVATE);
        for (int i = 0; i < 15 && !capture.HasFrame(); ++i)
        {
            capture.AcquireFrame(100);
        }

        POINT pt = {};
        float cx = static_cast<float>(monitorW) * 0.5f;
        float cy = static_cast<float>(monitorH) * 0.5f;
        if (GetCursorPos(&pt) && PtInRect(&monitorRect, pt))
        {
            cx = static_cast<float>(pt.x - monitorRect.left);
            cy = static_cast<float>(pt.y - monitorRect.top);
        }

        const int framesToRender = 23;
        for (int i = 0; i < framesToRender; ++i)
        {
            capture.AcquireFrame(0);
            params.adaptiveColor = i < framesToRender - 2;
            // Exercise three overlapping ripples and return to normal lighting.
            const float progress = static_cast<float>(i) / (framesToRender - 1);
            renderer.RenderFrame(capture.GetSRV(), cx, cy, capture.HasFrame(), params,
                                 ClickRipples{{ { cx, cy, progress },
                                                { cx + 32, cy, progress, 0, 0.60f },
                                                { cx, cy + 32, progress } }});
        }

        char rectBuf[128];
        std::snprintf(rectBuf, sizeof(rectBuf), "monitorRect=%ld,%ld,%ld,%ld (%ux%u)",
                      monitorRect.left, monitorRect.top, monitorRect.right, monitorRect.bottom,
                      monitorW, monitorH);

        WriteOutputLine(rectBuf);
        WriteOutputLine(std::string("excludeFromCapture=") + (window.IsExcludedFromCapture() ? "OK" : "FAIL"));
        WriteOutputLine("d3d11=OK");
        WriteOutputLine(std::string("dcomp=") + (renderer.IsDCompReady() ? "OK" : "FAIL"));
        WriteOutputLine(std::string("shaders=") + (renderer.AreShadersReady() ? "OK" : "FAIL"));
        WriteOutputLine(std::string("captureFrame=") + (capture.HasFrame() ? "OK" : "TIMEOUT"));
        WriteOutputLine("renderedFrames=" + std::to_string(framesToRender));

        const bool allOk = window.IsExcludedFromCapture() &&
                           renderer.IsDCompReady() &&
                           renderer.AreShadersReady() &&
                           capture.HasFrame();
        ShowWindow(window.GetHwnd(), SW_HIDE);
        return allOk;
    }

    bool HasSelfTestFlag(LPWSTR lpCmdLine)
    {
        return lpCmdLine && (wcsstr(lpCmdLine, L"--self-test") != nullptr);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR lpCmdLine, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    if (lpCmdLine && wcsstr(lpCmdLine, L"--settings-test"))
    {
        const bool ok = TestSettings();
        WriteOutputLine(ok ? "settings=OK" : "settings=FAIL");
        return ok ? 0 : 13;
    }
    const bool selfTest = HasSelfTestFlag(lpCmdLine);

    if (lpCmdLine && wcsstr(lpCmdLine, L"--audio-test"))
    {
        const bool detected = TestBassVisualizer(WriteOutputLine);
        AudioWorker audio;
        audio.Start();
        for (int i = 0; i < 200 && !audio.Active(); ++i) Sleep(10);
        WriteOutputLine(audio.Active() ? "loopback=OK" : "loopback=FAIL");
        if (!audio.Active() || !detected) return 11;
        audio.Close();
        return audio.Active() ? 12 : 0;
    }

    Displays displays;
    Display* active = nullptr;
    size_t presetCount = 0;
    const LightingPreset* presets = GetLightingPresets(presetCount);
    Settings settings;
    if (!selfTest) settings.Load();
    auto& params = settings.light;
    auto& presetIndex = settings.preset;
    auto& paused = settings.paused;
    AppFilter appFilter;
    ULONGLONG retryAt = 0;

    OverlayWindow window;
    window.BindSettings(settings);
    bool redraw = true;
    auto onAction = [&](AppAction action)
    {
        redraw = true;
        switch (action)
        {
        case AppAction::TogglePause:
            paused = !paused;
            window.ClearClicks();
            break;

        case AppAction::BrightnessUp:
            settings.brightness = std::min(Settings::maxBrightness, settings.brightness + Settings::brightnessStep);
            break;
        case AppAction::BrightnessDown:
            settings.brightness = std::max(Settings::minBrightness, settings.brightness - Settings::brightnessStep);
            break;
        case AppAction::BrightnessChanged:
            break;
        case AppAction::ToggleAudio:
            settings.audio = !settings.audio;
            break;
        case AppAction::ToggleMotion:
            settings.motion = !settings.motion;
            break;
        case AppAction::ToggleRipple:
            settings.ripple = !settings.ripple;
            window.ClearClicks();
            break;
        case AppAction::ExclusionsChanged:
            break;
        case AppAction::RestoreDefaults:
            if (MessageBoxExW(nullptr, L"Restore all settings, clear excluded apps and turn off Start with Windows?",
                            L"Restore Defaults", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_TOPMOST, 0x0409) != IDYES)
                return;
            if (!SetStartup(false))
            {
                MessageBoxExW(nullptr, L"Could not turn off startup. Settings were left unchanged.", L"Delight", MB_ICONERROR, 0x0409);
                return;
            }
            settings = {};
            presets[0].Apply(params);
            window.ClearClicks();
            break;

        case AppAction::CyclePreset:
        {
            presetIndex = (presetIndex + 1) % presetCount;
            presets[presetIndex].Apply(params);
            break;
        }

        case AppAction::ToggleInvertHeight:
            params.invertHeight = !params.invertHeight;
            break;

        case AppAction::ToggleAdaptiveColor:
            params.adaptiveColor = !params.adaptiveColor;
            break;

        case AppAction::ToggleShadows:
            params.shadowsEnabled = !params.shadowsEnabled;
            break;

        case AppAction::ReloadShader:
            for (auto& display : displays) display->renderer.LoadShaders(nullptr);
            return;

        case AppAction::RadiusUp:
            params.radius = std::min(600.0f, params.radius + 30.0f);
            break;

        case AppAction::RadiusDown:
            params.radius = std::max(100.0f, params.radius - 30.0f);
            break;

        case AppAction::StrengthUp:
            params.normalStrength = std::min(8.0f, params.normalStrength + 0.5f);
            break;

        case AppAction::StrengthDown:
            params.normalStrength = std::max(0.5f, params.normalStrength - 0.5f);
            break;

        case AppAction::ShadowUp:
            params.shadowStrength = std::min(1.0f, params.shadowStrength + 0.1f);
            break;

        case AppAction::ShadowDown:
            params.shadowStrength = std::max(0.1f, params.shadowStrength - 0.1f);
            break;

        case AppAction::LightHeightUp:
            params.lightHeight = std::min(500.0f, params.lightHeight + 35.0f);
            break;

        case AppAction::LightHeightDown:
            params.lightHeight = std::max(60.0f, params.lightHeight - 35.0f);
            break;

        case AppAction::Exit:
            PostMessageW(window.GetHwnd(), WM_CLOSE, 0, 0);
            return;
        }
        if (!selfTest && !settings.Save())
            MessageBoxExW(nullptr, L"Could not save your settings.", L"Delight", MB_ICONERROR, 0x0409);
    };

    // A single hidden owner keeps hotkeys, raw input and tray state across display changes.
    if (!window.Create(hInstance, RECT{0, 0, 1, 1}, onAction)) return 3;
    const bool complete = BuildDisplays(hInstance, displays,
        selfTest && wcsstr(lpCmdLine, L"--self-test-transfer"));
    if (selfTest)
    {
        WriteOutputLine("displays=" + std::to_string(displays.size()));
        bool ok = complete && TestIdleFade();
        for (auto& display : displays)
            ok = TestDisplay(*display, params) && ok;
        const bool routing = TestDisplayRouting(displays);
        WriteOutputLine(std::string("displayRouting=") + (routing ? "OK" : "FAIL"));
        return ok && routing ? 0 : 10;
    }
    if (displays.empty())
    {
        MessageBoxExW(nullptr, L"Could not start desktop capture on any display.", L"Delight", MB_ICONERROR, 0x0409);
        return 2;
    }

    window.AddTrayIcon();
    window.RegisterHotkeys();

    IdleFade idle;
    AudioWorker audio;
    LightMotion motion;
    using Clock = std::chrono::steady_clock;
    auto deadline = Clock::now();
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    ULONGLONG animateUntil = 0;
    ULONGLONG refreshAt = 0;
    MSG msg = {};
    bool running = true;
    while (running)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (!running)
        {
            break;
        }

        if (window.TakeDisplayChange() || (retryAt && GetTickCount64() >= retryAt))
        {
            active = nullptr;
            motion = {};
            BuildDisplays(hInstance, displays);
            retryAt = displays.empty() ? GetTickCount64() + 1000 : 0;
        }

        POINT pt{};
        const bool blocked = appFilter.Blocked(settings.excluded);
        window.SetBlocked(blocked);
        const bool tracking = !paused && !blocked && GetCursorPos(&pt);
        Display* next = tracking ? DisplayAt(displays, pt) : nullptr;
        if (next != active)
        {
            redraw = true;
            const bool sleeping = idle.opacity == 0.f;
            idle = {};
            if (sleeping) idle.opacity = 0.f;
        }
        SelectDisplay(active, next, motion);
        if (tracking && !active && !retryAt)
            retryAt = GetTickCount64() + 1500;
        if (!active)
        {
            audio.Close();
            if (blocked)
                for (auto& display : displays) display->capture.Suspend();
            if (paused) WaitMessage();
            else if (blocked) MsgWaitForMultipleObjects(0, nullptr, FALSE, 80, QS_ALLINPUT);
            else Sleep(16);
            continue;
        }

        auto& capture = active->capture;
        const RECT& monitorRect = active->bounds;
        const auto now = GetTickCount64();
        const auto frameStart = Clock::now();
        const bool full = FullscreenForeground();
        const bool moved = pt.x != idle.cursor.x || pt.y != idle.cursor.y;
        const auto ripples = window.GetRipples(monitorRect);
        const bool wave = std::any_of(ripples.begin(), ripples.end(),
            [](const ClickRipple& ripple) { return ripple.progress < 1.f; });
        if (!full && settings.audio) audio.Start();
        else audio.Close();
        const float pulse = audio.Pulse();
        const bool music = audio.Playing();
        const bool waking = moved || redraw || wave || music || (idle.fullscreen && !full);

        // Keep spring, color interpolation and the tail of each pulse smooth.
        if (waking) animateUntil = now + 650;
        if (pulse > 0.003f) animateUntil = std::max(animateUntil, now + 100);
        const bool settled = !full && !idle.fullscreen && idle.opacity == 1.f &&
                             now >= animateUntil && now - idle.activity < 10000;
        if (settled && now < refreshAt)
        {
            audio.WaitForInput(6);
            continue;
        }
        const bool probe = !waking && !full && now >= idle.sampleAt;
        const bool acquire = !full && (idle.opacity > 0.f || probe || waking);
        const auto result = acquire ? capture.AcquireFrame(capture.HasFrame() ? 0 : 16)
                                    : CaptureResult::Timeout;
        if (result == CaptureResult::AccessLost || result == CaptureResult::Error)
        {
            ShowWindow(active->window.GetHwnd(), SW_HIDE);
            motion = {};
            if (!retryAt) retryAt = GetTickCount64() + 500;
            Sleep(16);
            continue;
        }
        if (probe) idle.sampleAt = now + 250;
        const bool changed = probe && capture.ScreenChanged();
        // Keep live desktop content at vsync even with a stationary pointer.
        if (changed) animateUntil = now + 400;
        idle.Update(now, pt, full, waking || changed);
        redraw = false;
        refreshAt = now + 32;
        if (settled && result == CaptureResult::Timeout && capture.HasFrame())
            continue;
        if (idle.opacity == 0.f || (full && !capture.HasFrame()))
        {
            if (IsWindowVisible(active->window.GetHwnd()))
                ShowWindow(active->window.GetHwnd(), SW_HIDE);
            if (full)
            {
                idle.opacity = 0.f;
                for (auto& display : displays) display->capture.Suspend();
            }
            motion = {};
            audio.WaitForInput(full ? 200 : 80);
            continue;
        }

        LightParams frameParams = params;
        frameParams.effectOpacity *= idle.opacity * idle.opacity * (3.f - 2.f * idle.opacity);
        frameParams.rotation = capture.Rotation();
        const float brightness = (settings.brightness / 100.f) * (1.0f - 0.82f * pulse);
        frameParams.diffuseStrength *= brightness;
        frameParams.specStrength *= brightness;
        float cx = static_cast<float>(pt.x - monitorRect.left);
        float cy = static_cast<float>(pt.y - monitorRect.top);
        if (settings.motion)
            motion.Update(cx, cy, frameParams.radius);
        else
            motion = {};

        active->renderer.RenderFrame(capture.GetSRV(), cx, cy, capture.HasFrame(),
                                     frameParams, ripples);
        if (capture.HasFrame() && !IsWindowVisible(active->window.GetHwnd()))
            ShowWindow(active->window.GetHwnd(), SW_SHOWNOACTIVATE);

        // Present can return immediately on composition swap chains. Pace to
        // this monitor, counting time already spent rendering and waiting.
        const auto period = active->period;
        if (deadline + period <= frameStart || deadline > frameStart + period)
            deadline = frameStart;
        deadline += period;
        const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - Clock::now());
        if (left.count() >= 100)
        {
            LARGE_INTEGER due{};
            due.QuadPart = -(left.count() / 100);
            if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, INFINITE);
            else
                Sleep(static_cast<DWORD>((left.count() + 999999) / 1000000));
        }
    }
    if (timer) CloseHandle(timer);

    return 0;
}
