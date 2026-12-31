#pragma once

#include "renderer.h"
struct Settings
{
    LightParams light{};
    size_t preset = 0;
    bool paused = false;
    bool audio = true;
    bool motion = true;
    bool ripple = true;

    void Load(HKEY root = HKEY_CURRENT_USER);
    bool Save(HKEY root = HKEY_CURRENT_USER) const;
};

bool StartupEnabled(HKEY root = HKEY_CURRENT_USER);
bool SetStartup(bool enable, HKEY root = HKEY_CURRENT_USER);
