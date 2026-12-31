#pragma once

#include "renderer.h"
#include <set>


struct AppNameLess
{
    bool operator()(const std::wstring& a, const std::wstring& b) const
    {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};
using AppNames = std::set<std::wstring, AppNameLess>;

struct Settings
{
    LightParams light{};
    static constexpr int minBrightness = 10;
    static constexpr int maxBrightness = 200;
    static constexpr int brightnessStep = 10;
    int brightness = 100;
    size_t preset = 0;
    bool paused = false;
    bool audio = true;
    bool motion = true;
    bool ripple = true;
    AppNames excluded;

    void Load(HKEY root = HKEY_CURRENT_USER);
    bool Save(HKEY root = HKEY_CURRENT_USER) const;
};

bool StartupEnabled(HKEY root = HKEY_CURRENT_USER);
bool SetStartup(bool enable, HKEY root = HKEY_CURRENT_USER);
bool TestSettings();
AppNames ListedApps(const AppNames& excluded);

class AppFilter
{
public:
    bool Blocked(const AppNames& excluded);
private:
    DWORD lastPid = 0;
    ULONGLONG refresh = 0;
    std::wstring name;
};
