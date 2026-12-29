#include "overlay_window.h"
#include "desktop_capture.h"
#include "audio_pulse.h"
#include "kick_detector_test.h"
#include "renderer.h"

#include <windows.h>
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

    bool BuildDisplays(HINSTANCE instance, Displays& displays)
    {
        using Microsoft::WRL::ComPtr;
        displays.clear();
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

        bool complete = true;
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT a = 0; SUCCEEDED(factory->EnumAdapters1(a, adapter.ReleaseAndGetAddressOf())); ++a)
        {
            ComPtr<IDXGIOutput> output;
            for (UINT i = 0; SUCCEEDED(adapter->EnumOutputs(i, output.ReleaseAndGetAddressOf())); ++i)
            {
                DXGI_OUTPUT_DESC desc{};
                if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop) continue;
                auto display = std::make_unique<Display>();
                auto& renderer = display->renderer;
                auto& capture = display->capture;
                auto& window = display->window;
                const RECT rect = desc.DesktopCoordinates;
                std::string error;
                if (!renderer.CreateDevice(adapter.Get()) ||
                    !capture.Initialize(output.Get(), renderer.GetDevice(), renderer.GetContext()) ||
                    !window.Create(instance, rect, {}) ||
                    !renderer.InitializeSwapChainAndDComp(window.GetHwnd(), rect.right - rect.left, rect.bottom - rect.top) ||
                    !renderer.LoadShaders(&error))
                {
                    WriteOutputLine("displayInit=FAIL adapter=" + std::to_string(a) +
                                    " output=" + std::to_string(i) + " " + error);
                    complete = false;
                    continue;
                }
                display->bounds = rect;
                displays.push_back(std::move(display));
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

    const bool selfTest = HasSelfTestFlag(lpCmdLine);

    if (lpCmdLine && wcsstr(lpCmdLine, L"--audio-test"))
    {
        const bool detected = TestBassVisualizer(WriteOutputLine);
        AudioPulse audio;
        for (int i = 0; i < 20; ++i)
        {
            audio.Update();
            Sleep(10);
        }
        WriteOutputLine(audio.Active() ? "loopback=OK" : "loopback=FAIL");
        if (!audio.Active() || !detected) return 11;
        audio.Close();
        return audio.Active() ? 12 : 0;
    }

    Displays displays;
    Display* active = nullptr;
    size_t presetCount = 0;
    const LightingPreset* presets = GetLightingPresets(presetCount);
    size_t presetIndex = 0;
    LightParams params = presets[0].params;
    bool paused = false;
    ULONGLONG retryAt = 0;

    OverlayWindow window;
    auto onAction = [&](AppAction action)
    {
        switch (action)
        {
        case AppAction::TogglePause:
            paused = !paused;
            window.SetPausedState(paused);
            break;

        case AppAction::CyclePreset:
        {
            const bool keepInvert = params.invertHeight;
            const bool keepColor = params.adaptiveColor;
            const bool keepShadows = params.shadowsEnabled;
            presetIndex = (presetIndex + 1) % presetCount;
            params = presets[presetIndex].params;
            params.invertHeight = keepInvert;
            params.shadowsEnabled = keepShadows;
            params.adaptiveColor = keepColor;
            break;
        }

        case AppAction::ToggleInvertHeight:
            params.invertHeight = !params.invertHeight;
            window.SetInvertState(params.invertHeight);
            break;

        case AppAction::ToggleAdaptiveColor:
            params.adaptiveColor = !params.adaptiveColor;
            window.SetAdaptiveColor(params.adaptiveColor);
            break;

        case AppAction::ToggleShadows:
            params.shadowsEnabled = !params.shadowsEnabled;
            window.SetShadowsState(params.shadowsEnabled);
            break;

        case AppAction::ReloadShader:
            for (auto& display : displays) display->renderer.LoadShaders(nullptr);
            break;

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
            break;
        }
    };

    // A single hidden owner keeps hotkeys, raw input and tray state across display changes.
    if (!window.Create(hInstance, RECT{0, 0, 1, 1}, onAction)) return 3;
    const bool complete = BuildDisplays(hInstance, displays);
    if (selfTest)
    {
        WriteOutputLine("displays=" + std::to_string(displays.size()));
        bool ok = complete;
        for (auto& display : displays)
            ok = TestDisplay(*display, params) && ok;
        const bool routing = TestDisplayRouting(displays);
        WriteOutputLine(std::string("displayRouting=") + (routing ? "OK" : "FAIL"));
        return ok && routing ? 0 : 10;
    }
    if (displays.empty())
    {
        MessageBoxW(nullptr, L"Hiçbir ekran için masaüstü yakalama başlatılamadı.", L"Delight", MB_ICONERROR);
        return 2;
    }

    window.AddTrayIcon();
    window.RegisterHotkeys();

    AudioPulse audio;
    LightMotion motion;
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
        const bool tracking = !paused && GetCursorPos(&pt);
        Display* next = tracking ? DisplayAt(displays, pt) : nullptr;
        SelectDisplay(active, next, motion);
        if (tracking && !active && !retryAt)
            retryAt = GetTickCount64() + 1500;
        if (!active)
        {
            audio.Close();
            if (paused) WaitMessage();
            else Sleep(16);
            continue;
        }

        auto& capture = active->capture;
        const RECT& monitorRect = active->bounds;
        const auto result = capture.AcquireFrame(capture.HasFrame() ? 0 : 16);
        if (result == CaptureResult::AccessLost || result == CaptureResult::Error)
        {
            ShowWindow(active->window.GetHwnd(), SW_HIDE);
            motion = {};
            if (!retryAt) retryAt = GetTickCount64() + 500;
            Sleep(16);
            continue;
        }
        LightParams frameParams = params;
        frameParams.rotation = capture.Rotation();
        if (window.AudioEnabled())
        {
            const float pulse = audio.Update();
            const float brightness = 1.0f - 0.82f * pulse;
            frameParams.diffuseStrength *= brightness;
            frameParams.specStrength *= brightness;
        }
        else if (audio.Active())
        {
            audio.Close();
        }
        float cx = static_cast<float>(pt.x - monitorRect.left);
        float cy = static_cast<float>(pt.y - monitorRect.top);
        if (window.MotionEnabled())
            motion.Update(cx, cy, frameParams.radius);
        else
            motion = {};

        active->renderer.RenderFrame(capture.GetSRV(), cx, cy, capture.HasFrame(),
                                     frameParams, window.GetRipples(monitorRect));
        if (capture.HasFrame() && !IsWindowVisible(active->window.GetHwnd()))
            ShowWindow(active->window.GetHwnd(), SW_SHOWNOACTIVATE);
    }

    return 0;
}
