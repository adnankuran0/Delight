#pragma once

#include <array>

struct ClickRipple
{
    float x = 0;
    float y = 0;
    float progress = 1;
    unsigned int generation = 0;
};

using ClickRipples = std::array<ClickRipple, 3>;
