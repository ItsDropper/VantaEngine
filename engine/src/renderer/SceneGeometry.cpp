#include "vanta/renderer/SceneGeometry.hpp"

#include <algorithm>
#include <array>

#include <cmath>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>

namespace vanta::renderer
{
namespace
{
bool IsValidSubmittedWorldTransform(const math::Mat4& world) noexcept
{
    for (const float value : world.elements)
    {
        if (!std::isfinite(value))
            return false;
    }
    const float a = world.At(0, 0), b = world.At(0, 1), c = world.At(0, 2);
    const float d = world.At(1, 0), e = world.At(1, 1), f = world.At(1, 2);
    const float g = world.At(2, 0), h = world.At(2, 1), i = world.At(2, 2);
    const float determinant = a * (e * i - f * h) - b * (d * i - f * g) +
        c * (d * h - e * g);
    return std::isfinite(determinant) && std::abs(determinant) > 1.0e-8F &&
        std::abs(world.At(3, 0)) <= 1.0e-6F &&
        std::abs(world.At(3, 1)) <= 1.0e-6F &&
        std::abs(world.At(3, 2)) <= 1.0e-6F &&
        std::abs(world.At(3, 3) - 1.0F) <= 1.0e-6F;
}

std::string MaterialTextureKey(const MaterialDescription& material)
{
    const std::array<const std::filesystem::path*, 6> paths = {
        &material.baseColorTexture, &material.normalTexture, &material.roughnessTexture,
        &material.metallicTexture, &material.ambientOcclusionTexture,
        &material.emissiveTexture
    };
    std::string key;
    for (const std::filesystem::path* path : paths)
    {
        const std::string value = path->generic_string();
        key += std::to_string(value.size());
        key.push_back(':');
        key += value;
    }
    return key;
}

bool AppendSubmittedMeshlets(
    const MeshResource& mesh,
    const std::uint32_t firstVertex,
    SubmittedSceneGeometry& output,
    std::string& error)
{
    MeshletData meshlets;
    if (!BuildMeshlets(mesh.vertices, mesh.indices, meshlets, error))
        return false;

    MeshletDrawData drawData;
    if (!BuildMeshletDrawData(mesh.vertices, meshlets, drawData, error))
        return false;

    MeshletHierarchy hierarchy;
    if (!BuildMeshletHierarchy(meshlets, hierarchy, error))
        return false;
    GpuMeshletHierarchy gpuHierarchy;
    if (!BuildGpuMeshletHierarchy(hierarchy, gpuHierarchy, error))
        return false;

    if (output.meshletIndices.size() > std::numeric_limits<std::uint32_t>::max() ||
        drawData.indices.size() > std::numeric_limits<std::uint32_t>::max() - output.meshletIndices.size() ||
        output.meshletDraws.size() > std::numeric_limits<std::uint32_t>::max() ||
        drawData.draws.size() > std::numeric_limits<std::uint32_t>::max() - output.meshletDraws.size())
    {
        error = "Submitted meshlet data exceeds 32-bit draw range limits.";
        return false;
    }

    if (output.meshletHierarchyNodes.size() > UINT32_MAX || gpuHierarchy.nodes.size() > UINT32_MAX - output.meshletHierarchyNodes.size() ||
        output.meshletHierarchyChildren.size() > UINT32_MAX || gpuHierarchy.childIndices.size() > UINT32_MAX - output.meshletHierarchyChildren.size() ||
        output.meshletHierarchyMeshlets.size() > UINT32_MAX || gpuHierarchy.meshletIndices.size() > UINT32_MAX - output.meshletHierarchyMeshlets.size())
    {
        error = "Submitted meshlet hierarchy exceeds 32-bit GPU buffer limits.";
        return false;
    }
    const std::uint32_t firstIndex = static_cast<std::uint32_t>(output.meshletIndices.size());
    const std::uint32_t firstDraw = static_cast<std::uint32_t>(output.meshletDraws.size());
    const std::uint32_t firstNode = static_cast<std::uint32_t>(output.meshletHierarchyNodes.size());
    const std::uint32_t firstChild = static_cast<std::uint32_t>(output.meshletHierarchyChildren.size());
    const std::uint32_t firstHierarchyMeshlet = static_cast<std::uint32_t>(output.meshletHierarchyMeshlets.size());
    for (const std::uint32_t index : drawData.indices)
    {
        if (index > std::numeric_limits<std::uint32_t>::max() - firstVertex)
        {
            error = "Submitted meshlet vertex rebase exceeds 32-bit index limits.";
            return false;
        }
        output.meshletIndices.push_back(firstVertex + index);
    }
    for (MeshletDrawDescriptor descriptor : drawData.draws)
    {
        if (descriptor.firstIndex > std::numeric_limits<std::uint32_t>::max() - firstIndex)
        {
            error = "Submitted meshlet index offset exceeds 32-bit limits.";
            return false;
        }
        descriptor.firstIndex += firstIndex;
        output.meshletDraws.push_back(descriptor);
    }

    output.meshletBatches.push_back({
        firstDraw,
        static_cast<std::uint32_t>(drawData.draws.size()),
        firstIndex,
        static_cast<std::uint32_t>(drawData.indices.size())
    });
    for (GpuMeshletHierarchyNode node : gpuHierarchy.nodes)
    {
        if (node.childRange[1] != 0U) node.childRange[0] += firstChild;
        if (node.meshletRange[1] != 0U) node.meshletRange[0] += firstHierarchyMeshlet;
        output.meshletHierarchyNodes.push_back(node);
    }
    for (const std::uint32_t child : gpuHierarchy.childIndices) output.meshletHierarchyChildren.push_back(firstNode + child);
    for (const std::uint32_t meshlet : gpuHierarchy.meshletIndices) output.meshletHierarchyMeshlets.push_back(firstDraw + meshlet);
    output.meshletHierarchyBatches.push_back({firstNode + gpuHierarchy.rootNode, firstNode,
        static_cast<std::uint32_t>(gpuHierarchy.nodes.size()), firstChild,
        static_cast<std::uint32_t>(gpuHierarchy.childIndices.size()), firstHierarchyMeshlet,
        static_cast<std::uint32_t>(gpuHierarchy.meshletIndices.size())});
    error.clear();
    return true;
}

} // namespace

namespace
{
// Clip-space half-spaces of one view, expressed in world space. Extracting them once
// per pass avoids a full matrix product for every instance.
struct ClipPlanes
{
    float plane[6][4]{};

    explicit ClipPlanes(const math::Mat4& m) noexcept
    {
        // D3D clip volume: -w<=x<=w, -w<=y<=w, 0<=z<=w.
        for (int column = 0; column < 4; ++column)
        {
            const float x = m.At(0, column), y = m.At(1, column);
            const float z = m.At(2, column), w = m.At(3, column);
            plane[0][column] = w + x;
            plane[1][column] = w - x;
            plane[2][column] = w + y;
            plane[3][column] = w - y;
            plane[4][column] = z;
            plane[5][column] = w - z;
        }
    }
};

bool IsDrawInside(const SubmittedDrawRange& draw, const ClipPlanes& clip) noexcept
{
    const math::Mat4& world = draw.world;
    const float local[3] = {
        (draw.localBoundsMin.x + draw.localBoundsMax.x) * 0.5F,
        (draw.localBoundsMin.y + draw.localBoundsMax.y) * 0.5F,
        (draw.localBoundsMin.z + draw.localBoundsMax.z) * 0.5F};
    const float extent[3] = {
        (draw.localBoundsMax.x - draw.localBoundsMin.x) * 0.5F,
        (draw.localBoundsMax.y - draw.localBoundsMin.y) * 0.5F,
        (draw.localBoundsMax.z - draw.localBoundsMin.z) * 0.5F};

    // World-space center and half-axes of the oriented bounding box.
    float center[3];
    float axis[3][3];
    for (int row = 0; row < 3; ++row)
    {
        center[row] = world.At(row, 0) * local[0] + world.At(row, 1) * local[1] +
            world.At(row, 2) * local[2] + world.At(row, 3);
        for (int column = 0; column < 3; ++column)
            axis[column][row] = world.At(row, column) * extent[column];
    }

    for (const auto& p : clip.plane)
    {
        const float distance = p[0] * center[0] + p[1] * center[1] + p[2] * center[2] + p[3];
        const float radius =
            std::abs(p[0] * axis[0][0] + p[1] * axis[0][1] + p[2] * axis[0][2]) +
            std::abs(p[0] * axis[1][0] + p[1] * axis[1][1] + p[2] * axis[1][2]) +
            std::abs(p[0] * axis[2][0] + p[1] * axis[2][1] + p[2] * axis[2][2]);
        // A non-finite sum compares false, so a degenerate bound stays visible.
        if (distance + radius < 0.0F)
            return false;
    }
    return true;
}
} // namespace

bool IsSubmittedDrawVisible(
    const SubmittedDrawRange& draw, const math::Mat4& viewProjection) noexcept
{
    return IsDrawInside(draw, ClipPlanes(viewProjection));
}

bool BuildSubmittedInstanceStreams(
    const SubmittedSceneGeometry& geometry,
    const math::Mat4& shadowViewProjection,
    const math::Mat4& sceneViewProjection,
    SubmittedInstanceStreams& output,
    std::string& error,
    const bool includeSceneInstances)
{
    // Retain vector capacity across frames. D3D12 keeps these streams as renderer-owned
    // scratch storage, so clearing must not release their allocations every frame.
    output.shadowTransforms.clear();
    output.sceneTransforms.clear();
    output.shadowBatches.clear();
    output.sceneBatches.clear();
    output.shadowTransforms.reserve(geometry.draws.size() + 1U);
    output.shadowTransforms.push_back(math::Mat4::Identity());
    if (includeSceneInstances) {
        output.sceneTransforms.reserve(geometry.draws.size() + 1U);
        output.sceneTransforms.push_back(math::Mat4::Identity());
    }
    output.shadowBatches.reserve(geometry.batches.size());
    if (includeSceneInstances)
        output.sceneBatches.reserve(geometry.batches.size());

    const ClipPlanes shadowClip(shadowViewProjection);
    const ClipPlanes sceneClip(sceneViewProjection);

    // The GPU buffer stores the complete shadow stream before the scene stream.
    // Finish the shadow stream before calculating any scene batch's absolute offset.
    for (std::size_t batchIndex = 0; batchIndex < geometry.batches.size(); ++batchIndex) {
        const SubmittedSceneBatch& batch = geometry.batches[batchIndex];
        const std::size_t firstInstance = output.shadowTransforms.size();
        for (const std::uint32_t drawIndex : batch.drawIndices) {
            if (drawIndex >= geometry.draws.size()) {
                error = "Submitted scene batch references a missing draw while building shadow instances.";
                output.shadowTransforms.clear();
                output.sceneTransforms.clear();
                output.shadowBatches.clear();
                output.sceneBatches.clear();
                return false;
            }
            const SubmittedDrawRange& draw = geometry.draws[drawIndex];
            if (IsDrawInside(draw, shadowClip))
                output.shadowTransforms.push_back(draw.world);
        }
        const std::size_t instanceCount = output.shadowTransforms.size() - firstInstance;
        if (instanceCount != 0U) {
            if (firstInstance > std::numeric_limits<std::uint32_t>::max() ||
                instanceCount > std::numeric_limits<std::uint32_t>::max()) {
                error = "Submitted shadow instance stream exceeds 32-bit batch limits.";
                output.shadowTransforms.clear();
                output.sceneTransforms.clear();
                output.shadowBatches.clear();
                output.sceneBatches.clear();
                return false;
            }
            output.shadowBatches.push_back({
                static_cast<std::uint32_t>(batchIndex),
                static_cast<std::uint32_t>(firstInstance),
                static_cast<std::uint32_t>(instanceCount)
            });
        }
    }

    if (includeSceneInstances) {
        const std::size_t sceneStreamBase = output.shadowTransforms.size();
        for (std::size_t batchIndex = 0; batchIndex < geometry.batches.size(); ++batchIndex) {
            const SubmittedSceneBatch& batch = geometry.batches[batchIndex];
            const std::size_t firstSceneInstance = output.sceneTransforms.size();
            for (const std::uint32_t drawIndex : batch.drawIndices) {
                if (drawIndex >= geometry.draws.size()) {
                    error = "Submitted scene batch references a missing draw while building color instances.";
                    output.shadowTransforms.clear();
                    output.sceneTransforms.clear();
                    output.shadowBatches.clear();
                    output.sceneBatches.clear();
                    return false;
                }
                const SubmittedDrawRange& draw = geometry.draws[drawIndex];
                if (IsDrawInside(draw, sceneClip))
                    output.sceneTransforms.push_back(draw.world);
            }
            const std::size_t instanceCount = output.sceneTransforms.size() - firstSceneInstance;
            if (instanceCount != 0U) {
                const std::size_t absoluteFirstInstance = sceneStreamBase + firstSceneInstance;
                if (absoluteFirstInstance > std::numeric_limits<std::uint32_t>::max() ||
                    instanceCount > std::numeric_limits<std::uint32_t>::max()) {
                    error = "Submitted scene instance stream exceeds 32-bit batch limits.";
                    output.shadowTransforms.clear();
                    output.sceneTransforms.clear();
                    output.shadowBatches.clear();
                    output.sceneBatches.clear();
                    return false;
                }
                output.sceneBatches.push_back({
                    static_cast<std::uint32_t>(batchIndex),
                    static_cast<std::uint32_t>(absoluteFirstInstance),
                    static_cast<std::uint32_t>(instanceCount)
                });
            }
        }
    }

    error.clear();
    return true;
}

bool RebaseSubmittedSceneBatchOffsets(
    std::vector<SubmittedInstanceBatchDraw>& sceneBatches,
    const std::size_t sourceSceneStreamBase,
    const std::size_t destinationSceneStreamBase,
    const std::size_t sceneStreamSize,
    std::string& error)
{
    for (SubmittedInstanceBatchDraw& batch : sceneBatches) {
        if (batch.firstInstance < sourceSceneStreamBase) {
            error = "Submitted scene batch starts before its source scene-instance stream.";
            return false;
        }
        const std::size_t relativeFirst = static_cast<std::size_t>(batch.firstInstance) -
            sourceSceneStreamBase;
        if (relativeFirst > sceneStreamSize || batch.instanceCount > sceneStreamSize - relativeFirst) {
            error = "Submitted scene batch exceeds its source scene-instance stream.";
            return false;
        }
        if (relativeFirst > std::numeric_limits<std::uint32_t>::max() ||
            destinationSceneStreamBase > std::numeric_limits<std::uint32_t>::max() - relativeFirst) {
            error = "Rebased submitted scene batch offset exceeds 32-bit limits.";
            return false;
        }
        batch.firstInstance = static_cast<std::uint32_t>(destinationSceneStreamBase + relativeFirst);
    }
    error.clear();
    return true;
}

bool BuildSubmittedSceneGeometry(
    const SceneFrame& frame, SubmittedSceneGeometry& output, std::string& error)
{
    output = {};

    struct GeometryKey
    {
        const MeshResource* mesh = nullptr;
        const MaterialResource* material = nullptr;
        bool operator==(const GeometryKey&) const noexcept = default;
    };
    struct GeometryKeyHash
    {
        std::size_t operator()(const GeometryKey& key) const noexcept
        {
            const std::size_t meshHash = std::hash<const void*>{}(key.mesh);
            const std::size_t materialHash = std::hash<const void*>{}(key.material);
            return meshHash ^ (materialHash + 0x9e3779b9U + (meshHash << 6U) + (meshHash >> 2U));
        }
    };

    struct GeometryRange
    {
        std::uint32_t firstVertex = 0;
        std::uint32_t firstIndex = 0;
        std::uint32_t batchIndex = 0;
    };
    std::unordered_map<GeometryKey, GeometryRange, GeometryKeyHash> geometryRanges;
    std::unordered_map<const MeshResource*, std::pair<math::Vec3, math::Vec3>> meshBounds;
    std::unordered_map<std::string, std::uint32_t> materialLayerByTextureSet;
    geometryRanges.reserve(frame.draws.size());
    meshBounds.reserve(frame.draws.size());
    materialLayerByTextureSet.reserve(frame.draws.size());
    output.draws.reserve(frame.draws.size());
    output.batches.reserve(frame.draws.size());

    for (const DrawItem& draw : frame.draws)
    {
        if (!draw.mesh || !draw.material)
        {
            error = "Scene frame contains a draw with a missing mesh or material.";
            output = {};
            return false;
        }
        if (draw.mesh->vertices.empty() || draw.mesh->indices.empty() ||
            draw.mesh->indices.size() % 3U != 0U)
        {
            error = "Scene frame contains invalid indexed triangle geometry.";
            output = {};
            return false;
        }

        for (int row = 0; row < 4; ++row)
        {
            for (int column = 0; column < 4; ++column)
            {
                if (!std::isfinite(draw.world.At(row, column)))
                {
                    error = "Submitted instance has a non-finite world transform.";
                    output = {};
                    return false;
                }
            }
        }

        const math::Mat4& world = draw.world;
        const float determinant =
            world.At(0, 0) * (world.At(1, 1) * world.At(2, 2) - world.At(1, 2) * world.At(2, 1)) -
            world.At(0, 1) * (world.At(1, 0) * world.At(2, 2) - world.At(1, 2) * world.At(2, 0)) +
            world.At(0, 2) * (world.At(1, 0) * world.At(2, 1) - world.At(1, 1) * world.At(2, 0));
        if (!std::isfinite(determinant) || std::abs(determinant) <= 1.0e-8F ||
            std::abs(world.At(3, 0)) > 1.0e-6F || std::abs(world.At(3, 1)) > 1.0e-6F ||
            std::abs(world.At(3, 2)) > 1.0e-6F || std::abs(world.At(3, 3) - 1.0F) > 1.0e-6F)
        {
            error = "Submitted instance has a singular or non-affine world transform.";
            output = {};
            return false;
        }

        SubmittedDrawRange range;
        range.world = world;
        range.material = draw.material->description;

        const std::string textureSetKey = MaterialTextureKey(range.material);
        const auto [layerIt, inserted] = materialLayerByTextureSet.emplace(
            textureSetKey, static_cast<std::uint32_t>(output.materialLayers.size()));
        if (inserted)
            output.materialLayers.push_back(range.material);
        range.materialLayer = layerIt->second;

        auto bounds = meshBounds.find(draw.mesh.get());
        if (bounds == meshBounds.end())
        {
            math::Vec3 minimum{
                std::numeric_limits<float>::max(),
                std::numeric_limits<float>::max(),
                std::numeric_limits<float>::max()};
            math::Vec3 maximum{
                std::numeric_limits<float>::lowest(),
                std::numeric_limits<float>::lowest(),
                std::numeric_limits<float>::lowest()};
            for (const assets::ModelVertex& vertex : draw.mesh->vertices)
            {
                minimum.x = std::min(minimum.x, vertex.position.x);
                minimum.y = std::min(minimum.y, vertex.position.y);
                minimum.z = std::min(minimum.z, vertex.position.z);
                maximum.x = std::max(maximum.x, vertex.position.x);
                maximum.y = std::max(maximum.y, vertex.position.y);
                maximum.z = std::max(maximum.z, vertex.position.z);
            }
            bounds = meshBounds.emplace(draw.mesh.get(), std::pair{minimum, maximum}).first;
        }
        range.localBoundsMin = bounds->second.first;
        range.localBoundsMax = bounds->second.second;

        const GeometryKey geometryKey{draw.mesh.get(), draw.material.get()};
        const auto cachedGeometry = geometryRanges.find(geometryKey);
        if (cachedGeometry != geometryRanges.end())
        {
            range.firstVertex = cachedGeometry->second.firstVertex;
            range.vertexCount = static_cast<std::uint32_t>(draw.mesh->vertices.size());
            range.firstIndex = cachedGeometry->second.firstIndex;
            range.indexCount = static_cast<std::uint32_t>(draw.mesh->indices.size());
            const std::uint32_t drawIndex = static_cast<std::uint32_t>(output.draws.size());
            output.draws.push_back(std::move(range));
            output.batches[cachedGeometry->second.batchIndex].drawIndices.push_back(drawIndex);
            continue;
        }

        if (draw.mesh->vertices.size() > std::numeric_limits<std::uint32_t>::max() - output.vertices.size() ||
            draw.mesh->indices.size() > std::numeric_limits<std::uint32_t>::max() - output.indices.size())
        {
            error = "Submitted scene exceeds the 32-bit draw range limits.";
            output = {};
            return false;
        }

        range.firstVertex = static_cast<std::uint32_t>(output.vertices.size());
        range.vertexCount = static_cast<std::uint32_t>(draw.mesh->vertices.size());
        range.firstIndex = static_cast<std::uint32_t>(output.indices.size());
        range.indexCount = static_cast<std::uint32_t>(draw.mesh->indices.size());

        std::uint32_t materialFlags = 0U;
        if (!range.material.baseColorTexture.empty()) materialFlags |= 1U;
        if (!range.material.normalTexture.empty()) materialFlags |= 2U;
        if (!range.material.roughnessTexture.empty()) materialFlags |= 4U;
        if (!range.material.metallicTexture.empty()) materialFlags |= 8U;
        if (!range.material.ambientOcclusionTexture.empty()) materialFlags |= 16U;
        if (!range.material.emissiveTexture.empty()) materialFlags |= 512U;
        if (range.material.packedMetallicRoughness) materialFlags |= 32U;
        if (range.material.terrain) materialFlags |= 64U;
        if (materialFlags != 0U) materialFlags |= 128U;
        if (range.material.snowSurface) materialFlags |= 256U;

        for (const assets::ModelVertex& source : draw.mesh->vertices)
        {
            const float attributes[] = {
                source.position.x, source.position.y, source.position.z,
                source.normal.x, source.normal.y, source.normal.z, source.u, source.v
            };
            for (const float attribute : attributes)
            {
                if (!std::isfinite(attribute))
                {
                    error = "Submitted mesh contains a non-finite vertex attribute.";
                    output = {};
                    return false;
                }
            }

            SubmittedSceneVertex vertex;
            vertex.position[0] = source.position.x;
            vertex.position[1] = source.position.y;
            vertex.position[2] = source.position.z;
            vertex.normal[0] = source.normal.x;
            vertex.normal[1] = source.normal.y;
            vertex.normal[2] = source.normal.z;
            vertex.color[0] = range.material.baseColor.x;
            vertex.color[1] = range.material.baseColor.y;
            vertex.color[2] = range.material.baseColor.z;
            vertex.color[3] = static_cast<float>(range.materialLayer);
            vertex.uv[0] = source.u;
            vertex.uv[1] = source.v;
            vertex.material[0] = range.material.roughness;
            vertex.material[1] = range.material.metallic;
            vertex.material[2] = 1.0F;
            vertex.material[3] = static_cast<float>(materialFlags);
            vertex.materialExtra0[0] = range.material.emissive.x;
            vertex.materialExtra0[1] = range.material.emissive.y;
            vertex.materialExtra0[2] = range.material.emissive.z;
            vertex.materialExtra0[3] = range.material.normalScale;
            vertex.materialExtra1[0] = range.material.occlusionStrength;
            vertex.materialExtra1[1] = range.material.alphaCutoff;
            vertex.materialExtra1[2] = static_cast<float>(range.material.alphaMode);
            vertex.materialExtra1[3] = range.material.doubleSided ? 1.0F : 0.0F;
            output.vertices.push_back(vertex);
        }

        for (const std::uint32_t index : draw.mesh->indices)
        {
            if (index >= range.vertexCount)
            {
                error = "Submitted mesh contains an out-of-range index.";
                output = {};
                return false;
            }
            output.indices.push_back(index);
        }
        if (!AppendSubmittedMeshlets(*draw.mesh, range.firstVertex, output, error))
        {
            output = {};
            return false;
        }

        const std::uint32_t drawIndex = static_cast<std::uint32_t>(output.draws.size());
        SubmittedSceneBatch batch;
        batch.firstVertex = range.firstVertex;
        batch.vertexCount = range.vertexCount;
        batch.firstIndex = range.firstIndex;
        batch.indexCount = range.indexCount;
        batch.drawIndices.push_back(drawIndex);
        const std::uint32_t batchIndex = static_cast<std::uint32_t>(output.batches.size());
        output.batches.push_back(std::move(batch));
        geometryRanges.emplace(geometryKey,
            GeometryRange{range.firstVertex, range.firstIndex, batchIndex});
        output.draws.push_back(std::move(range));
    }

    error.clear();
    return true;
}

bool BuildSubmittedSceneGeometry(
    const SceneFrame& frame, SubmittedSceneGeometryCache& cache, std::string& error)
{
    using GeometryKey = std::pair<const MeshResource*, const MaterialResource*>;
    struct GeometryKeyHash
    {
        std::size_t operator()(const GeometryKey& key) const noexcept
        {
            const std::size_t meshHash = std::hash<const void*>{}(key.first);
            const std::size_t materialHash = std::hash<const void*>{}(key.second);
            return meshHash ^ (materialHash + 0x9e3779b9U + (meshHash << 6U) + (meshHash >> 2U));
        }
    };

    const bool resourceGenerationChanged = cache.resourceRevision != frame.resourceRevision;
    if (resourceGenerationChanged)
    {
        cache.geometry = {};
        cache.drawKey.clear();
        cache.geometryKey.clear();
        cache.geometryTemplates.clear();
        cache.materialTextureKeys.clear();
        cache.drawBatch.clear();
        cache.resourceRevision = frame.resourceRevision;
    }

    if (frame.draws.size() > std::numeric_limits<std::uint32_t>::max())
    {
        error = "Submitted scene exceeds the 32-bit draw range limits.";
        return false;
    }

    // The common case changes only instance transforms. Compare resource pointers
    // directly against the cached key instead of allocating and filling a temporary
    // vector of 8624 mesh/material pairs on every frame.
    bool cachedDrawSequenceMatches = !resourceGenerationChanged &&
        cache.drawKey.size() == frame.draws.size() &&
        cache.geometry.draws.size() == frame.draws.size();
    for (std::size_t index = 0; index < frame.draws.size(); ++index)
    {
        const DrawItem& draw = frame.draws[index];
        if (!draw.mesh || !draw.material)
        {
            error = "Scene frame contains a draw with a missing mesh or material.";
            return false;
        }
        if (cachedDrawSequenceMatches &&
            (cache.drawKey[index].first != draw.mesh.get() ||
             cache.drawKey[index].second != draw.material.get()))
            cachedDrawSequenceMatches = false;
    }

    if (cachedDrawSequenceMatches)
    {
        for (std::size_t index = 0; index < frame.draws.size(); ++index)
        {
            const math::Mat4& world = frame.draws[index].world;
            if (!IsValidSubmittedWorldTransform(world))
            {
                error = "Submitted instance has a singular, non-finite, or non-affine world transform.";
                return false;
            }
            cache.geometry.draws[index].world = world;
        }
        error.clear();
        return true;
    }

    // Visibility and LOD changes usually touch a small share of the draw list. Slots
    // whose mesh/material pair is unchanged keep their expanded draw range, so only
    // changed slots pay for copying a material description.
    const std::size_t reusableCount =
        cache.geometry.draws.size() == cache.drawKey.size() &&
        cache.drawBatch.size() == cache.drawKey.size()
            ? std::min(cache.drawKey.size(), frame.draws.size()) : 0U;
    std::vector<std::size_t> changed;
    for (std::size_t index = 0; index < frame.draws.size(); ++index)
    {
        const DrawItem& draw = frame.draws[index];
        if (!IsValidSubmittedWorldTransform(draw.world))
        {
            error = "Submitted instance has a singular, non-finite, or non-affine world transform.";
            return false;
        }
        if (index >= reusableCount || cache.drawKey[index].first != draw.mesh.get() ||
            cache.drawKey[index].second != draw.material.get())
            changed.push_back(index);
    }

    const std::size_t pendingReserve = std::min<std::size_t>(frame.draws.size(), 128U);
    std::unordered_map<GeometryKey, std::uint32_t, GeometryKeyHash> geometryIndexByKey;
    geometryIndexByKey.reserve(cache.geometryKey.size() + pendingReserve);
    for (std::size_t index = 0; index < cache.geometryKey.size(); ++index)
        geometryIndexByKey.emplace(cache.geometryKey[index], static_cast<std::uint32_t>(index));

    struct PendingGeometry
    {
        GeometryKey key{};
        SubmittedSceneGeometry geometry;
    };
    std::vector<PendingGeometry> pendingGeometry;
    pendingGeometry.reserve(pendingReserve);
    std::unordered_map<GeometryKey, std::size_t, GeometryKeyHash> pendingIndexByKey;
    pendingIndexByKey.reserve(pendingReserve);

    for (const std::size_t changedIndex : changed)
    {
        const DrawItem& draw = frame.draws[changedIndex];
        const GeometryKey key{draw.mesh.get(), draw.material.get()};
        if (geometryIndexByKey.contains(key) || pendingIndexByKey.contains(key))
            continue;

        SceneFrame singleDrawFrame;
        singleDrawFrame.view = frame.view;
        singleDrawFrame.resourceRevision = frame.resourceRevision;
        singleDrawFrame.draws.push_back(draw);
        SubmittedSceneGeometry singleDrawGeometry;
        if (!BuildSubmittedSceneGeometry(singleDrawFrame, singleDrawGeometry, error))
            return false;
        if (singleDrawGeometry.draws.size() != 1U || singleDrawGeometry.batches.size() != 1U ||
            singleDrawGeometry.materialLayers.size() != 1U)
        {
            error = "Single submitted geometry cache entry did not produce exactly one draw, batch, and material layer.";
            return false;
        }
        pendingIndexByKey.emplace(key, pendingGeometry.size());
        pendingGeometry.push_back({key, std::move(singleDrawGeometry)});
    }

    std::uint64_t totalVertexCount = cache.geometry.vertices.size();
    std::uint64_t totalIndexCount = cache.geometry.indices.size();
    for (const PendingGeometry& pending : pendingGeometry)
    {
        if (pending.geometry.vertices.size() > std::numeric_limits<std::uint32_t>::max() - totalVertexCount ||
            pending.geometry.indices.size() > std::numeric_limits<std::uint32_t>::max() - totalIndexCount)
        {
            error = "Submitted scene exceeds the 32-bit draw range limits.";
            return false;
        }
        totalVertexCount += pending.geometry.vertices.size();
        totalIndexCount += pending.geometry.indices.size();
    }

    std::unordered_map<std::string, std::uint32_t> materialLayerByTextureKey;
    materialLayerByTextureKey.reserve(cache.materialTextureKeys.size() + pendingReserve);
    for (std::size_t index = 0; index < cache.materialTextureKeys.size(); ++index)
        materialLayerByTextureKey.emplace(cache.materialTextureKeys[index], static_cast<std::uint32_t>(index));

    for (PendingGeometry& pending : pendingGeometry)
    {
        const SubmittedDrawRange& sourceRange = pending.geometry.draws.front();
        const std::string textureKey = MaterialTextureKey(sourceRange.material);
        auto layer = materialLayerByTextureKey.find(textureKey);
        std::uint32_t materialLayer = 0U;
        if (layer == materialLayerByTextureKey.end())
        {
            if (cache.geometry.materialLayers.size() >= std::numeric_limits<std::uint32_t>::max())
            {
                error = "Submitted scene exceeds the 32-bit material layer limit.";
                return false;
            }
            materialLayer = static_cast<std::uint32_t>(cache.geometry.materialLayers.size());
            cache.geometry.materialLayers.push_back(sourceRange.material);
            cache.materialTextureKeys.push_back(textureKey);
            materialLayerByTextureKey.emplace(textureKey, materialLayer);
        }
        else
        {
            materialLayer = layer->second;
        }

        const std::uint32_t firstVertex = static_cast<std::uint32_t>(cache.geometry.vertices.size());
        const std::uint32_t firstIndex = static_cast<std::uint32_t>(cache.geometry.indices.size());
        for (SubmittedSceneVertex vertex : pending.geometry.vertices)
        {
            vertex.color[3] = static_cast<float>(materialLayer);
            cache.geometry.vertices.push_back(vertex);
        }
        cache.geometry.indices.insert(cache.geometry.indices.end(),
            pending.geometry.indices.begin(), pending.geometry.indices.end());

        if (cache.geometry.meshletIndices.size() > std::numeric_limits<std::uint32_t>::max() ||
            pending.geometry.meshletIndices.size() >
                std::numeric_limits<std::uint32_t>::max() - cache.geometry.meshletIndices.size() ||
            cache.geometry.meshletDraws.size() > std::numeric_limits<std::uint32_t>::max() ||
            pending.geometry.meshletDraws.size() > std::numeric_limits<std::uint32_t>::max() - cache.geometry.meshletDraws.size() ||
            cache.geometry.meshletHierarchyNodes.size() > UINT32_MAX || pending.geometry.meshletHierarchyNodes.size() > UINT32_MAX - cache.geometry.meshletHierarchyNodes.size() ||
            cache.geometry.meshletHierarchyChildren.size() > UINT32_MAX || pending.geometry.meshletHierarchyChildren.size() > UINT32_MAX - cache.geometry.meshletHierarchyChildren.size() ||
            cache.geometry.meshletHierarchyMeshlets.size() > UINT32_MAX || pending.geometry.meshletHierarchyMeshlets.size() > UINT32_MAX - cache.geometry.meshletHierarchyMeshlets.size())
        {
            error = "Submitted meshlet cache exceeds 32-bit draw range limits.";
            return false;
        }
        const std::uint32_t firstMeshletIndex =
            static_cast<std::uint32_t>(cache.geometry.meshletIndices.size());
        const std::uint32_t firstMeshletDraw =
            static_cast<std::uint32_t>(cache.geometry.meshletDraws.size());
        const std::uint32_t firstHierarchyNode = static_cast<std::uint32_t>(cache.geometry.meshletHierarchyNodes.size());
        const std::uint32_t firstHierarchyChild = static_cast<std::uint32_t>(cache.geometry.meshletHierarchyChildren.size());
        const std::uint32_t firstHierarchyMeshlet = static_cast<std::uint32_t>(cache.geometry.meshletHierarchyMeshlets.size());
        for (const std::uint32_t index : pending.geometry.meshletIndices)
        {
            if (index > std::numeric_limits<std::uint32_t>::max() - firstVertex)
            {
                error = "Submitted meshlet vertex rebase exceeds 32-bit index limits.";
                return false;
            }
            cache.geometry.meshletIndices.push_back(firstVertex + index);
        }
        for (MeshletDrawDescriptor descriptor : pending.geometry.meshletDraws)
        {
            if (descriptor.firstIndex >
                std::numeric_limits<std::uint32_t>::max() - firstMeshletIndex)
            {
                error = "Submitted meshlet index offset exceeds 32-bit limits.";
                return false;
            }
            descriptor.firstIndex += firstMeshletIndex;
            cache.geometry.meshletDraws.push_back(descriptor);
        }
        for (const SubmittedMeshletBatch& meshletBatch : pending.geometry.meshletBatches)
        {
            cache.geometry.meshletBatches.push_back({
                firstMeshletDraw + meshletBatch.firstDraw,
                meshletBatch.drawCount,
                firstMeshletIndex + meshletBatch.firstIndex,
                meshletBatch.indexCount
            });
        }

        for (GpuMeshletHierarchyNode node : pending.geometry.meshletHierarchyNodes)
        {
            if (node.childRange[1] != 0U) node.childRange[0] += firstHierarchyChild;
            if (node.meshletRange[1] != 0U) node.meshletRange[0] += firstHierarchyMeshlet;
            cache.geometry.meshletHierarchyNodes.push_back(node);
        }
        for (const std::uint32_t child : pending.geometry.meshletHierarchyChildren) cache.geometry.meshletHierarchyChildren.push_back(firstHierarchyNode + child);
        for (const std::uint32_t meshlet : pending.geometry.meshletHierarchyMeshlets) cache.geometry.meshletHierarchyMeshlets.push_back(firstMeshletDraw + meshlet);
        for (const SubmittedMeshletHierarchyBatch& batch : pending.geometry.meshletHierarchyBatches)
            cache.geometry.meshletHierarchyBatches.push_back({firstHierarchyNode + batch.rootNode,
                firstHierarchyNode + batch.firstNode, batch.nodeCount, firstHierarchyChild + batch.firstChild,
                batch.childCount, firstHierarchyMeshlet + batch.firstMeshlet, batch.meshletCount});

        SubmittedDrawRange geometryTemplate = sourceRange;
        geometryTemplate.firstVertex = firstVertex;
        geometryTemplate.firstIndex = firstIndex;
        geometryTemplate.materialLayer = materialLayer;
        geometryTemplate.world = math::Mat4::Identity();
        SubmittedSceneBatch batch;
        batch.firstVertex = firstVertex;
        batch.vertexCount = geometryTemplate.vertexCount;
        batch.firstIndex = firstIndex;
        batch.indexCount = geometryTemplate.indexCount;
        const std::uint32_t batchIndex = static_cast<std::uint32_t>(cache.geometry.batches.size());
        cache.geometry.batches.push_back(std::move(batch));
        cache.geometryKey.push_back(pending.key);
        cache.geometryTemplates.push_back(std::move(geometryTemplate));
        geometryIndexByKey.emplace(pending.key, batchIndex);
    }

    cache.drawKey.resize(frame.draws.size());
    cache.drawBatch.resize(frame.draws.size());
    cache.geometry.draws.resize(frame.draws.size());
    for (const std::size_t index : changed)
    {
        const DrawItem& draw = frame.draws[index];
        const GeometryKey key{draw.mesh.get(), draw.material.get()};
        const auto geometry = geometryIndexByKey.find(key);
        if (geometry == geometryIndexByKey.end())
        {
            // Force a full re-expansion next frame instead of keeping a partial list.
            cache.drawKey.clear();
            cache.drawBatch.clear();
            cache.geometry.draws.clear();
            error = "Submitted scene cache lost a mesh/material geometry entry.";
            return false;
        }
        cache.drawKey[index] = key;
        cache.drawBatch[index] = geometry->second;
        cache.geometry.draws[index] = cache.geometryTemplates[geometry->second];
    }

    for (SubmittedSceneBatch& batch : cache.geometry.batches)
        batch.drawIndices.clear();
    for (std::size_t index = 0; index < frame.draws.size(); ++index)
    {
        cache.geometry.draws[index].world = frame.draws[index].world;
        cache.geometry.batches[cache.drawBatch[index]].drawIndices.push_back(
            static_cast<std::uint32_t>(index));
    }

    if (resourceGenerationChanged || !pendingGeometry.empty())
    {
        ++cache.revision;
        if (cache.revision == 0U)
            ++cache.revision;
    }
    error.clear();
    return true;
}
} // namespace vanta::renderer
