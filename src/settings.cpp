#include "settings.h"
#include <cmath>
#include <vector>

namespace
{
    constexpr auto preferences = L"Software\\Delight";
    constexpr auto runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

    std::wstring StartupCommand()
    {
        wchar_t path[260];
        DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        if (!length || length + 2 >= ARRAYSIZE(path)) return {};
        return L"\"" + std::wstring(path) + L"\"";
    }

    std::wstring ProcessName(DWORD pid)
    {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return {};
        wchar_t path[32768];
        DWORD size = ARRAYSIZE(path);
        bool ok = QueryFullProcessImageNameW(process, 0, path, &size);
        CloseHandle(process);
        if (!ok) return {};
        auto slash = wcsrchr(path, L'\\');
        return slash ? slash + 1 : path;
    }

    BOOL CALLBACK CollectApp(HWND hwnd, LPARAM data)
    {
        if (!IsWindowVisible(hwnd) || !GetWindowTextLengthW(hwnd) ||
            (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid && pid != GetCurrentProcessId())
        {
            auto name = ProcessName(pid);
            if (!name.empty()) reinterpret_cast<AppNames*>(data)->insert(name);
        }
        return TRUE;
    }
}

AppNames ListedApps(const AppNames& excluded)
{
    AppNames names = excluded;
    EnumWindows(CollectApp, reinterpret_cast<LPARAM>(&names));
    return names;
}

bool AppFilter::Blocked(const AppNames& excluded)
{
    if (excluded.empty()) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const auto now = GetTickCount64();
    if (pid != lastPid || now >= refresh)
    {
        lastPid = pid;
        name = pid ? ProcessName(pid) : L"";
        refresh = now + 2000;
    }
    return excluded.count(name) != 0;
}

bool StartupEnabled(HKEY root)
{
    wchar_t command[260];
    DWORD bytes = sizeof(command);
    return RegGetValueW(root, runKey, L"Delight", RRF_RT_REG_SZ,
                        nullptr, command, &bytes) == ERROR_SUCCESS &&
           command[0] && !_wcsicmp(command, StartupCommand().c_str());
}

bool SetStartup(bool enable, HKEY root)
{
    if (!enable)
        return !StartupEnabled(root) ||
            RegDeleteKeyValueW(root, runKey, L"Delight") == ERROR_SUCCESS;
    auto command = StartupCommand();
    return !command.empty() &&
        RegSetKeyValueW(root, runKey, L"Delight", REG_SZ, command.c_str(),
                        static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

void Settings::Load(HKEY root)
{
    auto read = [root](const wchar_t* key, DWORD fallback) {
        DWORD value = 0, bytes = sizeof(value);
        return RegGetValueW(root, preferences, key, RRF_RT_REG_DWORD,
                            nullptr, &value, &bytes) == ERROR_SUCCESS ? value : fallback;
    };
    auto number = [&](const wchar_t* key, float fallback, float low, float high) {
        float value = read(key, static_cast<DWORD>(std::lround(fallback * 100))) / 100.f;
        return value >= low && value <= high ? value : fallback;
    };
    size_t count;
    auto presets = GetLightingPresets(count);
    const DWORD percent = read(L"Brightness", 100);
    brightness = percent >= minBrightness && percent <= maxBrightness && percent % brightnessStep == 0
        ? static_cast<int>(percent) : 100;
    preset = read(L"Preset", 0);
    if (preset >= count) preset = 0;
    presets[preset].Apply(light);
    light.radius = number(L"Radius", light.radius, 100, 600);
    light.lightHeight = number(L"Height", light.lightHeight, 60, 500);
    light.normalStrength = number(L"Strength", light.normalStrength, 0.5f, 8);
    light.shadowStrength = number(L"ShadowStrength", light.shadowStrength, 0.1f, 1);
    light.invertHeight = read(L"Invert", light.invertHeight) != 0;
    light.adaptiveColor = read(L"AdaptiveColor", light.adaptiveColor) != 0;
    light.shadowsEnabled = read(L"Shadows", light.shadowsEnabled) != 0;
    paused = read(L"Paused", paused) != 0;
    audio = read(L"Audio", audio) != 0;
    motion = read(L"Motion", motion) != 0;
    ripple = read(L"Ripple", ripple) != 0;

    DWORD bytes = 0;
    if (RegGetValueW(root, preferences, L"ExcludedApps", RRF_RT_REG_MULTI_SZ,
                     nullptr, nullptr, &bytes) == ERROR_SUCCESS && bytes <= 1024 * 1024)
    {
        std::vector<wchar_t> names(bytes / sizeof(wchar_t) + 2);
        if (RegGetValueW(root, preferences, L"ExcludedApps", RRF_RT_REG_MULTI_SZ,
                         nullptr, names.data(), &bytes) == ERROR_SUCCESS)
            for (auto p = names.data(); *p; p += wcslen(p) + 1) excluded.insert(p);
    }
}

bool Settings::Save(HKEY root) const
{
    HKEY key;
    if (RegCreateKeyExW(root, preferences, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    bool ok = true;
    auto write = [&](const wchar_t* field, DWORD value) {
        if (RegSetValueExW(key, field, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                           sizeof(value)) != ERROR_SUCCESS) ok = false;
    };
    write(L"Brightness", brightness);
    write(L"Preset", static_cast<DWORD>(preset));
    write(L"Radius", std::lround(light.radius * 100));
    write(L"Height", std::lround(light.lightHeight * 100));
    write(L"Strength", std::lround(light.normalStrength * 100));
    write(L"ShadowStrength", std::lround(light.shadowStrength * 100));
    write(L"Invert", light.invertHeight);
    write(L"AdaptiveColor", light.adaptiveColor);
    write(L"Shadows", light.shadowsEnabled);
    write(L"Paused", paused);
    write(L"Audio", audio);
    write(L"Motion", motion);
    write(L"Ripple", ripple);
    std::wstring names;
    for (const auto& name : excluded)
    {
        names += name;
        names += L'\0';
    }
    if (names.empty()) names += L'\0';
    if (RegSetValueExW(key, L"ExcludedApps", 0, REG_MULTI_SZ,
                       reinterpret_cast<const BYTE*>(names.c_str()),
                       static_cast<DWORD>((names.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS)
        ok = false;
    RegCloseKey(key);
    return ok;
}

bool TestSettings()
{
    // Route all writes, including the Run entry, to a fresh test key.
    const auto path = L"Software\\DelightTest-" + std::to_wstring(GetCurrentProcessId());
    HKEY root;
    DWORD disposition;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS,
                        nullptr, &root, &disposition) != ERROR_SUCCESS) return false;
    if (disposition != REG_CREATED_NEW_KEY)
    {
        RegCloseKey(root);
        return false;
    }
    Settings sample;
    sample.brightness = 160;
    sample.preset = 2;
    sample.paused = true;
    sample.motion = sample.ripple = sample.audio = false;
    sample.light.radius = 320;
    sample.light.normalStrength = 2.5f;
    sample.light.shadowStrength = 0.64f;
    sample.light.lightHeight = 285;
    sample.light.invertHeight = true;
    sample.light.adaptiveColor = sample.light.shadowsEnabled = false;
    sample.excluded = { L"Editor.exe", L"Music & Video.exe" };
    bool ok = sample.Save(root) && !StartupEnabled(root) && SetStartup(true, root) && StartupEnabled(root);
    Settings loaded;
    loaded.Load(root);
    ok = ok && loaded.brightness == 160 && loaded.preset == 2 && loaded.paused && !loaded.motion && !loaded.ripple &&
         !loaded.audio && loaded.light.radius == 320 && loaded.light.normalStrength == 2.5f &&
         loaded.light.shadowStrength == 0.64f && loaded.light.lightHeight == 285 &&
         loaded.light.invertHeight && !loaded.light.adaptiveColor && !loaded.light.shadowsEnabled &&
         loaded.excluded == sample.excluded && loaded.excluded.count(L"EDITOR.EXE");
    ok = ok && SetStartup(false, root) && !StartupEnabled(root) && Settings{}.Save(root);
    Settings reset;
    reset.Load(root);
    ok = ok && reset.excluded.empty() && reset.audio && reset.motion && reset.ripple &&
         reset.brightness == 100 && !reset.paused && reset.preset == 0 && reset.light.radius == LightParams{}.radius;
    RegCloseKey(root);
    return RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str()) == ERROR_SUCCESS && ok;
}
