#pragma once

#include "vanta/assets/ObjLoader.hpp"
#include "vanta/math/Math.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace vanta::renderer
{
struct HdrEnvironmentImage;
template <typename Tag>
struct ResourceHandle
{
    static constexpr std::uint32_t kInvalidIndex = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t index = kInvalidIndex;
    std::uint32_t generation = 0;

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return index != kInvalidIndex && generation != 0;
    }
    [[nodiscard]] constexpr bool operator==(const ResourceHandle&) const noexcept = default;
};

struct MeshTag;
struct MaterialTag;
struct InstanceTag;
using MeshHandle = ResourceHandle<MeshTag>;
using MaterialHandle = ResourceHandle<MaterialTag>;
using InstanceHandle = ResourceHandle<InstanceTag>;

struct MeshDescription
{
    std::vector<assets::ModelVertex> vertices;
    std::vector<std::uint32_t> indices;
};

enum class MaterialAlphaMode : std::uint8_t
{
    Opaque,
    Mask,
    Blend
};

struct MaterialDescription
{
    math::Vec3 baseColor{1.0F, 1.0F, 1.0F};
    float roughness = 0.8F;
    float metallic = 0.0F;
    math::Vec3 emissive{};
    float normalScale = 1.0F;
    float occlusionStrength = 1.0F;
    float alphaCutoff = 0.5F;
    MaterialAlphaMode alphaMode = MaterialAlphaMode::Opaque;
    bool doubleSided = false;
    std::filesystem::path baseColorTexture;
    std::filesystem::path normalTexture;
    std::filesystem::path roughnessTexture;
    std::filesystem::path metallicTexture;
    std::filesystem::path ambientOcclusionTexture;
    std::filesystem::path emissiveTexture;
    bool packedMetallicRoughness = false;
    bool terrain = false;
    bool snowSurface = false;
};

struct EnvironmentSettings
{
    bool enabled = false;
    math::Vec3 sunDirection{-0.45F, 0.28F, -0.85F};
    math::Vec3 sunColor{1.0F, 0.88F, 0.72F};
    float sunIntensity = 2.4F;
    math::Vec3 ambientColor{0.32F, 0.42F, 0.56F};
    float ambientIntensity = 0.9F;
    math::Vec3 fogColor{0.55F, 0.66F, 0.78F};
    float fogDensity = 0.0035F;
    float fogStart = 40.0F;
    float windDirectionX = 0.914F;
    float windDirectionZ = 0.406F;
    float windStrength = 0.06F;
};

inline constexpr std::uint32_t MaximumPointLightsPerFrame = 8U;

struct PointLight final
{
    math::Vec3 position{};
    float range = 0.0F;
    math::Vec3 color{1.0F, 1.0F, 1.0F};
    float intensity = 0.0F;
};

// One boot print pressed into snow. The terrain shader renders it analytically in world space, so it
// stays razor sharp at any distance from the camera and costs no texture memory.
inline constexpr std::uint32_t MaximumSnowFootprintsPerFrame = 64U;

struct SnowFootprint final
{
    float x = 0.0F;
    float z = 0.0F;
    // Direction the boot points in, radians about +Y measured from +X toward +Z.
    float yaw = 0.0F;
    // Print depth in metres at the heel; <= 0 disables the slot.
    float depth = 0.0F;
};

struct PostProcessSettings
{
    // Exposure compensation in photographic stops (EV).
    float exposureCompensationEV = 0.0F;
    // Screen-space ambient occlusion strength in [0, 1].
    float ambientOcclusionStrength = 0.55F;
    // Bloom contribution and linear HDR luminance threshold.
    float bloomIntensity = 0.45F;
    float bloomThreshold = 1.0F;
    // Restrained camera response applied after tone mapping. Contrast pivots on mid grey; saturation
    // 1 is neutral; vignette is the corner darkening fraction; grain is the noise amplitude.
    float contrast = 1.06F;
    float saturation = 0.94F;
    float vignette = 0.16F;
    float filmGrain = 0.010F;
};

struct FrameView
{
    math::Mat4 view = math::Mat4::Identity();
    math::Mat4 projection = math::Mat4::Identity();
    math::Vec3 cameraPosition{};
    float elapsedSeconds = 0.0F;
    std::uint64_t frameNumber = 0;
    EnvironmentSettings environment{};
    // Immutable decoded Radiance image; retained by SceneFrame snapshots and cached by renderers.
    std::shared_ptr<const HdrEnvironmentImage> environmentMap;
    PostProcessSettings postProcess{};
    std::array<PointLight, MaximumPointLightsPerFrame> pointLights{};
    std::uint32_t pointLightCount = 0U;
    std::array<SnowFootprint, MaximumSnowFootprintsPerFrame> snowFootprints{};
    std::uint32_t snowFootprintCount = 0U;
};

[[nodiscard]] bool ValidateFrameView(const FrameView& view, std::string& error);

struct MeshResource
{
    std::vector<assets::ModelVertex> vertices;
    std::vector<std::uint32_t> indices;
};

struct MaterialResource
{
    MaterialDescription description;
};

struct DrawItem
{
    std::shared_ptr<const MeshResource> mesh;
    std::shared_ptr<const MaterialResource> material;
    math::Mat4 world = math::Mat4::Identity();
};

struct SceneFrame
{
    FrameView view;
    std::vector<DrawItem> draws;
    // Changes only when mesh/material resources are created, destroyed, or cleared.
    std::uint64_t resourceRevision = 0;
};

// Game-owned, renderer-independent render submission. Meshes and materials are immutable
// after creation; instances own only references and transforms. A frame snapshot retains
// shared ownership of submitted resources until the renderer has finished consuming it.
class SceneSubmission final
{
public:
    SceneSubmission();

    [[nodiscard]] MeshHandle CreateMesh(MeshDescription description);
    [[nodiscard]] bool DestroyMesh(MeshHandle handle) noexcept;
    [[nodiscard]] bool Contains(MeshHandle handle) const noexcept;

    [[nodiscard]] MaterialHandle CreateMaterial(MaterialDescription description);
    [[nodiscard]] bool DestroyMaterial(MaterialHandle handle) noexcept;
    [[nodiscard]] bool Contains(MaterialHandle handle) const noexcept;

    [[nodiscard]] InstanceHandle CreateInstance(
        MeshHandle mesh, MaterialHandle material,
        const math::Mat4& world = math::Mat4::Identity());
    [[nodiscard]] bool DestroyInstance(InstanceHandle handle) noexcept;
    [[nodiscard]] bool SetResources(InstanceHandle handle, MeshHandle mesh, MaterialHandle material) noexcept;
    [[nodiscard]] bool SetTransform(InstanceHandle handle, const math::Mat4& world) noexcept;
    [[nodiscard]] bool SetVisible(InstanceHandle handle, bool visible) noexcept;
    [[nodiscard]] bool Contains(InstanceHandle handle) const noexcept;

    [[nodiscard]] SceneFrame BuildFrame(const FrameView& view) const;
    // Reuses caller-owned draw storage to avoid allocating a fresh vector every frame.
    void BuildFrame(const FrameView& view, SceneFrame& output) const;
    void Clear() noexcept;

    [[nodiscard]] std::size_t MeshCount() const noexcept { return m_meshCount; }
    [[nodiscard]] std::size_t MaterialCount() const noexcept { return m_materialCount; }
    [[nodiscard]] std::size_t InstanceCount() const noexcept { return m_instanceCount; }
    [[nodiscard]] std::size_t VisibleInstanceCount() const noexcept { return m_visibleInstances.size(); }

private:
    template <typename Resource>
    struct ResourceSlot
    {
        std::shared_ptr<const Resource> resource;
        std::uint32_t generation = 1;
    };

    struct InstanceSlot
    {
        MeshHandle mesh{};
        MaterialHandle material{};
        math::Mat4 world = math::Mat4::Identity();
        std::uint32_t generation = 1;
        bool occupied = false;
        bool visible = true;
        std::uint32_t visiblePosition = InstanceHandle::kInvalidIndex;
        std::uint32_t nextFreeIndex = InstanceHandle::kInvalidIndex;
    };

    [[nodiscard]] static bool IsFinite(const math::Mat4& matrix) noexcept;
    [[nodiscard]] static bool IsValidWorldTransform(const math::Mat4& matrix) noexcept;
    [[nodiscard]] static bool IsValid(const MaterialDescription& description) noexcept;
    [[nodiscard]] const MeshResource* Find(MeshHandle handle) const noexcept;
    [[nodiscard]] const MaterialResource* Find(MaterialHandle handle) const noexcept;
    [[nodiscard]] InstanceSlot* Find(InstanceHandle handle) noexcept;
    [[nodiscard]] const InstanceSlot* Find(InstanceHandle handle) const noexcept;

    std::deque<ResourceSlot<MeshResource>> m_meshes;
    std::deque<ResourceSlot<MaterialResource>> m_materials;
    std::deque<InstanceSlot> m_instances;
    // Dense list of occupied, visible instance indices. Visibility changes use swap-remove.
    std::vector<std::uint32_t> m_visibleInstances;
    std::size_t m_meshCount = 0;
    std::size_t m_materialCount = 0;
    std::size_t m_instanceCount = 0;
    std::uint32_t m_freeInstanceHead = InstanceHandle::kInvalidIndex;
    std::uint64_t m_resourceRevision = 0;
};
} // namespace vanta::renderer
