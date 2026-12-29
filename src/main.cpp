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

    Renderer renderer;
    const bool d3dOk = renderer.CreateDevice();
    if (!d3dOk)
    {
        if (selfTest)
        {
            WriteOutputLine("d3d11=FAIL");
        }
        else
        {
            MessageBoxW(nullptr, L"Direct3D 11 cihazı oluşturulamadı.", L"Delight", MB_ICONERROR);
        }
        return 1;
    }

    DesktopCapture capture;
    if (!capture.Initialize(renderer.GetDevice(), renderer.GetContext()))
    {
        if (selfTest)
        {
            WriteOutputLine("d3d11=OK");
            WriteOutputLine("captureInit=FAIL");
        }
        else
        {
            MessageBoxW(nullptr, L"DXGI Desktop Duplication başlatılamadı.", L"Delight", MB_ICONERROR);
        }
        return 2;
    }

    const RECT monitorRect = capture.GetMonitorRect();
    const UINT monitorW = static_cast<UINT>(monitorRect.right - monitorRect.left);
    const UINT monitorH = static_cast<UINT>(monitorRect.bottom - monitorRect.top);

    size_t presetCount = 0;
    const LightingPreset* presets = GetLightingPresets(presetCount);
    size_t presetIndex = 0;
    LightParams params = presets[0].params;
    bool paused = false;
    bool clearedWhilePaused = false;

    OverlayWindow window;
    auto onAction = [&](AppAction action)
    {
        switch (action)
        {
        case AppAction::TogglePause:
            paused = !paused;
            clearedWhilePaused = false;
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
            renderer.LoadShaders(nullptr);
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

    if (!window.Create(hInstance, monitorRect, onAction))
    {
        if (selfTest)
        {
            WriteOutputLine("window=FAIL");
        }
        return 3;
    }

    const bool dcompOk = renderer.InitializeSwapChainAndDComp(window.GetHwnd(), monitorW, monitorH);
    if (!dcompOk)
    {
        if (selfTest)
        {
            WriteOutputLine("dcomp=FAIL");
        }
        return 4;
    }

    std::string shaderError;
    const bool shadersOk = renderer.LoadShaders(&shaderError);
    if (!shadersOk)
    {
        if (selfTest)
        {
            WriteOutputLine("shaders=FAIL " + shaderError);
        }
        else
        {
            MessageBoxA(nullptr, shaderError.c_str(), "Delight Shader Error", MB_ICONERROR);
        }
        return 5;
    }

    if (selfTest)
    {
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
        WriteOutputLine(std::string("d3d11=") + (d3dOk ? "OK" : "FAIL"));
        WriteOutputLine(std::string("dcomp=") + (renderer.IsDCompReady() ? "OK" : "FAIL"));
        WriteOutputLine(std::string("shaders=") + (renderer.AreShadersReady() ? "OK" : "FAIL"));
        WriteOutputLine(std::string("captureFrame=") + (capture.HasFrame() ? "OK" : "TIMEOUT"));
        WriteOutputLine("renderedFrames=" + std::to_string(framesToRender));

        const bool allOk = window.IsExcludedFromCapture() &&
                           d3dOk &&
                           renderer.IsDCompReady() &&
                           renderer.AreShadersReady() &&
                           capture.HasFrame();
        return allOk ? 0 : 10;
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

        if (paused)
        {
            if (!clearedWhilePaused)
            {
                renderer.RenderFrame(nullptr, 0.0f, 0.0f, false, params);
                clearedWhilePaused = true;
            }
            motion = {};
            audio.Close();
            WaitMessage();
            continue;
        }

        capture.AcquireFrame(capture.HasFrame() ? 0 : 100);

        POINT pt = {};
        LightParams frameParams = params;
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
        bool cursorOnMonitor = false;
        float cx = 0.0f;
        float cy = 0.0f;
        if (GetCursorPos(&pt) && PtInRect(&monitorRect, pt))
        {
            cursorOnMonitor = true;
            cx = static_cast<float>(pt.x - monitorRect.left);
            cy = static_cast<float>(pt.y - monitorRect.top);
        }

        if (cursorOnMonitor && window.MotionEnabled())
        {
            motion.Update(cx, cy, frameParams.radius);
        }
        else
        {
            motion = {};
        }

        renderer.RenderFrame(
            capture.GetSRV(),
            cx,
            cy,
            cursorOnMonitor && capture.HasFrame(),
            frameParams, window.GetRipples()
        );
    }

    return 0;
}
