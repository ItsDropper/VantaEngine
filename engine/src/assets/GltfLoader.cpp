#include "vanta/assets/GltfLoader.hpp"

#define CGLTF_IMPLEMENTATION
#include "../../third_party/cgltf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vanta::assets
{
namespace
{
const cgltf_accessor* FindAttribute(const cgltf_primitive& primitive, cgltf_attribute_type type)
{
    for (cgltf_size i = 0; i < primitive.attributes_count; ++i)
        if (primitive.attributes[i].type == type && primitive.attributes[i].index == 0)
            return primitive.attributes[i].data;
    return nullptr;
}

bool DecodeUriPath(const std::string& uri, std::string& decoded)
{
    decoded.clear();
    const std::size_t suffix = uri.find_first_of("?#");
    const std::string_view path(uri.data(),
        suffix == std::string::npos ? uri.size() : suffix);
    const auto hexValue = [](const char value) -> int {
        if (value >= '0' && value <= '9') return value - '0';
        if (value >= 'a' && value <= 'f') return value - 'a' + 10;
        if (value >= 'A' && value <= 'F') return value - 'A' + 10;
        return -1;
    };
    decoded.reserve(path.size());
    for (std::size_t index = 0; index < path.size(); ++index)
    {
        if (path[index] != '%')
        {
            decoded.push_back(path[index]);
            continue;
        }
        if (index + 2U >= path.size())
            return false;
        const int high = hexValue(path[index + 1U]);
        const int low = hexValue(path[index + 2U]);
        if (high < 0 || low < 0)
            return false;
        const char value = static_cast<char>((high << 4) | low);
        if (value == '\0')
            return false;
        decoded.push_back(value);
        index += 2U;
    }
    return !decoded.empty();
}

bool DecodeDataUriImage(std::string_view uri, CpuEmbeddedImage& image, std::string& error)
{
    const std::size_t comma = uri.find(',');
    if (comma == std::string_view::npos)
    {
        error = "Embedded glTF data URI is missing its comma separator.";
        return false;
    }
    const std::string_view metadata = uri.substr(5U, comma - 5U);
    const std::size_t semicolon = metadata.find(';');
    image.mimeType = std::string(semicolon == std::string_view::npos
        ? metadata : metadata.substr(0U, semicolon));
    if (!image.mimeType.starts_with("image/"))
    {
        error = "Embedded glTF data URI MIME type must be an image type.";
        return false;
    }
    const bool base64 = semicolon != std::string_view::npos;
    if (base64 && metadata.substr(semicolon) != ";base64")
    {
        error = "Embedded glTF data URI contains unsupported media type parameters.";
        return false;
    }

    const std::string_view payload = uri.substr(comma + 1U);
    constexpr std::size_t maximumDecodedBytes = 256U * 1024U * 1024U;
    if (payload.empty())
    {
        error = "Embedded glTF image payload is empty.";
        return false;
    }
    image.encodedBytes.clear();
    if (base64)
    {
        if (payload.size() % 4U != 0U ||
            payload.size() > maximumDecodedBytes + maximumDecodedBytes / 2U)
        {
            error = "Embedded glTF image payload has invalid base64 length or exceeds the input limit.";
            return false;
        }
        const auto decode = [](char value) -> int
        {
            if (value >= 'A' && value <= 'Z') return value - 'A';
            if (value >= 'a' && value <= 'z') return value - 'a' + 26;
            if (value >= '0' && value <= '9') return value - '0' + 52;
            if (value == '+') return 62;
            if (value == '/') return 63;
            return -1;
        };
        const std::size_t padding = payload.back() == '='
            ? (payload.size() >= 2U && payload[payload.size() - 2U] == '=' ? 2U : 1U)
            : 0U;
        const std::size_t decodedSize = payload.size() / 4U * 3U - padding;
        if (decodedSize == 0U || decodedSize > maximumDecodedBytes)
        {
            error = "Embedded glTF image exceeds the 256 MiB decoded payload limit.";
            return false;
        }
        image.encodedBytes.reserve(decodedSize);
        for (std::size_t offset = 0; offset < payload.size(); offset += 4U)
        {
            const bool finalBlock = offset + 4U == payload.size();
            const int a = decode(payload[offset]);
            const int b = decode(payload[offset + 1U]);
            const bool padC = payload[offset + 2U] == '=';
            const bool padD = payload[offset + 3U] == '=';
            const int c = padC ? 0 : decode(payload[offset + 2U]);
            const int d = padD ? 0 : decode(payload[offset + 3U]);
            if (a < 0 || b < 0 || c < 0 || d < 0 ||
                (padC && (!padD || !finalBlock)) || (padD && !finalBlock) ||
                (!finalBlock && (padC || padD)))
            {
                error = "Embedded glTF image contains invalid base64 characters or padding.";
                return false;
            }
            const std::uint32_t packed = (static_cast<std::uint32_t>(a) << 18U) |
                                         (static_cast<std::uint32_t>(b) << 12U) |
                                         (static_cast<std::uint32_t>(c) << 6U) |
                                         static_cast<std::uint32_t>(d);
            image.encodedBytes.push_back(static_cast<std::uint8_t>((packed >> 16U) & 0xffU));
            if (!padC)
                image.encodedBytes.push_back(static_cast<std::uint8_t>((packed >> 8U) & 0xffU));
            if (!padD)
                image.encodedBytes.push_back(static_cast<std::uint8_t>(packed & 0xffU));
        }
    }
    else
    {
        const auto hexValue = [](char value) -> int
        {
            if (value >= '0' && value <= '9') return value - '0';
            if (value >= 'a' && value <= 'f') return value - 'a' + 10;
            if (value >= 'A' && value <= 'F') return value - 'A' + 10;
            return -1;
        };
        image.encodedBytes.reserve(std::min(payload.size(), maximumDecodedBytes));
        for (std::size_t offset = 0; offset < payload.size(); ++offset)
        {
            unsigned char value = static_cast<unsigned char>(payload[offset]);
            if (value == '%')
            {
                if (offset + 2U >= payload.size())
                {
                    error = "Embedded glTF data URI contains a truncated percent escape.";
                    return false;
                }
                const int high = hexValue(payload[offset + 1U]);
                const int low = hexValue(payload[offset + 2U]);
                if (high < 0 || low < 0)
                {
                    error = "Embedded glTF data URI contains invalid percent encoding.";
                    return false;
                }
                value = static_cast<unsigned char>((high << 4U) | low);
                offset += 2U;
            }
            else if (value > 0x7fU)
            {
                error = "Non-ASCII embedded data URI bytes must be percent-encoded.";
                return false;
            }
            image.encodedBytes.push_back(value);
            if (image.encodedBytes.size() > maximumDecodedBytes)
            {
                error = "Embedded glTF image exceeds the 256 MiB decoded payload limit.";
                return false;
            }
        }
    }
    return !image.encodedBytes.empty();
}

bool ResolveTexture(const cgltf_texture_view& view, const std::filesystem::path& modelPath,
                    std::filesystem::path& externalPath,
                    std::shared_ptr<const CpuEmbeddedImage>& embeddedImage,
                    std::string& error, const char* label)
{
    if (!view.texture || !view.texture->image)
        return true;
    const cgltf_image& image = *view.texture->image;
    if (image.uri && image.uri[0] != '\0')
    {
        const std::string uri = image.uri;
        if (uri.rfind("data:", 0) == 0)
        {
            auto decoded = std::make_shared<CpuEmbeddedImage>();
            if (!DecodeDataUriImage(uri, *decoded, error))
            {
                error = std::string("Embedded image for ") + label + ": " + error;
                return false;
            }
            embeddedImage = std::move(decoded);
            return true;
        }
        std::string decodedUri;
        if (!DecodeUriPath(uri, decodedUri))
        {
            error = std::string("Texture URI for ") + label +
                    " contains invalid percent-encoding or an empty path.";
            return false;
        }
        externalPath = modelPath.parent_path() / std::filesystem::path(
            std::u8string(reinterpret_cast<const char8_t*>(decodedUri.data()),
                          reinterpret_cast<const char8_t*>(decodedUri.data() + decodedUri.size())));
        return true;
    }
    if (image.buffer_view)
    {
        const cgltf_buffer_view& viewData = *image.buffer_view;
        const void* source = viewData.data;
        if (source == nullptr)
        {
            if (viewData.buffer == nullptr || viewData.buffer->data == nullptr ||
                viewData.offset > viewData.buffer->size ||
                viewData.size > viewData.buffer->size - viewData.offset)
            {
                error = std::string("Embedded GLB image for ") + label +
                        " references an invalid buffer view.";
                return false;
            }
            source = static_cast<const std::uint8_t*>(viewData.buffer->data) + viewData.offset;
        }
        if (viewData.size == 0U || viewData.size > 256U * 1024U * 1024U ||
            image.mime_type == nullptr || !std::string_view(image.mime_type).starts_with("image/"))
        {
            error = std::string("Embedded GLB image for ") + label +
                    " has an empty/oversized payload or missing MIME type.";
            return false;
        }
        auto decoded = std::make_shared<CpuEmbeddedImage>();
        decoded->mimeType = image.mime_type;
        const auto* bytes = static_cast<const std::uint8_t*>(source);
        decoded->encodedBytes.assign(bytes, bytes + viewData.size);
        embeddedImage = std::move(decoded);
        return true;
    }
    error = std::string("Texture image for ") + label + " has no readable URI or buffer view.";
    return false;
}

bool ConvertMaterial(const cgltf_material* source, const std::filesystem::path& modelPath,
                     CpuMaterial& target, std::string& error)
{
    target = CpuMaterial{};
    if (!source)
        return true;
    // Material names carry semantics for importers' consumers (foliage, snow, ice).
    if (source->name)
        target.name = source->name;
    if (source->has_pbr_metallic_roughness)
    {
        const auto& pbr = source->pbr_metallic_roughness;
        target.baseColor = {pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2]};
        target.roughness = std::clamp(static_cast<float>(pbr.roughness_factor), 0.04F, 1.0F);
        target.metallic = std::clamp(static_cast<float>(pbr.metallic_factor), 0.0F, 1.0F);
        if (!ResolveTexture(pbr.base_color_texture, modelPath, target.diffuseTexture,
                            target.embeddedDiffuseTexture, error, "base color") ||
            !ResolveTexture(pbr.metallic_roughness_texture, modelPath, target.roughnessTexture,
                            target.embeddedRoughnessTexture, error, "metallic-roughness"))
            return false;
        target.metallicTexture = target.roughnessTexture;
        target.embeddedMetallicTexture = target.embeddedRoughnessTexture;
        target.packedMetallicRoughness = !target.roughnessTexture.empty() ||
                                         static_cast<bool>(target.embeddedRoughnessTexture);
    }
    if (!ResolveTexture(source->normal_texture, modelPath, target.normalTexture,
                        target.embeddedNormalTexture, error, "normal") ||
        !ResolveTexture(source->occlusion_texture, modelPath, target.ambientOcclusionTexture,
                        target.embeddedAmbientOcclusionTexture, error, "occlusion"))
        return false;
    return true;
}

math::Vec3 TransformPoint(const float matrix[16], const math::Vec3& p)
{
    return {
        matrix[0] * p.x + matrix[4] * p.y + matrix[8] * p.z + matrix[12],
        matrix[1] * p.x + matrix[5] * p.y + matrix[9] * p.z + matrix[13],
        matrix[2] * p.x + matrix[6] * p.y + matrix[10] * p.z + matrix[14]
    };
}

double LinearDeterminant(const float matrix[16]) noexcept
{
    const double a00 = matrix[0], a01 = matrix[4], a02 = matrix[8];
    const double a10 = matrix[1], a11 = matrix[5], a12 = matrix[9];
    const double a20 = matrix[2], a21 = matrix[6], a22 = matrix[10];
    return a00 * (a11 * a22 - a12 * a21) -
           a01 * (a10 * a22 - a12 * a20) +
           a02 * (a10 * a21 - a11 * a20);
}

std::optional<math::Vec3> TransformNormal(const float matrix[16], const math::Vec3& normal)
{
    // glTF node matrices are column-major. Normals must use inverse-transpose of
    // the linear transform; multiplying by the model matrix is only correct for
    // rigid transforms and uniform scale.
    const double a00 = matrix[0], a01 = matrix[4], a02 = matrix[8];
    const double a10 = matrix[1], a11 = matrix[5], a12 = matrix[9];
    const double a20 = matrix[2], a21 = matrix[6], a22 = matrix[10];

    const double c00 = a11 * a22 - a12 * a21;
    const double c01 = a12 * a20 - a10 * a22;
    const double c02 = a10 * a21 - a11 * a20;
    const double c10 = a02 * a21 - a01 * a22;
    const double c11 = a00 * a22 - a02 * a20;
    const double c12 = a01 * a20 - a00 * a21;
    const double c20 = a01 * a12 - a02 * a11;
    const double c21 = a02 * a10 - a00 * a12;
    const double c22 = a00 * a11 - a01 * a10;
    const double determinant = LinearDeterminant(matrix);
    if (!std::isfinite(determinant) || determinant == 0.0)
        return std::nullopt;

    const double inverseDeterminant = 1.0 / determinant;
    const double x = (c00 * normal.x + c01 * normal.y + c02 * normal.z) * inverseDeterminant;
    const double y = (c10 * normal.x + c11 * normal.y + c12 * normal.z) * inverseDeterminant;
    const double z = (c20 * normal.x + c21 * normal.y + c22 * normal.z) * inverseDeterminant;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        std::abs(x) > std::numeric_limits<float>::max() ||
        std::abs(y) > std::numeric_limits<float>::max() ||
        std::abs(z) > std::numeric_limits<float>::max())
        return std::nullopt;
    return math::Vec3{static_cast<float>(x), static_cast<float>(y),
                      static_cast<float>(z)}.Normalized();
}

struct ImportContext
{
    const cgltf_data& data;
    const std::filesystem::path& path;
    CpuModel& model;
    std::vector<bool>& generatedNormals;
    std::string& error;
};

bool AppendMesh(const cgltf_mesh& mesh, const float world[16], ImportContext& context)
{
    const double transformDeterminant = LinearDeterminant(world);
    if (!std::isfinite(transformDeterminant) || transformDeterminant == 0.0)
    {
        context.error = "glTF node transform has a singular or invalid linear component.";
        return false;
    }

    for (cgltf_size primitiveIndex = 0; primitiveIndex < mesh.primitives_count; ++primitiveIndex)
    {
        const cgltf_primitive& primitive = mesh.primitives[primitiveIndex];
        if (primitive.type != cgltf_primitive_type_triangles)
        {
            context.error = "Only triangle-list glTF primitives are supported.";
            return false;
        }
        const cgltf_accessor* positions = FindAttribute(primitive, cgltf_attribute_type_position);
        const cgltf_accessor* normals = FindAttribute(primitive, cgltf_attribute_type_normal);
        const cgltf_accessor* texcoords = FindAttribute(primitive, cgltf_attribute_type_texcoord);
        if (!positions || positions->type != cgltf_type_vec3 || positions->count == 0)
        {
            context.error = "glTF primitive is missing a valid VEC3 POSITION accessor.";
            return false;
        }
        if (positions->count > static_cast<cgltf_size>(std::numeric_limits<std::uint32_t>::max()) ||
            context.model.vertices.size() + positions->count > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()))
        {
            context.error = "glTF mesh exceeds the engine's 32-bit vertex/index limit.";
            return false;
        }

        const std::uint32_t baseVertex = static_cast<std::uint32_t>(context.model.vertices.size());
        const std::uint32_t firstIndex = static_cast<std::uint32_t>(context.model.indices.size());
        for (cgltf_size vertexIndex = 0; vertexIndex < positions->count; ++vertexIndex)
        {
            float positionData[3]{};
            if (!cgltf_accessor_read_float(positions, vertexIndex, positionData, 3))
            {
                context.error = "Could not read a glTF position accessor.";
                return false;
            }
            ModelVertex vertex{};
            vertex.position = TransformPoint(world, {positionData[0], positionData[1], positionData[2]});
            if (normals && normals->type == cgltf_type_vec3)
            {
                float normalData[3]{};
                if (!cgltf_accessor_read_float(normals, vertexIndex, normalData, 3))
                {
                    context.error = "Could not read a glTF normal accessor.";
                    return false;
                }
                const auto transformedNormal = TransformNormal(
                    world, {normalData[0], normalData[1], normalData[2]});
                if (!transformedNormal)
                {
                    context.error = "glTF node transform is singular or produces an invalid normal matrix.";
                    return false;
                }
                vertex.normal = *transformedNormal;
                context.generatedNormals.push_back(false);
            }
            else
            {
                vertex.normal = {0.0F, 0.0F, 0.0F};
                context.generatedNormals.push_back(true);
            }
            if (texcoords && texcoords->type == cgltf_type_vec2)
            {
                float uvData[2]{};
                if (!cgltf_accessor_read_float(texcoords, vertexIndex, uvData, 2))
                {
                    context.error = "Could not read a glTF TEXCOORD_0 accessor.";
                    return false;
                }
                vertex.u = uvData[0];
                vertex.v = 1.0F - uvData[1];
            }
            context.model.vertices.push_back(vertex);
        }

        const cgltf_size elementCount = primitive.indices ? primitive.indices->count : positions->count;
        if (elementCount == 0 || elementCount % 3 != 0 ||
            context.model.indices.size() + elementCount > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()))
        {
            context.error = "glTF triangle primitive has an invalid index count.";
            return false;
        }
        for (cgltf_size i = 0; i < elementCount; ++i)
        {
            const cgltf_size localIndex = primitive.indices ? cgltf_accessor_read_index(primitive.indices, i) : i;
            if (localIndex >= positions->count)
            {
                context.error = "glTF index references a vertex outside its POSITION accessor.";
                return false;
            }
            context.model.indices.push_back(baseVertex + static_cast<std::uint32_t>(localIndex));
        }
        if (transformDeterminant < 0.0)
        {
            // A mirrored node transform reverses triangle winding. Restore the
            // original front-face orientation so back-face culling and normals agree.
            for (std::size_t index = firstIndex; index < context.model.indices.size(); index += 3U)
                std::swap(context.model.indices[index + 1U], context.model.indices[index + 2U]);
        }

        std::uint32_t materialIndex = 0;
        if (primitive.material)
        {
            const auto found = std::find_if(context.data.materials, context.data.materials + context.data.materials_count,
                [&](const cgltf_material& material) { return &material == primitive.material; });
            if (found == context.data.materials + context.data.materials_count)
            {
                context.error = "glTF primitive references a material outside the document.";
                return false;
            }
            materialIndex = static_cast<std::uint32_t>(std::distance(context.data.materials, found)) + 1U;
        }
        context.model.submeshes.push_back({firstIndex,
            static_cast<std::uint32_t>(context.model.indices.size() - firstIndex), materialIndex});
    }
    return true;
}

bool AppendNode(cgltf_node* node, ImportContext& context)
{
    if (node->mesh)
    {
        float world[16]{};
        cgltf_node_transform_world(node, world);
        if (!AppendMesh(*node->mesh, world, context)) return false;
    }
    for (cgltf_size i = 0; i < node->children_count; ++i)
        if (!AppendNode(node->children[i], context)) return false;
    return true;
}

void GenerateMissingNormals(CpuModel& model, const std::vector<bool>& generated)
{
    for (std::size_t i = 0; i + 2 < model.indices.size(); i += 3)
    {
        const std::uint32_t ia = model.indices[i], ib = model.indices[i + 1], ic = model.indices[i + 2];
        const auto& a = model.vertices[ia].position;
        const auto& b = model.vertices[ib].position;
        const auto& c = model.vertices[ic].position;
        const math::Vec3 face = (b - a).Cross(c - a);
        if (generated[ia]) model.vertices[ia].normal = model.vertices[ia].normal + face;
        if (generated[ib]) model.vertices[ib].normal = model.vertices[ib].normal + face;
        if (generated[ic]) model.vertices[ic].normal = model.vertices[ic].normal + face;
    }
    for (std::size_t i = 0; i < model.vertices.size(); ++i)
        if (generated[i])
            model.vertices[i].normal = model.vertices[i].normal.Normalized().value_or(math::Vec3{0.0F, 1.0F, 0.0F});
}
} // namespace

bool LoadGltf(const std::filesystem::path& path, CpuModel& output, std::string& error)
{
    cgltf_options options{};
    cgltf_data* rawData = nullptr;
    const std::string nativePath = path.string();
    const cgltf_result parseResult = cgltf_parse_file(&options, nativePath.c_str(), &rawData);
    if (parseResult != cgltf_result_success || !rawData)
    {
        error = "Could not parse glTF/GLB asset: " + path.string();
        return false;
    }
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(rawData, &cgltf_free);
    if (cgltf_load_buffers(&options, data.get(), nativePath.c_str()) != cgltf_result_success)
    {
        error = "Could not load glTF buffer data for: " + path.string();
        return false;
    }
    if (cgltf_validate(data.get()) != cgltf_result_success)
    {
        error = "glTF validation failed for: " + path.string();
        return false;
    }

    CpuModel model;
    model.materials.reserve(data->materials_count + 1);
    model.materials.push_back(CpuMaterial{}); // glTF's implicit default material
    for (cgltf_size i = 0; i < data->materials_count; ++i)
    {
        CpuMaterial material;
        if (!ConvertMaterial(&data->materials[i], path, material, error)) return false;
        model.materials.push_back(std::move(material));
    }

    std::vector<bool> generatedNormals;
    ImportContext context{*data, path, model, generatedNormals, error};
    cgltf_scene* scene = data->scene;
    if (!scene && data->scenes_count > 0) scene = &data->scenes[0];
    if (scene)
    {
        for (cgltf_size i = 0; i < scene->nodes_count; ++i)
            if (!AppendNode(scene->nodes[i], context)) return false;
    }
    else
    {
        const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        for (cgltf_size i = 0; i < data->meshes_count; ++i)
            if (!AppendMesh(data->meshes[i], identity, context)) return false;
    }

    if (model.vertices.empty() || model.indices.empty() || model.submeshes.empty())
    {
        error = "glTF asset contains no renderable triangle geometry.";
        return false;
    }
    GenerateMissingNormals(model, generatedNormals);
    model.baseColor = model.materials[0].baseColor;
    model.roughness = model.materials[0].roughness;
    model.metallic = model.materials[0].metallic;
    output = std::move(model);
    error.clear();
    return true;
}
} // namespace vanta::assets
