#include "desktop_capture.h"

using Microsoft::WRL::ComPtr;

bool DesktopCapture::Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
{
    m_device = device;
    m_context = context;
    m_output1.Reset();
    m_duplication.Reset();
    m_desktopTex.Reset();
    m_desktopSRV.Reset();
    m_hasFrame = false;

    if (!m_device || !m_context)
    {
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(m_device.As(&dxgiDevice)))
    {
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter)))
    {
        return false;
    }

    ComPtr<IDXGIOutput> output;
    if (FAILED(adapter->EnumOutputs(0, &output)))
    {
        return false;
    }

    DXGI_OUTPUT_DESC outputDesc = {};
    if (FAILED(output->GetDesc(&outputDesc)))
    {
        return false;
    }
    m_monitorRect = outputDesc.DesktopCoordinates;

    if (FAILED(output.As(&m_output1)))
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

    HRESULT hr = m_output1->DuplicateOutput(m_device.Get(), &m_duplication);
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
                m_desktopTex.Reset();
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
                        m_desktopTex.Reset();
                    }
                }
            }

            if (m_desktopTex && m_desktopSRV)
            {
                m_context->CopyResource(m_desktopTex.Get(), acquiredTex.Get());
                m_hasFrame = true;
            }
        }
    }

    m_duplication->ReleaseFrame();
    return CaptureResult::Updated;
}
