#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef XR_USE_PLATFORM_WIN32
#define XR_USE_PLATFORM_WIN32
#endif
#ifndef XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D11
#endif

#include <windows.h>

#include <DirectXMath.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace {

constexpr float kNearZ = 0.05f;
constexpr float kFarZ = 100.0f;
constexpr float kGazeDistanceMeters = 3.0f;

XrPosef IdentityPose() {
    XrPosef pose{};
    pose.orientation.w = 1.0f;
    return pose;
}

std::string HrToString(HRESULT hr) {
    std::ostringstream out;
    out << "0x" << std::hex << static_cast<unsigned long>(hr);
    return out.str();
}

const char* DxgiFormatName(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        return "DXGI_FORMAT_R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return "DXGI_FORMAT_R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return "DXGI_FORMAT_R8G8B8A8_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        return "DXGI_FORMAT_B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return "DXGI_FORMAT_B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        return "DXGI_FORMAT_B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        return "DXGI_FORMAT_R10G10B10A2_UNORM";
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return "DXGI_FORMAT_R10G10B10A2_TYPELESS";
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return "DXGI_FORMAT_R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return "DXGI_FORMAT_R16G16B16A16_TYPELESS";
    default:
        return "DXGI_FORMAT_other";
    }
}

bool IsTypelessColorFormat(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return true;
    default:
        return false;
    }
}

DXGI_FORMAT TypedRenderTargetFormat(DXGI_FORMAT resourceFormat, DXGI_FORMAT requestedFormat) {
    if (!IsTypelessColorFormat(resourceFormat)) {
        return resourceFormat;
    }

    switch (resourceFormat) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        if (requestedFormat == DXGI_FORMAT_R8G8B8A8_UNORM ||
            requestedFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
            return requestedFormat;
        }
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        if (requestedFormat == DXGI_FORMAT_B8G8R8A8_UNORM ||
            requestedFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
            return requestedFormat;
        }
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default:
        return requestedFormat;
    }
}

void ThrowIfFailed(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        throw std::runtime_error(std::string(what) + " failed: " + HrToString(hr));
    }
}

std::string XrResultName(XrInstance instance, XrResult result) {
    char buffer[XR_MAX_RESULT_STRING_SIZE] = {};
    if (instance != XR_NULL_HANDLE && XR_SUCCEEDED(xrResultToString(instance, result, buffer))) {
        return buffer;
    }
    std::ostringstream out;
    out << static_cast<int>(result);
    return out.str();
}

void CheckXr(XrInstance instance, XrResult result, const char* what) {
    if (XR_FAILED(result)) {
        throw std::runtime_error(std::string(what) + " failed: " + XrResultName(instance, result));
    }
}

bool HasExtension(const std::vector<XrExtensionProperties>& extensions, const char* name) {
    return std::any_of(extensions.begin(), extensions.end(), [name](const XrExtensionProperties& extension) {
        return std::strcmp(extension.extensionName, name) == 0;
    });
}

XMMATRIX PoseToMatrix(const XrPosef& pose) {
    const XMVECTOR orientation = XMVectorSet(
        pose.orientation.x,
        pose.orientation.y,
        pose.orientation.z,
        pose.orientation.w);
    return XMMatrixRotationQuaternion(orientation) *
           XMMatrixTranslation(pose.position.x, pose.position.y, pose.position.z);
}

XMMATRIX ProjectionFromFov(const XrFovf& fov) {
    const float left = std::tan(fov.angleLeft) * kNearZ;
    const float right = std::tan(fov.angleRight) * kNearZ;
    const float bottom = std::tan(fov.angleDown) * kNearZ;
    const float top = std::tan(fov.angleUp) * kNearZ;
    return XMMatrixPerspectiveOffCenterRH(left, right, bottom, top, kNearZ, kFarZ);
}

XrVector3f RotateDirection(const XrQuaternionf& orientation, const XrVector3f& direction) {
    const XMVECTOR q = XMVectorSet(orientation.x, orientation.y, orientation.z, orientation.w);
    const XMVECTOR v = XMVectorSet(direction.x, direction.y, direction.z, 0.0f);
    XMFLOAT3 out{};
    XMStoreFloat3(&out, XMVector3Normalize(XMVector3Rotate(v, q)));
    return {out.x, out.y, out.z};
}

XrVector3f AddScaled(const XrVector3f& origin, const XrVector3f& direction, float scale) {
    return {
        origin.x + direction.x * scale,
        origin.y + direction.y * scale,
        origin.z + direction.z * scale,
    };
}

struct DotInstance {
    float center[3];
    float radius;
    float color[4];
};

struct QuadVertex {
    float corner[2];
};

struct SceneConstants {
    XMFLOAT4X4 viewProjection;
    XMFLOAT4 cameraRight;
    XMFLOAT4 cameraUp;
};

std::vector<DotInstance> GenerateDotField() {
    constexpr int count = 520;
    constexpr float radius = 3.0f;
    constexpr float goldenAngle = 2.39996323f;

    std::vector<DotInstance> dots;
    dots.reserve(count);

    for (int i = 0; i < count; ++i) {
        const float t = static_cast<float>(i) + 0.5f;
        const float y = 1.0f - 2.0f * t / static_cast<float>(count);
        const float radial = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float theta = goldenAngle * t;
        const float x = std::cos(theta) * radial;
        const float z = std::sin(theta) * radial;

        const float tone = 0.22f + 0.08f * static_cast<float>((i * 37) % 101) / 100.0f;
        const float dotSize = 0.012f + 0.008f * static_cast<float>((i * 19) % 53) / 52.0f;
        dots.push_back({
            {x * radius, y * radius, z * radius},
            dotSize,
            {tone, tone, tone + 0.015f, 1.0f},
        });
    }

    return dots;
}

class D3D11Renderer {
public:
    void Initialize(ID3D11Device* device, ID3D11DeviceContext* context, size_t maxInstances) {
        m_device = device;
        m_context = context;
        m_maxInstances = maxInstances;

        CreateShaders();
        CreateGeometryBuffers();
        CreateStates();
    }

    void RenderView(
        ID3D11RenderTargetView* renderTarget,
        ID3D11DepthStencilView* depthStencil,
        uint32_t width,
        uint32_t height,
        const XrPosef& viewPose,
        const XrFovf& fov,
        const std::vector<DotInstance>& dots,
        const DotInstance* gazeMarker) {

        std::vector<DotInstance> instances = dots;
        if (gazeMarker != nullptr) {
            instances.push_back(*gazeMarker);
        }
        if (instances.size() > m_maxInstances) {
            instances.resize(m_maxInstances);
        }

        const float clearColor[4] = {0.075f, 0.078f, 0.085f, 1.0f};
        m_context->ClearRenderTargetView(renderTarget, clearColor);
        m_context->ClearDepthStencilView(depthStencil, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

        ID3D11RenderTargetView* rtvs[] = {renderTarget};
        m_context->OMSetRenderTargets(1, rtvs, depthStencil);
        m_context->OMSetDepthStencilState(m_depthState.Get(), 0);
        m_context->OMSetBlendState(nullptr, nullptr, 0xffffffff);

        D3D11_VIEWPORT viewport{};
        viewport.TopLeftX = 0.0f;
        viewport.TopLeftY = 0.0f;
        viewport.Width = static_cast<float>(width);
        viewport.Height = static_cast<float>(height);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &viewport);
        m_context->RSSetState(m_rasterizerState.Get());

        const XMMATRIX view = XMMatrixInverse(nullptr, PoseToMatrix(viewPose));
        const XMMATRIX projection = ProjectionFromFov(fov);
        const XMMATRIX viewProjection = view * projection;

        const XMVECTOR q = XMVectorSet(
            viewPose.orientation.x,
            viewPose.orientation.y,
            viewPose.orientation.z,
            viewPose.orientation.w);
        XMFLOAT3 right{};
        XMFLOAT3 up{};
        XMStoreFloat3(&right, XMVector3Normalize(XMVector3Rotate(XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), q)));
        XMStoreFloat3(&up, XMVector3Normalize(XMVector3Rotate(XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), q)));

        SceneConstants constants{};
        XMStoreFloat4x4(&constants.viewProjection, viewProjection);
        constants.cameraRight = {right.x, right.y, right.z, 0.0f};
        constants.cameraUp = {up.x, up.y, up.z, 0.0f};
        m_context->UpdateSubresource(m_constantBuffer.Get(), 0, nullptr, &constants, 0, 0);

        if (!instances.empty()) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            ThrowIfFailed(m_context->Map(m_instanceBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped),
                          "ID3D11DeviceContext::Map(instanceBuffer)");
            std::memcpy(mapped.pData, instances.data(), instances.size() * sizeof(DotInstance));
            m_context->Unmap(m_instanceBuffer.Get(), 0);
        }

        const UINT strides[] = {sizeof(QuadVertex), sizeof(DotInstance)};
        const UINT offsets[] = {0, 0};
        ID3D11Buffer* vertexBuffers[] = {m_quadVertexBuffer.Get(), m_instanceBuffer.Get()};
        m_context->IASetVertexBuffers(0, 2, vertexBuffers, strides, offsets);
        m_context->IASetInputLayout(m_inputLayout.Get());
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
        m_context->VSSetConstantBuffers(0, 1, m_constantBuffer.GetAddressOf());
        m_context->PSSetShader(m_pixelShader.Get(), nullptr, 0);

        if (!instances.empty()) {
            m_context->DrawInstanced(6, static_cast<UINT>(instances.size()), 0, 0);
        }
    }

private:
    void CreateShaders() {
        const char* shaderSource = R"(
            cbuffer SceneConstants : register(b0) {
                row_major float4x4 viewProjection;
                float4 cameraRight;
                float4 cameraUp;
            };

            struct VSInput {
                float2 corner : POSITION;
                float3 center : TEXCOORD0;
                float radius : TEXCOORD1;
                float4 color : COLOR0;
            };

            struct PSInput {
                float4 position : SV_POSITION;
                float2 uv : TEXCOORD0;
                float4 color : COLOR0;
            };

            PSInput VSMain(VSInput input) {
                PSInput output;
                float3 world =
                    input.center +
                    cameraRight.xyz * input.corner.x * input.radius +
                    cameraUp.xyz * input.corner.y * input.radius;
                output.position = mul(float4(world, 1.0), viewProjection);
                output.uv = input.corner;
                output.color = input.color;
                return output;
            }

            float4 PSMain(PSInput input) : SV_TARGET {
                float distanceSquared = dot(input.uv, input.uv);
                if (distanceSquared > 1.0) {
                    discard;
                }
                float edge = smoothstep(1.0, 0.72, distanceSquared);
                return float4(input.color.rgb * edge, input.color.a);
            }
        )";

        ComPtr<ID3DBlob> vertexBlob;
        ComPtr<ID3DBlob> pixelBlob;
        CompileShader(shaderSource, "VSMain", "vs_5_0", vertexBlob.GetAddressOf());
        CompileShader(shaderSource, "PSMain", "ps_5_0", pixelBlob.GetAddressOf());

        ThrowIfFailed(m_device->CreateVertexShader(
                          vertexBlob->GetBufferPointer(),
                          vertexBlob->GetBufferSize(),
                          nullptr,
                          m_vertexShader.GetAddressOf()),
                      "ID3D11Device::CreateVertexShader");
        ThrowIfFailed(m_device->CreatePixelShader(
                          pixelBlob->GetBufferPointer(),
                          pixelBlob->GetBufferSize(),
                          nullptr,
                          m_pixelShader.GetAddressOf()),
                      "ID3D11Device::CreatePixelShader");

        const D3D11_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 1, 12, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        };
        ThrowIfFailed(m_device->CreateInputLayout(
                          layout,
                          static_cast<UINT>(std::size(layout)),
                          vertexBlob->GetBufferPointer(),
                          vertexBlob->GetBufferSize(),
                          m_inputLayout.GetAddressOf()),
                      "ID3D11Device::CreateInputLayout");
    }

    void CompileShader(const char* source, const char* entryPoint, const char* target, ID3DBlob** blob) {
        UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG)
        flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = D3DCompile(
            source,
            std::strlen(source),
            nullptr,
            nullptr,
            nullptr,
            entryPoint,
            target,
            flags,
            0,
            blob,
            errors.GetAddressOf());
        if (FAILED(hr)) {
            std::string message = "D3DCompile failed";
            if (errors) {
                message += ": ";
                message.append(
                    static_cast<const char*>(errors->GetBufferPointer()),
                    errors->GetBufferSize());
            }
            throw std::runtime_error(message);
        }
    }

    void CreateGeometryBuffers() {
        const QuadVertex quadVertices[] = {
            {{-1.0f, -1.0f}},
            {{-1.0f, 1.0f}},
            {{1.0f, -1.0f}},
            {{1.0f, -1.0f}},
            {{-1.0f, 1.0f}},
            {{1.0f, 1.0f}},
        };

        D3D11_BUFFER_DESC vertexDesc{};
        vertexDesc.ByteWidth = static_cast<UINT>(sizeof(quadVertices));
        vertexDesc.Usage = D3D11_USAGE_IMMUTABLE;
        vertexDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;

        D3D11_SUBRESOURCE_DATA vertexData{};
        vertexData.pSysMem = quadVertices;
        ThrowIfFailed(m_device->CreateBuffer(&vertexDesc, &vertexData, m_quadVertexBuffer.GetAddressOf()),
                      "ID3D11Device::CreateBuffer(quad)");

        D3D11_BUFFER_DESC instanceDesc{};
        instanceDesc.ByteWidth = static_cast<UINT>(sizeof(DotInstance) * m_maxInstances);
        instanceDesc.Usage = D3D11_USAGE_DYNAMIC;
        instanceDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        instanceDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ThrowIfFailed(m_device->CreateBuffer(&instanceDesc, nullptr, m_instanceBuffer.GetAddressOf()),
                      "ID3D11Device::CreateBuffer(instances)");

        D3D11_BUFFER_DESC constantDesc{};
        constantDesc.ByteWidth = sizeof(SceneConstants);
        constantDesc.Usage = D3D11_USAGE_DEFAULT;
        constantDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ThrowIfFailed(m_device->CreateBuffer(&constantDesc, nullptr, m_constantBuffer.GetAddressOf()),
                      "ID3D11Device::CreateBuffer(constants)");
    }

    void CreateStates() {
        D3D11_RASTERIZER_DESC rasterizerDesc{};
        rasterizerDesc.FillMode = D3D11_FILL_SOLID;
        rasterizerDesc.CullMode = D3D11_CULL_NONE;
        rasterizerDesc.DepthClipEnable = TRUE;
        ThrowIfFailed(m_device->CreateRasterizerState(&rasterizerDesc, m_rasterizerState.GetAddressOf()),
                      "ID3D11Device::CreateRasterizerState");

        D3D11_DEPTH_STENCIL_DESC depthDesc{};
        depthDesc.DepthEnable = TRUE;
        depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        ThrowIfFailed(m_device->CreateDepthStencilState(&depthDesc, m_depthState.GetAddressOf()),
                      "ID3D11Device::CreateDepthStencilState");
    }

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<ID3D11VertexShader> m_vertexShader;
    ComPtr<ID3D11PixelShader> m_pixelShader;
    ComPtr<ID3D11InputLayout> m_inputLayout;
    ComPtr<ID3D11Buffer> m_quadVertexBuffer;
    ComPtr<ID3D11Buffer> m_instanceBuffer;
    ComPtr<ID3D11Buffer> m_constantBuffer;
    ComPtr<ID3D11RasterizerState> m_rasterizerState;
    ComPtr<ID3D11DepthStencilState> m_depthState;
    size_t m_maxInstances = 0;
};

struct StereoSwapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    int32_t width = 0;
    int32_t height = 0;
    uint32_t arraySize = 0;
    uint32_t sampleCount = 1;
    std::vector<XrSwapchainImageD3D11KHR> images;
    std::vector<std::vector<ComPtr<ID3D11RenderTargetView>>> renderTargetViews;
    std::vector<ComPtr<ID3D11DepthStencilView>> depthStencilViews;
};

class EyeGazeApp {
public:
    ~EyeGazeApp() {
        Cleanup();
    }

    void Run() {
        m_dots = GenerateDotField();

        CreateInstance();
        GetSystem();
        CreateD3DDevice();
        CreateSession();
        CreateReferenceSpace();
        CreateEyeGazeAction();
        CreateSwapchains();
        m_renderer.Initialize(m_device.Get(), m_context.Get(), m_dots.size() + 1);

        std::cout << "Scene ready. Green marker = eye gaze. Amber marker = head-direction fallback.\n";

        while (!m_exitRequested) {
            PollEvents();
            if (m_sessionRunning) {
                RenderFrame();
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    }

private:
    void CreateInstance() {
        uint32_t extensionCount = 0;
        CheckXr(m_instance, xrEnumerateInstanceExtensionProperties(nullptr, 0, &extensionCount, nullptr),
                "xrEnumerateInstanceExtensionProperties(count)");
        std::vector<XrExtensionProperties> extensions(extensionCount);
        for (XrExtensionProperties& extension : extensions) {
            extension.type = XR_TYPE_EXTENSION_PROPERTIES;
        }
        CheckXr(m_instance, xrEnumerateInstanceExtensionProperties(nullptr, extensionCount, &extensionCount, extensions.data()),
                "xrEnumerateInstanceExtensionProperties");

        if (!HasExtension(extensions, XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) {
            throw std::runtime_error("The active OpenXR runtime does not support " XR_KHR_D3D11_ENABLE_EXTENSION_NAME ".");
        }

        m_eyeExtensionEnabled = HasExtension(extensions, XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME);

        std::vector<const char*> enabledExtensions = {
            XR_KHR_D3D11_ENABLE_EXTENSION_NAME,
        };
        if (m_eyeExtensionEnabled) {
            enabledExtensions.push_back(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME);
        }

        XrInstanceCreateInfo createInfo{XR_TYPE_INSTANCE_CREATE_INFO};
        strcpy_s(createInfo.applicationInfo.applicationName, "EyeTrackingTest");
        createInfo.applicationInfo.applicationVersion = 1;
        strcpy_s(createInfo.applicationInfo.engineName, "NativeOpenXR");
        createInfo.applicationInfo.engineVersion = 1;
        createInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
        createInfo.enabledExtensionCount = static_cast<uint32_t>(enabledExtensions.size());
        createInfo.enabledExtensionNames = enabledExtensions.data();

        CheckXr(m_instance, xrCreateInstance(&createInfo, &m_instance), "xrCreateInstance");

        XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
        CheckXr(m_instance, xrGetInstanceProperties(m_instance, &properties), "xrGetInstanceProperties");
        std::cout << "OpenXR runtime: " << properties.runtimeName << "\n";
        std::cout << XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME
                  << (m_eyeExtensionEnabled ? " available\n" : " not available; using head-direction fallback\n");
    }

    void GetSystem() {
        XrSystemGetInfo systemGetInfo{XR_TYPE_SYSTEM_GET_INFO};
        systemGetInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        CheckXr(m_instance, xrGetSystem(m_instance, &systemGetInfo, &m_systemId), "xrGetSystem");

        XrSystemEyeGazeInteractionPropertiesEXT eyeProperties{XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
        XrSystemProperties systemProperties{XR_TYPE_SYSTEM_PROPERTIES};
        if (m_eyeExtensionEnabled) {
            systemProperties.next = &eyeProperties;
        }
        CheckXr(m_instance, xrGetSystemProperties(m_instance, m_systemId, &systemProperties), "xrGetSystemProperties");
        m_supportsEyeGaze = m_eyeExtensionEnabled && eyeProperties.supportsEyeGazeInteraction == XR_TRUE;

        std::cout << "System: " << systemProperties.systemName << "\n";
        std::cout << "Eye gaze interaction support: " << (m_supportsEyeGaze ? "yes" : "no") << "\n";

        uint32_t viewConfigCount = 0;
        CheckXr(m_instance,
                xrEnumerateViewConfigurationViews(m_instance, m_systemId, m_viewConfigType, 0, &viewConfigCount, nullptr),
                "xrEnumerateViewConfigurationViews(count)");
        m_viewConfigs.resize(viewConfigCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
        CheckXr(m_instance,
                xrEnumerateViewConfigurationViews(
                    m_instance,
                    m_systemId,
                    m_viewConfigType,
                    viewConfigCount,
                    &viewConfigCount,
                    m_viewConfigs.data()),
                "xrEnumerateViewConfigurationViews");
        m_views.resize(viewConfigCount, {XR_TYPE_VIEW});

        uint32_t blendModeCount = 0;
        CheckXr(m_instance,
                xrEnumerateEnvironmentBlendModes(m_instance, m_systemId, m_viewConfigType, 0, &blendModeCount, nullptr),
                "xrEnumerateEnvironmentBlendModes(count)");
        std::vector<XrEnvironmentBlendMode> blendModes(blendModeCount);
        CheckXr(m_instance,
                xrEnumerateEnvironmentBlendModes(
                    m_instance,
                    m_systemId,
                    m_viewConfigType,
                    blendModeCount,
                    &blendModeCount,
                    blendModes.data()),
                "xrEnumerateEnvironmentBlendModes");
        auto opaque = std::find(blendModes.begin(), blendModes.end(), XR_ENVIRONMENT_BLEND_MODE_OPAQUE);
        m_environmentBlendMode = opaque != blendModes.end() ? XR_ENVIRONMENT_BLEND_MODE_OPAQUE : blendModes.front();
    }

    void CreateD3DDevice() {
        PFN_xrGetD3D11GraphicsRequirementsKHR getD3D11GraphicsRequirements = nullptr;
        CheckXr(m_instance,
                xrGetInstanceProcAddr(
                    m_instance,
                    "xrGetD3D11GraphicsRequirementsKHR",
                    reinterpret_cast<PFN_xrVoidFunction*>(&getD3D11GraphicsRequirements)),
                "xrGetInstanceProcAddr(xrGetD3D11GraphicsRequirementsKHR)");

        XrGraphicsRequirementsD3D11KHR graphicsRequirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
        CheckXr(m_instance,
                getD3D11GraphicsRequirements(m_instance, m_systemId, &graphicsRequirements),
                "xrGetD3D11GraphicsRequirementsKHR");

        ComPtr<IDXGIAdapter1> adapter = GetAdapter(graphicsRequirements.adapterLuid);

        constexpr D3D_FEATURE_LEVEL featureLevels[] = {
            D3D_FEATURE_LEVEL_12_1,
            D3D_FEATURE_LEVEL_12_0,
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
        };

        D3D_FEATURE_LEVEL createdFeatureLevel{};
        UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        ThrowIfFailed(D3D11CreateDevice(
                          adapter.Get(),
                          D3D_DRIVER_TYPE_UNKNOWN,
                          nullptr,
                          createFlags,
                          featureLevels,
                          static_cast<UINT>(std::size(featureLevels)),
                          D3D11_SDK_VERSION,
                          m_device.GetAddressOf(),
                          &createdFeatureLevel,
                          m_context.GetAddressOf()),
                      "D3D11CreateDevice");

        if (createdFeatureLevel < graphicsRequirements.minFeatureLevel) {
            throw std::runtime_error("Created D3D11 feature level is below the OpenXR runtime requirement.");
        }
    }

    ComPtr<IDXGIAdapter1> GetAdapter(const LUID& adapterLuid) {
        ComPtr<IDXGIFactory1> factory;
        ThrowIfFailed(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())), "CreateDXGIFactory1");

        for (UINT index = 0;; ++index) {
            ComPtr<IDXGIAdapter1> adapter;
            const HRESULT hr = factory->EnumAdapters1(index, adapter.GetAddressOf());
            if (hr == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            ThrowIfFailed(hr, "IDXGIFactory1::EnumAdapters1");

            DXGI_ADAPTER_DESC1 desc{};
            ThrowIfFailed(adapter->GetDesc1(&desc), "IDXGIAdapter1::GetDesc1");
            if (desc.AdapterLuid.HighPart == adapterLuid.HighPart &&
                desc.AdapterLuid.LowPart == adapterLuid.LowPart) {
                return adapter;
            }
        }

        throw std::runtime_error("Could not find the graphics adapter requested by the OpenXR runtime.");
    }

    void CreateSession() {
        XrGraphicsBindingD3D11KHR graphicsBinding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
        graphicsBinding.device = m_device.Get();

        XrSessionCreateInfo createInfo{XR_TYPE_SESSION_CREATE_INFO};
        createInfo.next = &graphicsBinding;
        createInfo.systemId = m_systemId;
        CheckXr(m_instance, xrCreateSession(m_instance, &createInfo, &m_session), "xrCreateSession");
    }

    void CreateReferenceSpace() {
        XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        spaceInfo.poseInReferenceSpace = IdentityPose();
        CheckXr(m_instance, xrCreateReferenceSpace(m_session, &spaceInfo, &m_appSpace), "xrCreateReferenceSpace(LOCAL)");
    }

    void CreateEyeGazeAction() {
        if (!m_supportsEyeGaze) {
            return;
        }

        try {
            CheckXr(m_instance, xrStringToPath(m_instance, "/user/eyes_ext", &m_eyePath),
                    "xrStringToPath(/user/eyes_ext)");

            XrActionSetCreateInfo actionSetInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
            strcpy_s(actionSetInfo.actionSetName, "eye_gaze");
            strcpy_s(actionSetInfo.localizedActionSetName, "Eye gaze");
            actionSetInfo.priority = 0;
            CheckXr(m_instance, xrCreateActionSet(m_instance, &actionSetInfo, &m_eyeActionSet), "xrCreateActionSet");

            XrActionCreateInfo actionInfo{XR_TYPE_ACTION_CREATE_INFO};
            actionInfo.actionType = XR_ACTION_TYPE_POSE_INPUT;
            strcpy_s(actionInfo.actionName, "eye_gaze_pose");
            strcpy_s(actionInfo.localizedActionName, "Eye gaze pose");
            actionInfo.countSubactionPaths = 1;
            actionInfo.subactionPaths = &m_eyePath;
            CheckXr(m_instance, xrCreateAction(m_eyeActionSet, &actionInfo, &m_eyePoseAction), "xrCreateAction");

            XrPath profilePath = XR_NULL_PATH;
            XrPath bindingPath = XR_NULL_PATH;
            CheckXr(m_instance,
                    xrStringToPath(m_instance, "/interaction_profiles/ext/eye_gaze_interaction", &profilePath),
                    "xrStringToPath(eye_gaze_interaction)");
            CheckXr(m_instance,
                    xrStringToPath(m_instance, "/user/eyes_ext/input/gaze_ext/pose", &bindingPath),
                    "xrStringToPath(gaze pose binding)");

            XrActionSuggestedBinding binding{};
            binding.action = m_eyePoseAction;
            binding.binding = bindingPath;

            XrInteractionProfileSuggestedBinding suggestedBinding{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
            suggestedBinding.interactionProfile = profilePath;
            suggestedBinding.countSuggestedBindings = 1;
            suggestedBinding.suggestedBindings = &binding;
            CheckXr(m_instance, xrSuggestInteractionProfileBindings(m_instance, &suggestedBinding),
                    "xrSuggestInteractionProfileBindings");

            XrActionSpaceCreateInfo spaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
            spaceInfo.action = m_eyePoseAction;
            spaceInfo.subactionPath = m_eyePath;
            spaceInfo.poseInActionSpace = IdentityPose();
            CheckXr(m_instance, xrCreateActionSpace(m_session, &spaceInfo, &m_eyeSpace), "xrCreateActionSpace");

            XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
            attachInfo.countActionSets = 1;
            attachInfo.actionSets = &m_eyeActionSet;
            CheckXr(m_instance, xrAttachSessionActionSets(m_session, &attachInfo), "xrAttachSessionActionSets");

            m_eyeActionReady = true;
            std::cout << "Eye gaze action bound to /user/eyes_ext/input/gaze_ext/pose\n";
        } catch (const std::exception& e) {
            std::cout << "Eye gaze setup failed; using head-direction fallback. " << e.what() << "\n";
            m_eyeActionReady = false;
        }
    }

    void CreateSwapchains() {
        uint32_t formatCount = 0;
        CheckXr(m_instance, xrEnumerateSwapchainFormats(m_session, 0, &formatCount, nullptr),
                "xrEnumerateSwapchainFormats(count)");
        std::vector<int64_t> formats(formatCount);
        CheckXr(m_instance, xrEnumerateSwapchainFormats(m_session, formatCount, &formatCount, formats.data()),
                "xrEnumerateSwapchainFormats");

        const int64_t colorFormat = SelectColorFormat(formats);
        std::cout << "Selected swapchain format: "
                  << DxgiFormatName(static_cast<DXGI_FORMAT>(colorFormat))
                  << " (" << colorFormat << ")\n";
        if (m_viewConfigs.empty()) {
            throw std::runtime_error("The OpenXR runtime returned no view configuration views.");
        }

        m_colorSwapchain.width = 0;
        m_colorSwapchain.height = 0;
        m_colorSwapchain.arraySize = static_cast<uint32_t>(m_viewConfigs.size());
        m_colorSwapchain.sampleCount = m_viewConfigs[0].recommendedSwapchainSampleCount;

        for (size_t i = 0; i < m_viewConfigs.size(); ++i) {
            const XrViewConfigurationView& viewConfig = m_viewConfigs[i];
            m_colorSwapchain.width =
                std::max(m_colorSwapchain.width, static_cast<int32_t>(viewConfig.recommendedImageRectWidth));
            m_colorSwapchain.height =
                std::max(m_colorSwapchain.height, static_cast<int32_t>(viewConfig.recommendedImageRectHeight));
            m_colorSwapchain.sampleCount =
                std::min(m_colorSwapchain.sampleCount, viewConfig.recommendedSwapchainSampleCount);
        }

        XrSwapchainCreateInfo createInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        createInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        createInfo.format = colorFormat;
        createInfo.sampleCount = m_colorSwapchain.sampleCount;
        createInfo.width = static_cast<uint32_t>(m_colorSwapchain.width);
        createInfo.height = static_cast<uint32_t>(m_colorSwapchain.height);
        createInfo.faceCount = 1;
        createInfo.arraySize = m_colorSwapchain.arraySize;
        createInfo.mipCount = 1;

        CheckXr(m_instance, xrCreateSwapchain(m_session, &createInfo, &m_colorSwapchain.handle), "xrCreateSwapchain");

        uint32_t imageCount = 0;
        CheckXr(m_instance,
                xrEnumerateSwapchainImages(m_colorSwapchain.handle, 0, &imageCount, nullptr),
                "xrEnumerateSwapchainImages(count)");
        m_colorSwapchain.images.resize(imageCount);
        for (XrSwapchainImageD3D11KHR& image : m_colorSwapchain.images) {
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
        }
        CheckXr(m_instance,
                xrEnumerateSwapchainImages(
                    m_colorSwapchain.handle,
                    imageCount,
                    &imageCount,
                    reinterpret_cast<XrSwapchainImageBaseHeader*>(m_colorSwapchain.images.data())),
                "xrEnumerateSwapchainImages");

        std::cout << "Stereo swapchain: "
                  << m_colorSwapchain.width << "x" << m_colorSwapchain.height
                  << " slices=" << m_colorSwapchain.arraySize
                  << " images=" << imageCount
                  << " samples=" << m_colorSwapchain.sampleCount << "\n";

        m_colorSwapchain.renderTargetViews.resize(imageCount);
        for (uint32_t imageIndex = 0; imageIndex < imageCount; ++imageIndex) {
            D3D11_TEXTURE2D_DESC textureDesc{};
            m_colorSwapchain.images[imageIndex].texture->GetDesc(&textureDesc);
            if (textureDesc.ArraySize < m_colorSwapchain.arraySize) {
                throw std::runtime_error("OpenXR runtime returned a swapchain texture with fewer array slices than requested.");
            }

            m_colorSwapchain.renderTargetViews[imageIndex].resize(m_colorSwapchain.arraySize);
            for (uint32_t slice = 0; slice < m_colorSwapchain.arraySize; ++slice) {
                CreateRenderTargetView(
                    m_colorSwapchain.images[imageIndex].texture,
                    static_cast<DXGI_FORMAT>(colorFormat),
                    slice,
                    m_colorSwapchain.renderTargetViews[imageIndex][slice].GetAddressOf());
            }
        }

        CreateDepthStencilForSwapchain(m_colorSwapchain);
    }

    int64_t SelectColorFormat(const std::vector<int64_t>& formats) const {
        constexpr DXGI_FORMAT preferredFormats[] = {
            DXGI_FORMAT_R8G8B8A8_UNORM,
            DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_FORMAT_R10G10B10A2_UNORM,
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
            DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
        };

        for (DXGI_FORMAT preferred : preferredFormats) {
            const auto it = std::find(formats.begin(), formats.end(), static_cast<int64_t>(preferred));
            if (it != formats.end()) {
                return *it;
            }
        }

        if (formats.empty()) {
            throw std::runtime_error("OpenXR runtime returned no swapchain formats.");
        }
        return formats.front();
    }

    void CreateRenderTargetView(
        ID3D11Texture2D* texture,
        DXGI_FORMAT requestedFormat,
        uint32_t arraySlice,
        ID3D11RenderTargetView** renderTargetView) {

        D3D11_TEXTURE2D_DESC textureDesc{};
        texture->GetDesc(&textureDesc);

        D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
        viewDesc.Format = TypedRenderTargetFormat(textureDesc.Format, requestedFormat);

        if (textureDesc.SampleDesc.Count > 1) {
            if (textureDesc.ArraySize > 1) {
                viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
                viewDesc.Texture2DMSArray.FirstArraySlice = arraySlice;
                viewDesc.Texture2DMSArray.ArraySize = 1;
            } else {
                viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
            }
        } else {
            if (textureDesc.ArraySize > 1) {
                viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                viewDesc.Texture2DArray.MipSlice = 0;
                viewDesc.Texture2DArray.FirstArraySlice = arraySlice;
                viewDesc.Texture2DArray.ArraySize = 1;
            } else {
                viewDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                viewDesc.Texture2D.MipSlice = 0;
            }
        }

        const HRESULT hr = m_device->CreateRenderTargetView(texture, &viewDesc, renderTargetView);
        if (FAILED(hr)) {
            std::ostringstream message;
            message << "ID3D11Device::CreateRenderTargetView failed: " << HrToString(hr)
                    << " resourceFormat=" << DxgiFormatName(textureDesc.Format)
                    << " (" << textureDesc.Format << ")"
                    << " requestedFormat=" << DxgiFormatName(requestedFormat)
                    << " (" << requestedFormat << ")"
                    << " viewFormat=" << DxgiFormatName(viewDesc.Format)
                    << " (" << viewDesc.Format << ")"
                    << " arraySlice=" << arraySlice
                    << " size=" << textureDesc.Width << "x" << textureDesc.Height
                    << " arraySize=" << textureDesc.ArraySize
                    << " samples=" << textureDesc.SampleDesc.Count
                    << " bindFlags=0x" << std::hex << textureDesc.BindFlags;
            throw std::runtime_error(message.str());
        }
    }

    void CreateDepthStencilForSwapchain(StereoSwapchain& swapchain) {
        D3D11_TEXTURE2D_DESC depthDesc{};
        depthDesc.Width = static_cast<UINT>(swapchain.width);
        depthDesc.Height = static_cast<UINT>(swapchain.height);
        depthDesc.MipLevels = 1;
        depthDesc.ArraySize = swapchain.arraySize;
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count = swapchain.sampleCount;
        depthDesc.SampleDesc.Quality = 0;
        depthDesc.Usage = D3D11_USAGE_DEFAULT;
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

        ComPtr<ID3D11Texture2D> depthTexture;
        ThrowIfFailed(m_device->CreateTexture2D(&depthDesc, nullptr, depthTexture.GetAddressOf()),
                      "ID3D11Device::CreateTexture2D(depth)");

        swapchain.depthStencilViews.resize(swapchain.arraySize);
        for (uint32_t slice = 0; slice < swapchain.arraySize; ++slice) {
            D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc{};
            viewDesc.Format = depthDesc.Format;
            if (swapchain.sampleCount > 1) {
                viewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;
                viewDesc.Texture2DMSArray.FirstArraySlice = slice;
                viewDesc.Texture2DMSArray.ArraySize = 1;
            } else {
                viewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
                viewDesc.Texture2DArray.MipSlice = 0;
                viewDesc.Texture2DArray.FirstArraySlice = slice;
                viewDesc.Texture2DArray.ArraySize = 1;
            }
            ThrowIfFailed(m_device->CreateDepthStencilView(
                              depthTexture.Get(),
                              &viewDesc,
                              swapchain.depthStencilViews[slice].GetAddressOf()),
                          "ID3D11Device::CreateDepthStencilView");
        }
    }

    void PollEvents() {
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(m_instance, &event) == XR_SUCCESS) {
            switch (event.type) {
            case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
                HandleSessionStateChanged(*reinterpret_cast<const XrEventDataSessionStateChanged*>(&event));
                break;
            case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
                m_exitRequested = true;
                break;
            case XR_TYPE_EVENT_DATA_EVENTS_LOST: {
                const auto& eventsLost = *reinterpret_cast<const XrEventDataEventsLost*>(&event);
                std::cout << "OpenXR events lost: " << eventsLost.lostEventCount << "\n";
                break;
            }
            default:
                break;
            }
            event = {XR_TYPE_EVENT_DATA_BUFFER};
        }
    }

    void HandleSessionStateChanged(const XrEventDataSessionStateChanged& event) {
        if (event.session != m_session) {
            return;
        }

        m_sessionState = event.state;
        switch (m_sessionState) {
        case XR_SESSION_STATE_READY: {
            XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO};
            beginInfo.primaryViewConfigurationType = m_viewConfigType;
            CheckXr(m_instance, xrBeginSession(m_session, &beginInfo), "xrBeginSession");
            m_sessionRunning = true;
            break;
        }
        case XR_SESSION_STATE_STOPPING:
            m_sessionRunning = false;
            CheckXr(m_instance, xrEndSession(m_session), "xrEndSession");
            break;
        case XR_SESSION_STATE_EXITING:
        case XR_SESSION_STATE_LOSS_PENDING:
            m_exitRequested = true;
            break;
        default:
            break;
        }
    }

    void RenderFrame() {
        XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frameState{XR_TYPE_FRAME_STATE};
        CheckXr(m_instance, xrWaitFrame(m_session, &waitInfo, &frameState), "xrWaitFrame");

        XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        CheckXr(m_instance, xrBeginFrame(m_session, &beginInfo), "xrBeginFrame");

        std::vector<XrCompositionLayerBaseHeader*> layers;
        XrCompositionLayerProjection projectionLayer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        std::vector<XrCompositionLayerProjectionView> projectionViews(m_views.size(), {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});

        if (frameState.shouldRender == XR_TRUE) {
            XrViewState viewState{XR_TYPE_VIEW_STATE};
            XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
            locateInfo.viewConfigurationType = m_viewConfigType;
            locateInfo.displayTime = frameState.predictedDisplayTime;
            locateInfo.space = m_appSpace;

            for (XrView& view : m_views) {
                view.type = XR_TYPE_VIEW;
            }

            uint32_t viewCount = 0;
            CheckXr(m_instance,
                    xrLocateViews(
                        m_session,
                        &locateInfo,
                        &viewState,
                        static_cast<uint32_t>(m_views.size()),
                        &viewCount,
                        m_views.data()),
                    "xrLocateViews");

            if (viewCount == m_views.size() &&
                (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0 &&
                (viewState.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) != 0) {
                UpdateGazeMarker(frameState.predictedDisplayTime, m_views[0].pose);

                RenderSwapchainViews(viewCount, projectionViews);

                projectionLayer.space = m_appSpace;
                projectionLayer.viewCount = static_cast<uint32_t>(projectionViews.size());
                projectionLayer.views = projectionViews.data();
                layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&projectionLayer));
            }
        }

        XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
        endInfo.displayTime = frameState.predictedDisplayTime;
        endInfo.environmentBlendMode = m_environmentBlendMode;
        endInfo.layerCount = static_cast<uint32_t>(layers.size());
        endInfo.layers = layers.empty() ? nullptr : layers.data();
        CheckXr(m_instance, xrEndFrame(m_session, &endInfo), "xrEndFrame");
    }

    void UpdateGazeMarker(XrTime predictedDisplayTime, const XrPosef& fallbackViewPose) {
        XrPosef sourcePose = fallbackViewPose;
        bool usingEyeGaze = false;

        if (m_eyeActionReady) {
            XrActiveActionSet activeActionSet{};
            activeActionSet.actionSet = m_eyeActionSet;
            activeActionSet.subactionPath = XR_NULL_PATH;

            XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
            syncInfo.countActiveActionSets = 1;
            syncInfo.activeActionSets = &activeActionSet;

            const XrResult syncResult = xrSyncActions(m_session, &syncInfo);
            if (XR_SUCCEEDED(syncResult)) {
                XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
                getInfo.action = m_eyePoseAction;
                getInfo.subactionPath = m_eyePath;

                XrActionStatePose poseState{XR_TYPE_ACTION_STATE_POSE};
                const XrResult stateResult = xrGetActionStatePose(m_session, &getInfo, &poseState);
                if (XR_SUCCEEDED(stateResult) && poseState.isActive == XR_TRUE) {
                    XrEyeGazeSampleTimeEXT sampleTime{XR_TYPE_EYE_GAZE_SAMPLE_TIME_EXT};
                    XrSpaceLocation gazeLocation{XR_TYPE_SPACE_LOCATION};
                    gazeLocation.next = &sampleTime;

                    const XrResult locateResult =
                        xrLocateSpace(m_eyeSpace, m_appSpace, predictedDisplayTime, &gazeLocation);
                    if (XR_SUCCEEDED(locateResult) &&
                        (gazeLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0) {
                        sourcePose.orientation = gazeLocation.pose.orientation;
                        if ((gazeLocation.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0) {
                            sourcePose.position = gazeLocation.pose.position;
                        }
                        usingEyeGaze = true;
                    }
                }
            }
        }

        const XrVector3f forward = RotateDirection(sourcePose.orientation, {0.0f, 0.0f, -1.0f});
        const XrVector3f markerPosition = AddScaled(sourcePose.position, forward, kGazeDistanceMeters);

        m_gazeMarker = {};
        m_gazeMarker.center[0] = markerPosition.x;
        m_gazeMarker.center[1] = markerPosition.y;
        m_gazeMarker.center[2] = markerPosition.z;
        m_gazeMarker.radius = usingEyeGaze ? 0.055f : 0.045f;
        if (usingEyeGaze) {
            m_gazeMarker.color[0] = 0.20f;
            m_gazeMarker.color[1] = 0.95f;
            m_gazeMarker.color[2] = 0.55f;
            m_gazeMarker.color[3] = 1.0f;
        } else {
            m_gazeMarker.color[0] = 1.0f;
            m_gazeMarker.color[1] = 0.68f;
            m_gazeMarker.color[2] = 0.20f;
            m_gazeMarker.color[3] = 1.0f;
        }
    }

    void RenderSwapchainViews(
        uint32_t viewCount,
        std::vector<XrCompositionLayerProjectionView>& projectionViews) {
        uint32_t imageIndex = 0;
        XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        CheckXr(m_instance, xrAcquireSwapchainImage(m_colorSwapchain.handle, &acquireInfo, &imageIndex),
                "xrAcquireSwapchainImage");

        XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        waitInfo.timeout = XR_INFINITE_DURATION;
        CheckXr(m_instance, xrWaitSwapchainImage(m_colorSwapchain.handle, &waitInfo), "xrWaitSwapchainImage");

        for (uint32_t viewIndex = 0; viewIndex < viewCount; ++viewIndex) {
            m_renderer.RenderView(
                m_colorSwapchain.renderTargetViews[imageIndex][viewIndex].Get(),
                m_colorSwapchain.depthStencilViews[viewIndex].Get(),
                static_cast<uint32_t>(m_colorSwapchain.width),
                static_cast<uint32_t>(m_colorSwapchain.height),
                m_views[viewIndex].pose,
                m_views[viewIndex].fov,
                m_dots,
                &m_gazeMarker);

            XrCompositionLayerProjectionView& projectionView = projectionViews[viewIndex];
            projectionView.pose = m_views[viewIndex].pose;
            projectionView.fov = m_views[viewIndex].fov;
            projectionView.subImage.swapchain = m_colorSwapchain.handle;
            projectionView.subImage.imageRect.offset = {0, 0};
            projectionView.subImage.imageRect.extent = {m_colorSwapchain.width, m_colorSwapchain.height};
            projectionView.subImage.imageArrayIndex = viewIndex;
        }

        XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        CheckXr(m_instance, xrReleaseSwapchainImage(m_colorSwapchain.handle, &releaseInfo), "xrReleaseSwapchainImage");
    }

    void Cleanup() {
        if (m_colorSwapchain.handle != XR_NULL_HANDLE) {
            xrDestroySwapchain(m_colorSwapchain.handle);
            m_colorSwapchain.handle = XR_NULL_HANDLE;
        }
        if (m_eyeSpace != XR_NULL_HANDLE) {
            xrDestroySpace(m_eyeSpace);
            m_eyeSpace = XR_NULL_HANDLE;
        }
        if (m_appSpace != XR_NULL_HANDLE) {
            xrDestroySpace(m_appSpace);
            m_appSpace = XR_NULL_HANDLE;
        }
        if (m_session != XR_NULL_HANDLE) {
            xrDestroySession(m_session);
            m_session = XR_NULL_HANDLE;
        }
        if (m_eyeActionSet != XR_NULL_HANDLE) {
            xrDestroyActionSet(m_eyeActionSet);
            m_eyeActionSet = XR_NULL_HANDLE;
        }
        if (m_instance != XR_NULL_HANDLE) {
            xrDestroyInstance(m_instance);
            m_instance = XR_NULL_HANDLE;
        }
    }

    XrInstance m_instance = XR_NULL_HANDLE;
    XrSystemId m_systemId = XR_NULL_SYSTEM_ID;
    XrSession m_session = XR_NULL_HANDLE;
    XrSpace m_appSpace = XR_NULL_HANDLE;

    XrSessionState m_sessionState = XR_SESSION_STATE_UNKNOWN;
    XrViewConfigurationType m_viewConfigType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrEnvironmentBlendMode m_environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;

    bool m_sessionRunning = false;
    bool m_exitRequested = false;
    bool m_eyeExtensionEnabled = false;
    bool m_supportsEyeGaze = false;
    bool m_eyeActionReady = false;

    XrPath m_eyePath = XR_NULL_PATH;
    XrActionSet m_eyeActionSet = XR_NULL_HANDLE;
    XrAction m_eyePoseAction = XR_NULL_HANDLE;
    XrSpace m_eyeSpace = XR_NULL_HANDLE;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;

    std::vector<XrViewConfigurationView> m_viewConfigs;
    std::vector<XrView> m_views;
    StereoSwapchain m_colorSwapchain;
    std::vector<DotInstance> m_dots;
    DotInstance m_gazeMarker{};

    D3D11Renderer m_renderer;
};

} // namespace

int main() {
    try {
        std::cout << std::unitbuf;
        EyeGazeApp app;
        app.Run();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << "\n";
        return 1;
    }
}
