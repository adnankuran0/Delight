#include "renderer.h"
#include "embedded_shader.h"
#include <d3dcompiler.h>
#include <cstring>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr UINT kWaveRes = 128;
    struct WaveStep
    {
        float x, y;
        UINT step;
        float padding;
    };

    constexpr UINT kHeightPatchRes = 512;

    struct alignas(16) LightParamsCB
    {
        float screenSize[2];
        float cursorPos[2];
        float patchOrigin[2];
        float patchSize;
        float radius;
        float lightHeight;
        float normalStrength;
        float diffuseStrength;
        float specStrength;
        float roughness;
        float ambientLevel;
        float effectOpacity;
        float invertHeight;
        float lightColor[3];
        float shadowStrength;
        float shadowLength;
        float shadowSoftness;
        float metallic;
        float colorBlend;
        float ripples[3][4];
        UINT rotation;
        UINT padding[3];
    };

    static_assert(sizeof(LightParamsCB) == 160, "LightParamsCB must be 160 bytes");
    static_assert(sizeof(LightParamsCB) % 16 == 0, "LightParamsCB must be 16-byte aligned");

    constexpr LightingPreset kPresets[] = {
        {
            L"Fırçalanmış Metal",
            { 170.0f, 250.0f, 0.5f, 0.34f, 1.35f, 0.22f, 0.74f, 0.95f, { 0.90f, 0.95f, 1.0f }, false, 0.74f, 36.0f, 1.10f, 0.32f, true }
        },
        {
            L"Doğal Satin",
            { 190.0f, 270.0f, 2.2f, 0.38f, 0.75f, 0.36f, 0.72f, 0.95f, { 1.0f, 0.96f, 0.91f }, false, 0.72f, 34.0f, 1.05f, 0.08f, true }
        },
        {
            L"Stüdyo Işık",
            { 230.0f, 200.0f, 3.2f, 0.62f, 1.15f, 0.28f, 0.48f, 0.98f, { 1.0f, 0.90f, 0.76f }, false, 0.85f, 50.0f, 0.95f, 0.14f, true }
        }
    };

    bool CompileShaderEntry(
        const std::wstring& path,
        const char* entry,
        const char* target,
        ComPtr<ID3DBlob>& outBlob,
        std::string* outError)
    {
        UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
        ComPtr<ID3DBlob> errBlob;
        HRESULT hr = E_FAIL;
        if (!path.empty())
        {
            hr = D3DCompileFromFile(
                path.c_str(),
                nullptr,
                D3D_COMPILE_STANDARD_FILE_INCLUDE,
                entry,
                target,
                flags,
                0,
                &outBlob,
                &errBlob
            );
        }
        else
        {
            hr = D3DCompile(
                kEmbeddedShaderSource,
                std::strlen(kEmbeddedShaderSource),
                "embedded_delight.hlsl",
                nullptr,
                nullptr,
                entry,
                target,
                flags,
                0,
                &outBlob,
                &errBlob
            );
        }
        if (FAILED(hr))
        {
            if (outError)
            {
                if (errBlob)
                {
                    outError->assign(static_cast<const char*>(errBlob->GetBufferPointer()),
                                     errBlob->GetBufferSize());
                }
                else
                {
                    *outError = std::string("Failed to compile ") + entry;
                }
            }
            return false;
        }
        return true;
    }
}

const LightingPreset* GetLightingPresets(size_t& count)
{
    count = sizeof(kPresets) / sizeof(kPresets[0]);
    return kPresets;
}

bool Renderer::CreateDevice(IDXGIAdapter* adapter)
{
    const D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_0
    };
    D3D_FEATURE_LEVEL createdLevel = D3D_FEATURE_LEVEL_11_0;

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(
        adapter,
        D3D_DRIVER_TYPE_UNKNOWN,
        nullptr,
        flags,
        featureLevels,
        ARRAYSIZE(featureLevels),
        D3D11_SDK_VERSION,
        &m_device,
        &createdLevel,
        &m_context
    );

    return SUCCEEDED(hr);
}

bool Renderer::InitializeSwapChainAndDComp(HWND hwnd, UINT width, UINT height)
{
    if (!m_device || !hwnd || width == 0 || height == 0)
    {
        return false;
    }

    m_width = width;
    m_height = height;

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(m_device.As(&dxgiDevice)))
    {
        return false;
    }

    // Limit queued frames so each update uses recent cursor and audio data.
    ComPtr<IDXGIDevice1> latencyDevice;
    if (SUCCEEDED(dxgiDevice.As(&latencyDevice)))
        latencyDevice->SetMaximumFrameLatency(1);

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter)))
    {
        return false;
    }

    ComPtr<IDXGIFactory2> factory;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
    {
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 scDesc = {};
    scDesc.Width = width;
    scDesc.Height = height;
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc = { 1, 0 };
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.Scaling = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    if (FAILED(factory->CreateSwapChainForComposition(m_device.Get(), &scDesc, nullptr, &m_swapChain)))
    {
        return false;
    }

    ComPtr<ID3D11Texture2D> backBuffer;
    if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
    {
        return false;
    }

    if (FAILED(m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_rtv)))
    {
        return false;
    }

    if (FAILED(DCompositionCreateDevice(dxgiDevice.Get(), __uuidof(IDCompositionDevice),
                                        reinterpret_cast<void**>(m_dcompDevice.GetAddressOf()))))
    {
        return false;
    }

    if (FAILED(m_dcompDevice->CreateTargetForHwnd(hwnd, TRUE, &m_dcompTarget)))
    {
        return false;
    }

    if (FAILED(m_dcompDevice->CreateVisual(&m_dcompVisual)))
    {
        return false;
    }

    if (FAILED(m_dcompVisual->SetContent(m_swapChain.Get())))
    {
        return false;
    }

    if (FAILED(m_dcompTarget->SetRoot(m_dcompVisual.Get())))
    {
        return false;
    }

    if (FAILED(m_dcompDevice->Commit()))
    {
        return false;
    }

    // Create local dual-scale heightmap + chroma ping-pong render targets (RGBA16F, 512x512).
    D3D11_TEXTURE2D_DESC hmDesc = {};
    hmDesc.Width = kHeightPatchRes;
    hmDesc.Height = kHeightPatchRes;
    hmDesc.MipLevels = 1;
    hmDesc.ArraySize = 1;
    hmDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    hmDesc.SampleDesc = { 1, 0 };
    hmDesc.Usage = D3D11_USAGE_DEFAULT;
    hmDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(m_device->CreateTexture2D(&hmDesc, nullptr, &m_tempHeightTex)) ||
        FAILED(m_device->CreateRenderTargetView(m_tempHeightTex.Get(), nullptr, &m_tempHeightRTV)) ||
        FAILED(m_device->CreateShaderResourceView(m_tempHeightTex.Get(), nullptr, &m_tempHeightSRV)))
    {
        return false;
    }

    if (FAILED(m_device->CreateTexture2D(&hmDesc, nullptr, &m_heightTex)) ||
        FAILED(m_device->CreateRenderTargetView(m_heightTex.Get(), nullptr, &m_heightRTV)) ||
        FAILED(m_device->CreateShaderResourceView(m_heightTex.Get(), nullptr, &m_heightSRV)))
    {
        return false;
    }

    hmDesc.Width = hmDesc.Height = kWaveRes;
    for (auto& grid : m_waves)
    {
        for (int i = 0; i < 2; ++i)
        {
            ComPtr<ID3D11Texture2D> texture;
            if (FAILED(m_device->CreateTexture2D(&hmDesc, nullptr, &texture)) ||
                FAILED(m_device->CreateRenderTargetView(texture.Get(), nullptr, &grid.targets[i])) ||
                FAILED(m_device->CreateShaderResourceView(texture.Get(), nullptr, &grid.views[i])))
                return false;
        }
    }
    // Store the filtered tint on the GPU without reading desktop pixels back.
    hmDesc.Width = hmDesc.Height = 1;
    for (int i = 0; i < 2; ++i)
    {
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(m_device->CreateTexture2D(&hmDesc, nullptr, &texture)) ||
            FAILED(m_device->CreateRenderTargetView(texture.Get(), nullptr, &m_colorTargets[i])) ||
            FAILED(m_device->CreateShaderResourceView(texture.Get(), nullptr, &m_colorViews[i])))
            return false;
    }
    D3D11_BUFFER_DESC waveDesc = {};
    waveDesc.ByteWidth = sizeof(WaveStep);
    waveDesc.Usage = D3D11_USAGE_DEFAULT;
    waveDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(m_device->CreateBuffer(&waveDesc, nullptr, &m_waveCB)))
        return false;

    // Create constant buffer, sampler, blend state, and rasterizer state.
    D3D11_BUFFER_DESC cbDesc = {};
    cbDesc.ByteWidth = sizeof(LightParamsCB);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&cbDesc, nullptr, &m_cb)))
    {
        return false;
    }

    D3D11_SAMPLER_DESC sampDesc = {};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampDesc.MinLOD = 0.0f;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_device->CreateSamplerState(&sampDesc, &m_sampler)))
    {
        return false;
    }

    D3D11_BLEND_DESC blendDesc = {};
    blendDesc.RenderTarget[0].BlendEnable = FALSE;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_device->CreateBlendState(&blendDesc, &m_blendState)))
    {
        return false;
    }

    D3D11_RASTERIZER_DESC rastDesc = {};
    rastDesc.FillMode = D3D11_FILL_SOLID;
    rastDesc.CullMode = D3D11_CULL_NONE;
    rastDesc.DepthClipEnable = TRUE;
    if (FAILED(m_device->CreateRasterizerState(&rastDesc, &m_rasterState)))
    {
        return false;
    }

    return true;
}

std::wstring Renderer::ResolveShaderPath() const
{
    wchar_t exePath[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    if (len > 0 && len < ARRAYSIZE(exePath))
    {
        std::wstring path(exePath, len);
        const size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
        {
            std::wstring candidate = path.substr(0, slash + 1) + L"shaders\\delight.hlsl";
            if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                return candidate;
            }
        }
    }
    if (GetFileAttributesW(L"shaders\\delight.hlsl") != INVALID_FILE_ATTRIBUTES)
    {
        return L"shaders\\delight.hlsl";
    }
    return L"";
}

bool Renderer::LoadShaders(std::string* outError)
{
    if (!m_device)
    {
        return false;
    }

    const std::wstring shaderPath = ResolveShaderPath();

    ComPtr<ID3DBlob> vsFullBlob, psHBlob, psVBlob, waveBlob, colorBlob, vsMainBlob, psMainBlob;
    if (!CompileShaderEntry(shaderPath, "VSFullscreen", "vs_5_0", vsFullBlob, outError) ||
        !CompileShaderEntry(shaderPath, "PSExtractBlurH", "ps_5_0", psHBlob, outError) ||
        !CompileShaderEntry(shaderPath, "PSBlurV", "ps_5_0", psVBlob, outError) ||
        !CompileShaderEntry(shaderPath, "PSColor", "ps_5_0", colorBlob, outError) ||
        !CompileShaderEntry(shaderPath, "PSWave", "ps_5_0", waveBlob, outError) ||
        !CompileShaderEntry(shaderPath, "VSMain", "vs_5_0", vsMainBlob, outError) ||
        !CompileShaderEntry(shaderPath, "PSMain", "ps_5_0", psMainBlob, outError))
    {
        return false;
    }

    ComPtr<ID3D11VertexShader> newVSFull, newVS;
    ComPtr<ID3D11PixelShader> newPSH, newPSV, newWave, newColor, newPS;

    if (FAILED(m_device->CreateVertexShader(vsFullBlob->GetBufferPointer(), vsFullBlob->GetBufferSize(), nullptr, &newVSFull)) ||
        FAILED(m_device->CreatePixelShader(psHBlob->GetBufferPointer(), psHBlob->GetBufferSize(), nullptr, &newPSH)) ||
        FAILED(m_device->CreatePixelShader(psVBlob->GetBufferPointer(), psVBlob->GetBufferSize(), nullptr, &newPSV)) ||
        FAILED(m_device->CreatePixelShader(colorBlob->GetBufferPointer(), colorBlob->GetBufferSize(), nullptr, &newColor)) ||
        FAILED(m_device->CreatePixelShader(waveBlob->GetBufferPointer(), waveBlob->GetBufferSize(), nullptr, &newWave)) ||
        FAILED(m_device->CreateVertexShader(vsMainBlob->GetBufferPointer(), vsMainBlob->GetBufferSize(), nullptr, &newVS)) ||
        FAILED(m_device->CreatePixelShader(psMainBlob->GetBufferPointer(), psMainBlob->GetBufferSize(), nullptr, &newPS)))
    {
        return false;
    }

    // Keep previous valid shaders if reload fails; swap only on full success.
    m_vsFullscreen = std::move(newVSFull);
    m_psExtractBlurH = std::move(newPSH);
    m_psBlurV = std::move(newPSV);
    m_psWave = std::move(newWave);
    m_psColor = std::move(newColor);
    m_vs = std::move(newVS);
    m_ps = std::move(newPS);
    return true;
}

void Renderer::UpdateWaves(ID3D11ShaderResourceView* desktop, const ClickRipples& ripples)
{
    ID3D11ShaderResourceView* outputs[3] = {};
    ID3D11ShaderResourceView* empty = nullptr;
    D3D11_VIEWPORT viewport = { 0, 0, kWaveRes, kWaveRes, 0, 1 };
    bool running = false;
    for (size_t i = 0; i < m_waves.size(); ++i)
    {
        const auto& click = ripples[i];
        auto& grid = m_waves[i];
        if (click.progress >= 1.0f)
        {
            grid.steps = 0;
            continue;
        }
        if (grid.generation != click.generation)
        {
            grid.generation = click.generation;
            grid.steps = 0;
        }

        // Fixed 70 Hz simulation. Limit catch-up work after a stalled frame.
        // Cache terrain, then initialize the pulse before advancing time.
        const UINT target = 2 + static_cast<UINT>(click.progress * click.scale * 84);
        if (grid.steps < target && !running)
        {
            running = true;
            m_context->RSSetViewports(1, &viewport);
            m_context->PSSetShader(m_psWave.Get(), nullptr, 0);
            m_context->PSSetConstantBuffers(1, 1, m_waveCB.GetAddressOf());
            m_context->PSSetShaderResources(0, 1, &desktop);
        }
        for (int n = 0; n < 5 && grid.steps < target; ++n)
        {
            const WaveStep step = { click.x, click.y, grid.steps, 0 };
            m_context->UpdateSubresource(m_waveCB.Get(), 0, nullptr, &step, 0, 0);
            const UINT dst = grid.steps % 2;
            m_context->OMSetRenderTargets(1, grid.targets[dst].GetAddressOf(), nullptr);
            if (grid.steps)
                m_context->PSSetShaderResources(1, 1, grid.views[1 - dst].GetAddressOf());
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(1, 1, &empty);
            ++grid.steps;
        }
        outputs[i] = grid.views[(grid.steps - 1) % 2].Get();
    }
    if (running)
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
    m_context->PSSetShaderResources(2, 3, outputs);
}

void Renderer::RenderFrame(
    ID3D11ShaderResourceView* desktopSRV,
    float cursorX,
    float cursorY,
    bool active,
    const LightParams& params,
    const ClickRipples& ripples)
{
    if (!m_context || !m_rtv || !m_swapChain)
    {
        return;
    }

    ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
    const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

    const bool ready = active && desktopSRV && m_cb &&
                       m_tempHeightRTV && m_heightRTV &&
                       m_tempHeightSRV && m_heightSRV &&
                       m_vsFullscreen && m_psExtractBlurH && m_psBlurV && m_psWave && m_waveCB &&
                       m_vs && m_ps;

    if (ready)
    {
        const float patchHalf = params.radius + params.shadowLength + 16.0f;
        const float patchSize = patchHalf * 2.0f;

        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(m_context->Map(m_cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            LightParamsCB cb = {};
            cb.screenSize[0] = static_cast<float>(m_width);
            cb.screenSize[1] = static_cast<float>(m_height);
            cb.cursorPos[0] = cursorX;
            cb.cursorPos[1] = cursorY;
            cb.patchOrigin[0] = cursorX - patchHalf;
            cb.patchOrigin[1] = cursorY - patchHalf;
            cb.patchSize = patchSize;
            cb.radius = params.radius;
            cb.lightHeight = params.lightHeight;
            cb.normalStrength = params.normalStrength;
            cb.diffuseStrength = params.diffuseStrength;
            cb.specStrength = params.specStrength;
            cb.roughness = params.roughness;
            cb.ambientLevel = params.ambientLevel;
            cb.effectOpacity = params.effectOpacity;
            cb.invertHeight = params.invertHeight ? 1.0f : 0.0f;
            cb.lightColor[0] = params.lightColor[0];
            cb.lightColor[1] = params.lightColor[1];
            cb.lightColor[2] = params.lightColor[2];
            cb.shadowStrength = params.shadowsEnabled ? params.shadowStrength : 0.0f;
            cb.shadowLength = params.shadowLength;
            cb.shadowSoftness = params.shadowSoftness;
            for (size_t i = 0; i < ripples.size(); ++i)
            {
                cb.ripples[i][0] = ripples[i].x;
                cb.ripples[i][1] = ripples[i].y;
                cb.ripples[i][2] = ripples[i].progress;
                cb.ripples[i][3] = ripples[i].scale;
            }
            cb.metallic = params.metallic;
            cb.rotation = params.rotation;
            const auto now = GetTickCount64();
            cb.colorBlend = params.adaptiveColor ?
                (m_lastColorMs ? 1.0f - std::exp(-float(now - m_lastColorMs) / 160.0f) : 1.0f) : -1.0f;
            m_lastColorMs = params.adaptiveColor ? now : 0;
            std::memcpy(mapped.pData, &cb, sizeof(cb));
            m_context->Unmap(m_cb.Get(), 0);
        }

        const float blendFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_context->OMSetBlendState(m_blendState.Get(), blendFactor, 0xFFFFFFFF);
        m_context->RSSetState(m_rasterState.Get());
        m_context->IASetInputLayout(nullptr);
        m_context->VSSetConstantBuffers(0, 1, m_cb.GetAddressOf());
        m_context->PSSetConstantBuffers(0, 1, m_cb.GetAddressOf());
        m_context->PSSetSamplers(0, 1, m_sampler.GetAddressOf());

        D3D11_VIEWPORT patchVP = {};
        patchVP.Width = static_cast<float>(kHeightPatchRes);
        patchVP.Height = static_cast<float>(kHeightPatchRes);
        patchVP.MinDepth = 0.0f;
        patchVP.MaxDepth = 1.0f;

        // Pass 1: Extract perceptual heightmap + dual-sigma horizontal Gaussian blur
        m_context->PSSetShaderResources(0, 2, nullSRVs);
        m_context->OMSetRenderTargets(1, m_tempHeightRTV.GetAddressOf(), nullptr);
        m_context->RSSetViewports(1, &patchVP);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->VSSetShader(m_vsFullscreen.Get(), nullptr, 0);
        m_context->PSSetShader(m_psExtractBlurH.Get(), nullptr, 0);
        m_context->PSSetShaderResources(0, 1, &desktopSRV);
        m_context->Draw(3, 0);

        if (params.adaptiveColor)
        {
            D3D11_VIEWPORT onePixel = { 0, 0, 1, 1, 0, 1 };
            const UINT next = 1 - m_colorIndex;
            m_context->RSSetViewports(1, &onePixel);
            m_context->OMSetRenderTargets(1, m_colorTargets[next].GetAddressOf(), nullptr);
            m_context->PSSetShaderResources(1, 1, m_colorViews[m_colorIndex].GetAddressOf());
            m_context->PSSetShader(m_psColor.Get(), nullptr, 0);
            m_context->Draw(3, 0);
            m_context->PSSetShaderResources(1, 1, nullSRVs);
            m_context->OMSetRenderTargets(0, nullptr, nullptr);
            m_colorIndex = next;
        }

        UpdateWaves(desktopSRV, ripples);
        m_context->RSSetViewports(1, &patchVP);

        // Pass 2: Dual-sigma vertical Gaussian blur into m_heightTex
        m_context->PSSetShaderResources(0, 2, nullSRVs);
        m_context->OMSetRenderTargets(1, m_heightRTV.GetAddressOf(), nullptr);
        m_context->PSSetShader(m_psBlurV.Get(), nullptr, 0);
        m_context->PSSetShaderResources(0, 1, m_tempHeightSRV.GetAddressOf());
        m_context->Draw(3, 0);

        ID3D11ShaderResourceView* noWaves[3] = {};
        m_context->PSSetShaderResources(2, 3, noWaves);

        // Pass 3: Smooth normals + soft cast shadows + DirectComposition composite
        m_context->PSSetShaderResources(0, 2, nullSRVs);
        m_context->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);

        D3D11_VIEWPORT screenVP = {};
        screenVP.Width = static_cast<float>(m_width);
        screenVP.Height = static_cast<float>(m_height);
        screenVP.MinDepth = 0.0f;
        screenVP.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &screenVP);
        m_context->ClearRenderTargetView(m_rtv.Get(), clearColor);

        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        m_context->VSSetShader(m_vs.Get(), nullptr, 0);
        m_context->PSSetShader(m_ps.Get(), nullptr, 0);
        ID3D11ShaderResourceView* srvs[2] = { desktopSRV, m_heightSRV.Get() };
        m_context->PSSetShaderResources(0, 2, srvs);
        if (params.adaptiveColor)
            m_context->PSSetShaderResources(5, 1, m_colorViews[m_colorIndex].GetAddressOf());
        m_context->Draw(4, 0);
        m_context->PSSetShaderResources(5, 1, nullSRVs);

        m_context->PSSetShaderResources(0, 2, nullSRVs);
    }
    else
    {
        m_context->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);
        D3D11_VIEWPORT screenVP = {};
        screenVP.Width = static_cast<float>(m_width);
        screenVP.Height = static_cast<float>(m_height);
        screenVP.MinDepth = 0.0f;
        screenVP.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &screenVP);
        m_context->ClearRenderTargetView(m_rtv.Get(), clearColor);
    }

    m_swapChain->Present(1, 0);
}
