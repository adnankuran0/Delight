#include "settings.h"
#include <cmath>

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
    RegCloseKey(key);
    return ok;
}
