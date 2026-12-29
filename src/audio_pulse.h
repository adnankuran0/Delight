#pragma once

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <string>
#include <algorithm>
#include <cmath>

#include <chrono>

// 20 ms trailing asymmetric Hann window, updated every 2 ms. No lookahead.
// Only the first five DFT bins are needed (50, 100, 150, 200, 250 Hz).
struct BassVisualizer
{
    static constexpr int size = 120;
    struct Stereo { float l = 0, r = 0; };
    struct Kernel
    {
        float cosine[5][size], sine[5][size];
        Kernel()
        {
            for (int i = 0; i < size; ++i)
            {
                const float phase = 6.2831853f * i / size;
                const float window = 2 * (1 - std::cos(phase)) / size *
                                     (0.10f + 1.80f * i / size);
                for (int b = 0; b < 5; ++b)
                {
                    cosine[b][i] = window * std::cos((b+1)*phase);
                    sine[b][i] = window * std::sin((b+1)*phase);
                }
            }
        }
    };
    Stereo ring[size]{}, sum{}, filtered{};
    int count = 0, pos = 0;
    float floor[5]{}, recent[5]{};

    float bassPeak = 0, visual = 0;
    float envelope = 0, sustained = 0;

    void FollowBass(const float* energy, float rise)
    {
        const float bass = energy[0] + 0.80f*energy[1] + 0.24f*energy[2];
        const float backing = floor[0] + 0.80f*floor[1] + 0.24f*floor[2];
        const float weight = bass / (bass + 0.85f*(energy[3]+energy[4]) + 0.0008f);
        const float level = std::max(0.0f, bass - 0.0006f) * weight;

        // Slow gain recovery (~1.5 s) preserves differences between adjacent hits.
        bassPeak = std::max(level, bassPeak * 0.99867f);
        const float reference = std::max(0.012f, bassPeak);
        const float body = level / reference;
        const float accent = std::max(0.0f, level - backing*weight) / reference;
        const float attack = std::min(1.0f, rise*weight / reference);
        // A sharp treble onset leaks into short DFT windows. Check bass
        // against the full window to suppress false accents.
        float power = 0;
        for (const auto& x : ring) power += x.l*x.l + x.r*x.r;
        const float rms = std::sqrt(power / (2 * size));
        const float presence = std::clamp((bass / (rms + 0.0001f) - 0.35f) * 1.6f, 0.0f, 1.0f);
        const float target = presence * std::min(1.0f, 0.28f*body + 0.62f*accent + 1.15f*attack);

        // Attack ~2.5 ms, release ~52 ms, independent of display frame rate.
        envelope += (target - envelope) * (target > envelope ? 0.55f : 0.038f);

        // Follow the valleys between beats. Remove persistent dimming while
        // keeping the original attack and release for isolated hits.
        sustained += (envelope - sustained) * (envelope > sustained ? 0.009f : 0.15f);
        const float base = std::max(0.0f, sustained - 0.025f);
        visual = std::max(0.0f, envelope - base) / (1.0f - base);
    }

    void Sample(float l, float r)
    {
        // Two stages of averaging before decimation from 48 to 6 kHz.
        filtered.l += 0.12f * (l - filtered.l);
        filtered.r += 0.12f * (r - filtered.r);
        sum.l += filtered.l;
        sum.r += filtered.r;
        if (++count < 8) return;
        count = 0;
        ring[pos] = {sum.l / 8, sum.r / 8};
        sum = {};
        pos = (pos + 1) % size;
        if (pos % 12) return;

        static const Kernel kernel;
        float energy[5], flux[5];
        for (int b = 0; b < 5; ++b)
        {
            Stereo re{}, im{};
            int j = pos;
            for (int i = 0; i < size; ++i)
            {
                const auto& x = ring[j];
                re.l += x.l * kernel.cosine[b][i];
                re.r += x.r * kernel.cosine[b][i];
                im.l += x.l * kernel.sine[b][i];
                im.r += x.r * kernel.sine[b][i];
                if (++j == size) j = 0;
            }
            const float magnitude = std::sqrt((re.l*re.l + im.l*im.l + re.r*re.r + im.r*im.r)*0.5f);
            energy[b] = magnitude;
            // Positive spectral flux relative to both recent and sustained energy.
            flux[b] = std::max(0.0f, magnitude - std::max(recent[b], floor[b]));
            recent[b] += 0.20f * (magnitude - recent[b]);
            floor[b] += 0.018f * (magnitude - floor[b]);
        }
        const float rise = flux[0]*0.45f + flux[1] + flux[2]*0.7f;
        FollowBass(energy, rise);

    }
};
class AudioPulse
{
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<IMMDeviceEnumerator> devices;
    Ptr<IAudioClient> client;
    Ptr<IAudioCaptureClient> capture;
    BassVisualizer detector;
    using Clock = std::chrono::steady_clock;
    Clock::time_point lastPacket{};
    ULONGLONG retry = 0, checkDevice = 0;
    std::wstring endpoint;
    bool initialized = false;

    bool Connect()
    {
        if (!initialized)
        {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return false;
            initialized = true;
        }
        if (!devices && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
            CLSCTX_ALL, IID_PPV_ARGS(&devices)))) return false;

        Ptr<IMMDevice> output;
        LPWSTR id = nullptr;
        if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &output)) ||
            FAILED(output->GetId(&id))) return false;
        const bool unchanged = capture && endpoint == id;
        endpoint = id;
        CoTaskMemFree(id);
        if (unchanged) return true;

        Close();
        if (FAILED(output->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
            reinterpret_cast<void**>(client.GetAddressOf())))) return false;

        WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0};
        const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
        return SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 2000000,
                                           0, &format, nullptr)) &&
               SUCCEEDED(client->GetService(IID_PPV_ARGS(&capture))) &&
               SUCCEEDED(client->Start());
    }

    bool Read()
    {
        for (;;)
        {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            HRESULT hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (hr == AUDCLNT_S_BUFFER_EMPTY) return true;
            if (FAILED(hr)) return false;
            // Loopback may stop delivering packets entirely during silence.
            const auto now = Clock::now();
            if ((flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) ||
                now - lastPacket > std::chrono::milliseconds(120))
                detector = {};
            lastPacket = now;
            const auto* samples = reinterpret_cast<const float*>(data);
            for (UINT32 i = 0; i < frames; ++i)
            {
                const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                detector.Sample(silent ? 0 : samples[2*i], silent ? 0 : samples[2*i+1]);
            }
            if (FAILED(capture->ReleaseBuffer(frames))) return false;
        }
    }

public:
    ~AudioPulse()
    {
        Close();
        devices.Reset();
        if (initialized) CoUninitialize();
    }

    void Close()
    {
        capture.Reset();
        if (client) client->Stop();
        client.Reset();
        detector = {};
        retry = 0;
    }

    bool Active() const { return capture != nullptr; }

    float Update()
    {
        const auto now = GetTickCount64();
        if (now < retry) return 0;
        if (((!capture || now >= checkDevice) && !Connect()) || !Read())
        {
            Close();
            devices.Reset();
            retry = now + 2000;
            return 0;
        }
        if (now >= checkDevice) checkDevice = now + 2000;
        const auto time = Clock::now();
        // Fade when playback stops without sending silent frames.
        const float gap = std::chrono::duration<float>(time - lastPacket).count();
        return detector.visual * std::exp(-std::max(0.0f, gap - 0.025f) / 0.040f);
    }
};
