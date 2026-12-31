#include "desktop_capture.h"

using Microsoft::WRL::ComPtr;

bool DesktopCapture::Initialize(IDXGIOutput* output, ID3D11Device* device, ID3D11DeviceContext* context,
                    IDXGIAdapter* separateCaptureAdapter)
{
    m_device = device;
    m_context = context;
    m_output1.Reset();
    m_duplication.Reset();
    m_rows.Reset(); m_desktopTex.Reset();
    m_desktopSRV.Reset();
    m_hasFrame = false;

    if (!m_device || !m_context)
    {
        return false;
    }

    // DuplicateOutput requires a device on the adapter driving this monitor.
    m_captureDevice.Reset();
    m_captureContext.Reset();
    m_readback.Reset();
    if (separateCaptureAdapter)
    {
        if (FAILED(D3D11CreateDevice(separateCaptureAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            &m_captureDevice, nullptr, &m_captureContext))) return false;
    }

    DXGI_OUTPUT_DESC outputDesc = {};
    if (FAILED(output->GetDesc(&outputDesc)))
    {
        return false;
    }
    m_rotation = outputDesc.Rotation;

    if (FAILED(output->QueryInterface(IID_PPV_ARGS(&m_output1))))
    {
        return false;
    }

    return RecreateDuplication();
}

bool DesktopCapture::RecreateDuplication()
{
    m_duplication.Reset();
    if (!m_output1 || !m_device)
    {
        return false;
    }

    HRESULT hr = m_output1->DuplicateOutput(m_captureDevice ? m_captureDevice.Get() : m_device.Get(), &m_duplication);
    if (FAILED(hr))
    {
        m_lastReinitAttemptMs = GetTickCount64();
        return false;
    }

    return true;
}

CaptureResult DesktopCapture::AcquireFrame(UINT timeoutMs)
{
    if (!m_duplication)
    {
        const ULONGLONG now = GetTickCount64();
        if (now - m_lastReinitAttemptMs < 500)
        {
            return CaptureResult::AccessLost;
        }
        if (!RecreateDuplication())
        {
            return CaptureResult::AccessLost;
        }
    }

    DXGI_OUTDUPL_FRAME_INFO frameInfo = {};
    ComPtr<IDXGIResource> desktopResource;
    HRESULT hr = m_duplication->AcquireNextFrame(timeoutMs, &frameInfo, &desktopResource);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT)
    {
        return CaptureResult::Timeout;
    }

    if (hr == DXGI_ERROR_ACCESS_LOST)
    {
        m_duplication.Reset();
        m_lastReinitAttemptMs = GetTickCount64();
        return CaptureResult::AccessLost;
    }

    if (FAILED(hr))
    {
        return CaptureResult::Error;
    }

    if (!m_hasFrame || frameInfo.LastPresentTime.QuadPart != 0)
    {
        ComPtr<ID3D11Texture2D> acquiredTex;
        if (SUCCEEDED(desktopResource.As(&acquiredTex)))
        {
            D3D11_TEXTURE2D_DESC desc = {};
            acquiredTex->GetDesc(&desc);

            if (!m_desktopTex ||
                desc.Width != m_texWidth ||
                desc.Height != m_texHeight ||
                desc.Format != m_texFormat)
            {
                m_rows.Reset(); m_desktopTex.Reset();
                m_desktopSRV.Reset();

                D3D11_TEXTURE2D_DESC copyDesc = {};
                copyDesc.Width = desc.Width;
                copyDesc.Height = desc.Height;
                copyDesc.MipLevels = 1;
                copyDesc.ArraySize = 1;
                copyDesc.Format = desc.Format;
                copyDesc.SampleDesc = { 1, 0 };
                copyDesc.Usage = D3D11_USAGE_DEFAULT;
                copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                copyDesc.CPUAccessFlags = 0;
                copyDesc.MiscFlags = 0;

                if (m_captureDevice)
                {
                    auto staging = copyDesc;
                    staging.Usage = D3D11_USAGE_STAGING;
                    staging.BindFlags = 0;
                    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    if (FAILED(m_captureDevice->CreateTexture2D(&staging, nullptr, m_readback.ReleaseAndGetAddressOf())))
                    {
                        m_duplication->ReleaseFrame();
                        return CaptureResult::Error;
                    }
                }

                if (SUCCEEDED(m_device->CreateTexture2D(&copyDesc, nullptr, &m_desktopTex)))
                {
                    if (SUCCEEDED(m_device->CreateShaderResourceView(m_desktopTex.Get(), nullptr, &m_desktopSRV)))
                    {
                        m_texWidth = desc.Width;
                        m_texHeight = desc.Height;
                        m_texFormat = desc.Format;
                    }
                    else
                    {
                        m_rows.Reset(); m_desktopTex.Reset();
                    }
                }
            }

            if (m_desktopTex && m_desktopSRV)
            {
                if (m_captureDevice)
                {
                    // D3D11 resources cannot be copied directly between different GPUs.
                    m_captureContext->CopyResource(m_readback.Get(), acquiredTex.Get());
                    D3D11_MAPPED_SUBRESOURCE data{};
                    if (FAILED(m_captureContext->Map(m_readback.Get(), 0, D3D11_MAP_READ, 0, &data)))
                    {
                        m_duplication->ReleaseFrame();
                        return CaptureResult::Error;
                    }
                    m_context->UpdateSubresource(m_desktopTex.Get(), 0, nullptr, data.pData, data.RowPitch, 0);
                    m_captureContext->Unmap(m_readback.Get(), 0);
                }
                else
                    m_context->CopyResource(m_desktopTex.Get(), acquiredTex.Get());
                m_dirty = true;
                m_hasFrame = true;
            }
        }
    }

    m_duplication->ReleaseFrame();
    return m_hasFrame ? CaptureResult::Updated : CaptureResult::Error;
}

// An excluded overlay can still trigger desktop presents. Compare actual pixels
// on a sparse grid, transferring only selected scan lines to the CPU.
bool DesktopCapture::ScreenChanged()
{
    if (!m_dirty || !m_hasFrame) return false;
    if (!m_rows)
    {
        D3D11_TEXTURE2D_DESC desc{};
        m_desktopTex->GetDesc(&desc);
        desc.Height = Samples;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_rows))) return true;
    }

    for (UINT i = 0; i < Samples; ++i)
    {
        UINT y = (2 * i + 1) * m_texHeight / (2 * Samples);
        D3D11_BOX row{0, y, 0, m_texWidth, y + 1, 1};
        m_context->CopySubresourceRegion(m_rows.Get(), 0, 0, i, 0, m_desktopTex.Get(), 0, &row);
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_context->Map(m_rows.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return true;
    UINT changes = 0;
    for (UINT i = 0; i < Samples; ++i)
    {
        auto row = reinterpret_cast<const UINT*>(static_cast<const BYTE*>(mapped.pData) + i * mapped.RowPitch);
        for (UINT j = 0; j < Samples; ++j)
        {
            UINT pixel = row[(2 * j + 1) * m_texWidth / (2 * Samples)] & 0xffffff;
            auto& previous = m_previous[i * Samples + j];
            if (pixel != previous) ++changes;
            previous = pixel;
        }
    }
    m_context->Unmap(m_rows.Get(), 0);
    m_dirty = false;
    return changes >= 3; // Ignore isolated changes such as a blinking caret.
}