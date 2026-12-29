#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <wrl/client.h>
#include <string>

#include "click_ripple.h"

struct LightParams
{
    float radius = 170.0f;
    float lightHeight = 250.0f;
    float normalStrength = 0.5f;
    float diffuseStrength = 0.34f;
    float specStrength = 1.35f;
    float roughness = 0.22f;
    float ambientLevel = 0.74f;
    float effectOpacity = 0.95f;
    float lightColor[3] = { 0.90f, 0.95f, 1.0f };
    bool invertHeight = false;
    float shadowStrength = 0.74f;
    float shadowLength = 36.0f;
    float shadowSoftness = 1.10f;
    float metallic = 0.32f;
    bool shadowsEnabled = true;
    bool adaptiveColor = true;
    DXGI_MODE_ROTATION rotation = DXGI_MODE_ROTATION_IDENTITY;
};

struct LightingPreset
{
    const wchar_t* name;
    float intensity;
    float color[3];

    void Apply(LightParams& params) const
    {
        constexpr LightParams base{};
        params.diffuseStrength = base.diffuseStrength * intensity;
        params.specStrength = base.specStrength * intensity;
        for (int i = 0; i < 3; ++i)
            params.lightColor[i] = color[i];
    }
};

const LightingPreset* GetLightingPresets(size_t& count);

class Renderer
{
public:
    Renderer() = default;
    ~Renderer() = default;

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool CreateDevice(IDXGIAdapter* adapter);
    bool InitializeSwapChainAndDComp(HWND hwnd, UINT width, UINT height);
    bool LoadShaders(std::string* outError = nullptr);

    void RenderFrame(
        ID3D11ShaderResourceView* desktopSRV,
        float cursorX,
        float cursorY,
        bool active,
        const LightParams& params,
        const ClickRipples& ripples = {}
    );

    ID3D11Device* GetDevice() const { return m_device.Get(); }
    ID3D11DeviceContext* GetContext() const { return m_context.Get(); }
    bool IsDCompReady() const { return m_dcompDevice != nullptr && m_dcompTarget != nullptr; }
    bool AreShadersReady() const
    {
        return m_vsFullscreen != nullptr &&
               m_psExtractBlurH != nullptr &&
               m_psBlurV != nullptr && m_psWave != nullptr && m_psColor != nullptr &&
               m_vs != nullptr &&
               m_ps != nullptr;
    }

private:
    std::wstring ResolveShaderPath() const;

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_rtv;

    Microsoft::WRL::ComPtr<IDCompositionDevice> m_dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionTarget> m_dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> m_dcompVisual;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_tempHeightTex;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_heightTex;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_tempHeightRTV;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_heightRTV;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_tempHeightSRV;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_heightSRV;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsFullscreen;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psExtractBlurH;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psBlurV;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_ps;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cb;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_blendState;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterState;

    struct WaveGrid
    {
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targets[2];
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> views[2];
        UINT generation = 0;
        UINT steps = 0;
    };
    std::array<WaveGrid, std::tuple_size_v<ClickRipples>> m_waves;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psWave;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_waveCB;
    void UpdateWaves(ID3D11ShaderResourceView* desktop, const ClickRipples& ripples);

    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_colorTargets[2];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_colorViews[2];
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psColor;
    UINT m_colorIndex = 0;
    ULONGLONG m_lastColorMs = 0;

    UINT m_width = 0;
    UINT m_height = 0;
};
