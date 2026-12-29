#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

enum class CaptureResult
{
    Updated,
    Timeout,
    AccessLost,
    Error
};

class DesktopCapture
{
public:
    DesktopCapture() = default;
    ~DesktopCapture() = default;

    DesktopCapture(const DesktopCapture&) = delete;
    DesktopCapture& operator=(const DesktopCapture&) = delete;

    bool Initialize(IDXGIOutput* output, ID3D11Device* device, ID3D11DeviceContext* context);
    CaptureResult AcquireFrame(UINT timeoutMs);

    DXGI_MODE_ROTATION Rotation() const { return m_rotation; }
    ID3D11ShaderResourceView* GetSRV() const { return m_desktopSRV.Get(); }
    bool HasFrame() const { return m_hasFrame; }

private:
    bool RecreateDuplication();

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGIOutput1> m_output1;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> m_duplication;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_desktopTex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_desktopSRV;

    DXGI_MODE_ROTATION m_rotation = DXGI_MODE_ROTATION_IDENTITY;
    UINT m_texWidth = 0;
    UINT m_texHeight = 0;
    DXGI_FORMAT m_texFormat = DXGI_FORMAT_UNKNOWN;
    bool m_hasFrame = false;
    ULONGLONG m_lastReinitAttemptMs = 0;
};
