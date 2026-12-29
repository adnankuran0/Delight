#pragma once

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <string>
#include <algorithm>
#include <cmath>

#include <chrono>
#include <atomic>
#include <thread>

// 20 ms trailing asymmetric Hann window, updated every 2 ms. No lookahead.
// Track kick fundamentals through 250 Hz and use 300 Hz as a guard band.
struct BassVisualizer
{
    static constexpr int size = 120;
    static constexpr int bins = 6;
    struct Stereo { float l = 0, r = 0; };
    struct Kernel
    {
        float cosine[bins][size], sine[bins][size];
        Kernel()
        {
            for (int i = 0; i < size; ++i)
            {
                const float phase = 6.2831853f * i / size;
                const float window = 2 * (1 - std::cos(phase)) / size *
                                     (0.10f + 1.80f * i / size);
                for (int b = 0; b < bins; ++b)
                {
                    cosine[b][i] = window * std::cos((b+1)*phase);
                    sine[b][i] = window * std::sin((b+1)*phase);
                }
            }
        }
    };
    Stereo ring[size]{}, sum{}, filtered{};
    int count = 0, pos = 0;
    float floor[bins]{}, recent[bins]{};

    float bassPeak = 0, visual = 0;
    float envelope = 0, sustained = 0;

    void FollowBass(const float* energy, float rise)
    {
        const auto bodyEnergy = [](const float* band) {
            return band[0] + 0.80f*band[1] + 0.72f*band[2] + 0.64f*band[3] + 0.30f*band[4];
        };
        const float bass = bodyEnergy(energy);
        const float backing = bodyEnergy(floor);
        const float weight = bass / (bass + 0.85f*energy[5] + 0.0008f);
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
        const float presence = std::clamp((bass / (rms + 0.0001f) - 0.42f) * 1.8f, 0.0f, 1.0f);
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
        float energy[bins], flux[bins];
        for (int b = 0; b < bins; ++b)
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
        const float rise = flux[0]*0.45f + flux[1] + flux[2]*0.95f +
                           flux[3]*0.95f + flux[4]*0.65f;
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

    bool Connect(HANDLE packet)
    {
        if (!initialized)
        {
            if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return false;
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
        const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                            AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        return SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 2000000,
                                           0, &format, nullptr)) &&
               SUCCEEDED(client->GetService(IID_PPV_ARGS(&capture))) &&
               SUCCEEDED(client->SetEventHandle(packet)) &&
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

    struct Levels { float pulse, bass; };

    Levels Update(HANDLE packet)
    {
        const auto now = GetTickCount64();
        if (now < retry) return {};
        if (((!capture || now >= checkDevice) && !Connect(packet)) || !Read())
        {
            Close();
            devices.Reset();
            retry = now + 2000;
            return {};
        }
        if (now >= checkDevice) checkDevice = now + 2000;
        const auto time = Clock::now();
        // Fade when playback stops without sending silent frames.
        const float gap = std::chrono::duration<float>(time - lastPacket).count();
        const float decay = std::exp(-std::max(0.0f, gap - 0.025f) / 0.040f);
        // Sustained bass still counts as activity after the visual adapts.
        return {detector.visual * decay, detector.envelope * decay};
    }
};

// The worker owns the COM objects for their entire lifetime. The render
// thread reads only the latest envelope and waits for an onset when idle.
class AudioWorker
{
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE packet = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE onset = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread worker;
    std::atomic<float> pulse{0.f};
    std::atomic<bool> connected{false}, playing{false};

    void Run()
    {
        AudioPulse audio;
        HANDLE events[] = {stop, packet};
        for (;;)
        {
            const auto levels = audio.Update(packet);
            connected.store(audio.Active());
            pulse.store(levels.pulse);
            const bool active = levels.bass >= 0.03f;
            if (!playing.exchange(active) && active) SetEvent(onset);
            // A stopped stream may send no silent packets. Keep decaying
            // the envelope, then wait longer for playback or a device change.
            const DWORD timeout = levels.bass > 0.001f ? 10 : 500;
            const DWORD result = WaitForMultipleObjects(2, events, FALSE, timeout);
            if (result != WAIT_OBJECT_0 + 1 && result != WAIT_TIMEOUT) break;
        }
    }

public:
    bool Playing() const { return playing.load(); }

    ~AudioWorker()
    {
        Close();
        if (onset) CloseHandle(onset);
        if (packet) CloseHandle(packet);
        if (stop) CloseHandle(stop);
    }

    void Start()
    {
        if (worker.joinable() || !stop || !packet || !onset) return;
        ResetEvent(stop);
        worker = std::thread(&AudioWorker::Run, this);
    }

    void Close()
    {
        if (!worker.joinable()) return;
        SetEvent(stop);
        worker.join();
        ResetEvent(onset);
        ResetEvent(packet);
        pulse.store(0.f);
        playing.store(false);
        connected.store(false);
    }

    bool Active() const { return connected.load(); }
    float Pulse() const { return pulse.load(); }

    void WaitForInput(DWORD timeout) const
    {
        MsgWaitForMultipleObjectsEx(worker.joinable() ? 1 : 0, &onset, timeout,
                                    QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
};