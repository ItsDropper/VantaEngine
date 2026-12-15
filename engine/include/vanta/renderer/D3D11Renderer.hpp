#pragma once

#include "vanta/math/Math.hpp"

#include "vanta/renderer/AdaptiveWorldBudget.hpp"
#include "vanta/renderer/EnvironmentLighting.hpp"
#include "vanta/renderer/SceneGeometry.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace vanta
{
[[nodiscard]] bool ValidateD3D11SceneShader(std::string& error);

class D3D11Renderer final
{
public:
    D3D11Renderer() = default;
    ~D3D11Renderer() = default;

    D3D11Renderer(const D3D11Renderer&) = delete;
    D3D11Renderer& operator=(const D3D11Renderer&) = delete;

    [[nodiscard]] bool Initialize(HWND window, int width, int height);
    [[nodiscard]] bool Resize(int width, int height);
    void Render(float elapsedSeconds, float cameraX, float cameraY, float cameraZ, float cameraYaw, float cameraPitch,
                const renderer::SceneFrame* submittedScene = nullptr);
    [[nodiscard]] bool Render(const renderer::SceneFrame& submittedScene);
    // The discard swap chain does not preserve contents across Present, so a copy is
    // retained only after a caller opts in (capture and diagnostics tooling).
    void EnableFrameReadback() noexcept { m_retainPresentedFrame = true; }
    [[nodiscard]] bool ReadbackPresentedFrame(std::vector<std::uint8_t>& bgra,
        UINT& width, UINT& height, std::string& error);
    [[nodiscard]] bool IsDeviceLost() const noexcept { return m_deviceLost; }

private:
    static constexpr UINT kGpuProfileFrameCount = 3;
    struct GpuProfileFrame
    {
        Microsoft::WRL::ComPtr<ID3D11Query> disjoint;
        Microsoft::WRL::ComPtr<ID3D11Query> start;
        Microsoft::WRL::ComPtr<ID3D11Query> end;
        bool pending = false;
    };
    void ConsumeGpuProfile(UINT frameIndex) noexcept;

    struct GpuModelMaterial
    {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> diffuse;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> normal;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> roughness;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> metallic;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ambientOcclusion;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> emissive;
        UINT advancedTextureFlags[4] = {};
        float baseColor[4] = {1.0F, 1.0F, 1.0F, 1.0F};
        float roughnessFactor = 0.8F;
        float metallicFactor = 0.0F;
        UINT textureFlags[4] = {};
    };
    struct GpuSubmesh
    {
        UINT firstIndex = 0;
        UINT indexCount = 0;
        UINT materialIndex = 0;
    };

    struct ForestDrawChunk
    {
        std::array<UINT, 3> startIndex{};
        std::array<UINT, 3> indexCount{};
        float centerX = 0.0F;
        float centerY = 0.0F;
        float centerZ = 0.0F;
        float radius = 20.0F;
    };

    [[nodiscard]] bool CreateRenderTarget();
    [[nodiscard]] bool CreateTemporalTargets();
    [[nodiscard]] bool CreateDepthTarget();
    [[nodiscard]] bool CreateShadowResources();
    [[nodiscard]] bool CreatePipeline();

    Microsoft::WRL::ComPtr<IDXGISwapChain> m_swapChain;
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_renderTarget;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_hdrTexture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_hdrRenderTarget;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_hdrShaderResource;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_postProcessPixelShader;
    std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 2> m_historyTextures;
    std::array<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>, 2> m_historyRenderTargets;
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 2> m_historyShaderResources;
    std::uint64_t m_frameIndex = 0;
    UINT m_historyWriteIndex = 0;
    bool m_historyValid = false;
    float m_previousCameraX = 0.0F;
    float m_previousCameraY = 0.0F;
    float m_previousCameraZ = 0.0F;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_postProcessTemporalBuffer;
    math::Mat4 m_previousViewProjection = math::Mat4::Identity();
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_depthTexture;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> m_depthStencil;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_depthShaderResource;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_shadowTexture;
    std::array<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>, 3> m_shadowDepthStencil;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_shadowShaderResource;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_shadowSampler;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_shadowRasterizerState;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_depthState;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_transparentDepthState;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_alphaBlendState;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rasterizerState;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_singleSidedRasterizerState;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vertexShader;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_shadowVertexShader;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> m_shadowInputLayout;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_pixelShader;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_skyVertexShader;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_skyPixelShader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_skyConstantsBuffer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_skyDepthState;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> m_inputLayout;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_vertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_indexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_modelVertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_modelIndexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_terrainVertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_terrainIndexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_forestVertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_forestIndexBuffer;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_grassAlbedoTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_rockAlbedoTexture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_woodAlbedoTexture;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_textureSampler;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_sceneConstants;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_submittedVertexBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_submittedIndexBuffer;
    UINT m_submittedVertexBufferCapacity = 0;
    UINT m_submittedIndexBufferCapacity = 0;
    UINT m_modelIndexCount = 0;
    renderer::SubmittedSceneGeometryCache m_submittedGeometryCache;
    renderer::EnvironmentSettings m_cachedEnvironmentSettings{};
    const renderer::HdrEnvironmentImage* m_cachedEnvironmentMap = nullptr;
    renderer::EnvironmentLighting m_cachedEnvironmentLighting{};
    renderer::EnvironmentLighting m_emptyEnvironmentLighting{};
    bool m_environmentLightingCacheValid = false;
    std::uint64_t m_submittedGeometryUploadedRevision = 0;
    std::vector<GpuModelMaterial> m_submittedMaterials;
    std::vector<GpuModelMaterial> m_modelMaterials;
    std::vector<GpuSubmesh> m_modelSubmeshes;
    UINT m_terrainIndexCount = 0;
    UINT m_forestIndexCount = 0;
    std::vector<ForestDrawChunk> m_forestChunks;

    renderer::AdaptiveWorldBudget m_worldBudget;
    std::array<GpuProfileFrame, kGpuProfileFrameCount> m_gpuProfileFrames{};
    std::uint64_t m_gpuProfileFrameNumber = 0;
    double m_gpuProfileAccumulatedMs = 0.0;
    UINT m_gpuProfileSampleCount = 0;
    bool m_deviceLost = false;
    bool m_retainPresentedFrame = false;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_presentedCopy;
    bool m_lastFrameSucceeded = false;
    UINT m_width = 0;
    UINT m_height = 0;
};
} // namespace vanta
