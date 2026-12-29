#pragma once

#include "audio_pulse.h"

inline bool TestBassVisualizer(void (*WriteOutputLine)(const std::string&))
{
    auto follow = [WriteOutputLine](float hz)
    {
        BassVisualizer detector;
        float first = 0, second = 0, held = 0, quiet = 0;
        for (int i = 0; i < 36000; ++i)
        {
            // Two attacks 70 ms apart, then a sustained note, volume drop and silence.
            const float gain = i < 1440 ? 0.5f : i < 3360 ? 0.0f :
                               i < 14400 ? 0.45f : i < 24000 ? 0.1f : 0.0f;
            const float x = gain * std::sin(6.2831853f * hz * i / 48000);
            detector.Sample(x, x);
            if (i < 1920) first = std::max(first, detector.visual);
            if (i >= 3360 && i < 5280) second = std::max(second, detector.visual);
            if (i == 14399) held = detector.visual;
            if (i == 23999) quiet = detector.visual;
        }
        WriteOutputLine("visual Hz=" + std::to_string(hz) + " first=" + std::to_string(first) +
            " second=" + std::to_string(second) + " held=" + std::to_string(held) +
            " quiet=" + std::to_string(quiet) + " silence=" + std::to_string(detector.visual));
        if (hz > 500) return first < 0.03f && second < 0.03f && held < 0.03f;
        return first > 0.65f && second > 0.55f && held < 0.16f &&
               quiet < 0.06f && detector.visual < 0.01f;
    };
    auto sustainedBass = [WriteOutputLine](float hz)
    {
        BassVisualizer detector;
        float held = 0, kick = 0;
        for (int i = 0; i < 52800; ++i)
        {
            const float t = i / 48000.0f;
            float x = 0.32f * std::sin(6.2831853f * hz * t);
            if (i >= 48000)
                x += 0.55f * std::sin(6.2831853f * 95 * (t-1)) * std::exp(-28*(t-1));
            detector.Sample(x, x);
            if (i >= 36000 && i < 48000) held = std::max(held, detector.visual);
            if (i >= 48000) kick = std::max(kick, detector.visual);
        }
        WriteOutputLine("steady Hz=" + std::to_string(hz) + " held=" + std::to_string(held) +
                        " kick=" + std::to_string(kick));
        return held < 0.08f && kick > 0.4f;
    };
    const bool steadyOk = sustainedBass(35) && sustainedBass(60) && sustainedBass(80) &&
                          sustainedBass(160) && sustainedBass(200);
    const bool visualOk = steadyOk && follow(60) && follow(1000);
    // A steady sub, loud midrange and offbeat hats compete with the kick.
    auto mixed = [WriteOutputLine](float gain, float hz = 56.f)
    {
        BassVisualizer detector;
        float attack = 0, rest = 0;
        int crossings = 0, totalDelay = 0;
        bool crossed = false;
        for (int i = 0; i < 96000; ++i)
        {
            const float time = i / 48000.0f;
            const int phase = i % 12000;
            const float t = phase / 48000.0f;
            const float kick = gain * std::exp(-t * 25) *
                std::sin(6.2831853f * (hz*t + 1.4f*(1-std::exp(-95*t))));
            const float bed = 0.22f * std::sin(6.2831853f * 41*time) +
                0.28f * std::sin(6.2831853f * 390*time) +
                0.22f * std::sin(6.2831853f * 6000*time) * std::exp(-std::abs(t-0.125f)*180);
            detector.Sample(bed + kick, bed + kick);
            if (phase == 0) crossed = false;
            if (i >= 12000 && !crossed && detector.visual >= 0.25f)
            {
                crossed = true;
                ++crossings;
                totalDelay += phase;
            }
            if (i >= 12000 && phase == 1440) attack += detector.visual;
            if (i >= 12000 && phase == 11040) rest += detector.visual;
        }
        if (crossings) WriteOutputLine("visual 25% meanMs=" + std::to_string(totalDelay/(48.0f*crossings)));
        WriteOutputLine("Hz=" + std::to_string(hz) + " hits=" + std::to_string(crossings) + " attack=" + std::to_string(attack/7) + " rest=" + std::to_string(rest/7));

        const bool contrast = gain > 0 ? attack - rest > 1.4f : std::abs(attack - rest) < 0.35f;
        return crossings == (gain > 0 ? 7 : 0) && contrast;
    };
    const bool strongMix = mixed(0.26f);
    const bool quietMix = mixed(0.15f);
    const bool noKick = mixed(0);
    bool upperOk = true;
    for (float hz : {120.f, 160.f, 200.f})
        upperOk &= mixed(0.15f, hz);
    return visualOk && strongMix && quietMix && noKick && upperOk;
}
