#include "vanta/renderer/D3D11Renderer.hpp"
#include "vanta/renderer/WindingConvention.hpp"
#include "SkyCloudsHlsl.hpp"
#include "SnowSurfaceHlsl.hpp"
#include "vanta/renderer/EnvironmentLighting.hpp"
#include "vanta/renderer/SceneGeometry.hpp"

#include "vanta/core/Log.hpp"
#include "vanta/math/Math.hpp"
#include "vanta/assets/ObjLoader.hpp"
#include "vanta/assets/GltfLoader.hpp"
#include "vanta/world/ProceduralWorld.hpp"
#include "vanta/assets/WicTextureLoader.hpp"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#include <d3dcompiler.h>
#include <iterator>

namespace vanta
{
namespace
{
using math::Mat4;
using math::Quaternion;
using math::Vec3;

struct D3D11GpuProfileScope final
{
    ID3D11DeviceContext* context = nullptr;
    ID3D11Query* end = nullptr;
    ID3D11Query* disjoint = nullptr;
    ~D3D11GpuProfileScope()
    {
        if (context != nullptr && end != nullptr && disjoint != nullptr)
        {
            context->End(end);
            context->End(disjoint);
        }
    }
};

bool SameD3D11EnvironmentSettings(const renderer::EnvironmentSettings& a,
                                 const renderer::EnvironmentSettings& b) noexcept
{
    return a.enabled == b.enabled &&
        a.sunDirection.x == b.sunDirection.x && a.sunDirection.y == b.sunDirection.y &&
        a.sunDirection.z == b.sunDirection.z &&
        a.sunColor.x == b.sunColor.x && a.sunColor.y == b.sunColor.y &&
        a.sunColor.z == b.sunColor.z && a.sunIntensity == b.sunIntensity &&
        a.ambientColor.x == b.ambientColor.x && a.ambientColor.y == b.ambientColor.y &&
        a.ambientColor.z == b.ambientColor.z && a.ambientIntensity == b.ambientIntensity &&
        a.fogColor.x == b.fogColor.x && a.fogColor.y == b.fogColor.y &&
        a.fogColor.z == b.fogColor.z && a.fogDensity == b.fogDensity &&
        a.fogStart == b.fogStart && a.windDirectionX == b.windDirectionX &&
        a.windDirectionZ == b.windDirectionZ && a.windStrength == b.windStrength;
}

struct Vertex
{
    float position[3];
    float normal[3];
    float color[4];
    float uv[2];
};

struct TemporalConstants
{
    Mat4 inverseCurrentViewProjection;
    Mat4 previousViewProjection;
    UINT historyValid = 0;
    float padding[3]{};
    float postProcessParameters[4]{};
    float gradeParameters[4]{};
    float gradeSeed[4]{};
};

struct SkyConstants
{
    float horizonColor[4];
    float zenithColor[4];
    float sunColor[4];
    float sunParameters[4];
    float rayForward[4];
    float rayRight[4];
    float rayUp[4];
    float sunWorld[4];
};
static_assert(sizeof(SkyConstants) == 128);

struct SceneConstants
{
    Mat4 worldViewProjection;
    Mat4 world;
    UINT useTexture;
    float padding[3];
    float cameraPosition[3];
    float fogDensity;
    float lightDirection[3];
    float fogStart;
    float materialProperties[4];
    float baseColorFactor[4];
    UINT textureFlags[4];
    UINT advancedTextureFlags[4];
    float emissiveFactor[4] = {0.0F, 0.0F, 0.0F, 0.0F};
    float advancedMaterial[4] = {1.0F, 1.0F, 0.5F, 0.0F};
    Mat4 lightViewProjection[3];
    float cascadeSplits[4];
    float environmentSunColor[4];
    float environmentAmbient[4];
    float environmentFogColor[4];
    float environmentWind[4];
    float pointLightPositionRange[8][4];
    float pointLightColorIntensity[8][4];
    float pointLightParameters[4];
    float diffuseIrradianceSH[9][4];
    float specularPrefilterSH[45][4];
};
static_assert(sizeof(SceneConstants) == 1680);

constexpr Vertex kCubeVertices[] = {
    // Front (+Z)
    {{-1,-1, 1},{0,0,1},{0.08F,0.78F,1.00F,1}},
    {{-1, 1, 1},{0,0,1},{0.08F,0.78F,1.00F,1}},
    {{ 1, 1, 1},{0,0,1},{0.08F,0.78F,1.00F,1}},
    {{ 1,-1, 1},{0,0,1},{0.08F,0.78F,1.00F,1}},
    // Back (-Z)
    {{ 1,-1,-1},{0,0,-1},{0.18F,0.35F,1.00F,1}},
    {{ 1, 1,-1},{0,0,-1},{0.18F,0.35F,1.00F,1}},
    {{-1, 1,-1},{0,0,-1},{0.18F,0.35F,1.00F,1}},
    {{-1,-1,-1},{0,0,-1},{0.18F,0.35F,1.00F,1}},
    // Top (+Y)
    {{-1, 1, 1},{0,1,0},{0.30F,0.95F,0.62F,1}},
    {{-1, 1,-1},{0,1,0},{0.30F,0.95F,0.62F,1}},
    {{ 1, 1,-1},{0,1,0},{0.30F,0.95F,0.62F,1}},
    {{ 1, 1, 1},{0,1,0},{0.30F,0.95F,0.62F,1}},
    // Bottom (-Y)
    {{-1,-1,-1},{0,-1,0},{0.08F,0.48F,0.38F,1}},
    {{-1,-1, 1},{0,-1,0},{0.08F,0.48F,0.38F,1}},
    {{ 1,-1, 1},{0,-1,0},{0.08F,0.48F,0.38F,1}},
    {{ 1,-1,-1},{0,-1,0},{0.08F,0.48F,0.38F,1}},
    // Right (+X)
    {{1,-1, 1},{1,0,0},{1.00F,0.42F,0.24F,1}},
    {{1, 1, 1},{1,0,0},{1.00F,0.42F,0.24F,1}},
    {{1, 1,-1},{1,0,0},{1.00F,0.42F,0.24F,1}},
    {{1,-1,-1},{1,0,0},{1.00F,0.42F,0.24F,1}},
    // Left (-X)
    {{-1,-1,-1},{-1,0,0},{0.78F,0.28F,0.92F,1}},
    {{-1, 1,-1},{-1,0,0},{0.78F,0.28F,0.92F,1}},
    {{-1, 1, 1},{-1,0,0},{0.78F,0.28F,0.92F,1}},
    {{-1,-1, 1},{-1,0,0},{0.78F,0.28F,0.92F,1}},
};

constexpr unsigned short kCubeIndices[] = {
     0, 1, 2, 0, 2, 3,  4, 5, 6, 4, 6, 7,
     8, 9,10, 8,10,11, 12,13,14,12,14,15,
    16,17,18,16,18,19, 20,21,22,20,22,23
};

constexpr char kShaderSource[] = VANTA_SNOW_SURFACE_HLSL R"(
cbuffer SceneConstants : register(b0)
{
    float4x4 worldViewProjection;
    float4x4 world;
    uint useTexture;
    float snowSurface;
    float2 padding;
    float3 cameraPosition;
    float fogDensity;
    float3 sunDirection;
    float fogStart;
    float4 materialProperties;
    float4 baseColorFactor;
    uint4 textureFlags;
    uint4 advancedTextureFlags;
    float4 emissiveFactor;
    float4 advancedMaterial;
    float4x4 lightViewProjection[3];
    float4 cascadeSplits;
    float4 environmentSunColor;
    float4 environmentAmbient;
    float4 environmentFogColor;
    float4 environmentWind;
    float4 pointLightPositionRange[8];
    float4 pointLightColorIntensity[8];
    float4 pointLightParameters;
    float4 diffuseIrradianceSH[9];
    float4 specularPrefilterSH[45];
};
Texture2D diffuseTexture : register(t0);
Texture2DArray<float> shadowMap : register(t1);
Texture2D normalTexture : register(t2);
Texture2D roughnessTexture : register(t3);
Texture2D metallicTexture : register(t4);
Texture2D ambientOcclusionTexture : register(t5);
Texture2D grassAlbedoTexture : register(t6);
Texture2D rockAlbedoTexture : register(t7);
Texture2D woodAlbedoTexture : register(t8);
Texture2D emissiveTexture : register(t9);
SamplerState diffuseSampler : register(s0);
SamplerComparisonState shadowSampler : register(s1);

struct VertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    float2 uv : TEXCOORD;
};

struct PixelInput
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    float2 uv : TEXCOORD;
    float3 worldPosition : TEXCOORD1;
    float4 shadowPosition : TEXCOORD2;
    float3 diffuseIrradiance : TEXCOORD3;
};
float3 EvaluateEnvironmentSH(float3 direction, bool diffuse, float roughness);

float3 EvaluateEnvironmentSH(float3 direction, bool diffuse, float roughness)
{
    float3 d = normalize(direction);
    float basis[9] = {
        0.282095,
        0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x,
        1.092548 * d.x * d.y, 1.092548 * d.y * d.z,
        0.315392 * (3.0 * d.z * d.z - 1.0),
        1.092548 * d.x * d.z, 0.546274 * (d.x * d.x - d.y * d.y)
    };
    float3 result = 0.0;
    uint level = (uint)round(saturate(roughness) * 4.0);
    if (diffuse)
    {
        [unroll] for (uint i = 0; i < 9; ++i)
            result += diffuseIrradianceSH[i].rgb * basis[i];
    }
    else if (roughness >= 0.72)
    {
        // High-roughness lobes strongly suppress L2 angular detail; evaluate only
        // L0/L1 here to reduce per-pixel constant-buffer traffic on snow and timber.
        [unroll] for (uint i = 0; i < 4; ++i)
            result += specularPrefilterSH[level * 9 + i].rgb * basis[i];
    }
    else
    {
        [unroll] for (uint i = 0; i < 9; ++i)
            result += specularPrefilterSH[level * 9 + i].rgb * basis[i];
    }
    return max(result, 0.0);
}

float3 TransformWorldNormal(float3 normal)
{
    const float3x3 linearWorld = (float3x3)world;
    const float3 cofactor0 = cross(linearWorld[1], linearWorld[2]);
    const float3 cofactor1 = cross(linearWorld[2], linearWorld[0]);
    const float3 cofactor2 = cross(linearWorld[0], linearWorld[1]);
    const float determinant = dot(linearWorld[0], cofactor0);
    return normalize(float3(dot(cofactor0, normal), dot(cofactor1, normal), dot(cofactor2, normal)) / determinant);
}

PixelInput VSMain(VertexInput input)
{
    PixelInput output;
    float3 localPosition = input.position;
    float foliageMask = step(input.color.r * 1.28, input.color.g) *
                        step(input.color.b * 1.20, input.color.g) *
                        step(0.105, input.color.g) * step(0.9, input.color.a);
    if (environmentFogColor.w > 0.5 && foliageMask > 0.5) {
        float heightWeight = saturate((localPosition.y + 0.35) * 0.13);
        float phaseA = environmentWind.w * 1.25 + localPosition.x * 0.31 + localPosition.z * 0.47;
        float phaseB = environmentWind.w * 0.83 + localPosition.z * 0.29 - localPosition.x * 0.23;
        float waveA = 1.0 - 4.0 * abs(frac(phaseA * 0.15915494) - 0.5);
        float waveB = 1.0 - 4.0 * abs(frac(phaseB * 0.15915494) - 0.5);
        localPosition.x += waveA * environmentWind.z * environmentWind.x * heightWeight;
        localPosition.z += waveB * environmentWind.z * environmentWind.y * heightWeight;
    }
    output.position = mul(worldViewProjection, float4(localPosition, 1.0));
    output.normal = TransformWorldNormal(input.normal);
    // Diffuse irradiance is normal-dependent, not pixel-dependent. Interpolate the
    // vertex evaluation to avoid nine SH coefficient reads for every shaded pixel.
    output.diffuseIrradiance = EvaluateEnvironmentSH(output.normal, true, 0.5);
    output.worldPosition = mul(world, float4(localPosition, 1.0)).xyz;
    output.shadowPosition = mul(lightViewProjection[0], float4(output.worldPosition, 1.0));
    output.color = input.color;
    output.uv = input.uv;
    return output;
}

float DistributionGGX(float3 n, float3 h, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float nDotH = saturate(dot(n, h));
    float nDotH2 = nDotH * nDotH;
    float denominator = nDotH2 * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * denominator * denominator, 0.0001);
}
float GeometrySchlickGGX(float nDotV, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return nDotV / max(nDotV * (1.0 - k) + k, 0.0001);
}
float GeometrySmith(float3 n, float3 v, float3 l, float roughness)
{
    return GeometrySchlickGGX(saturate(dot(n, v)), roughness) *
           GeometrySchlickGGX(saturate(dot(n, l)), roughness);
}
float3 FresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - saturate(cosTheta), 5.0);
}
float3 ACESFilm(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}
float CalculateShadow(float3 worldPosition, float3 normal, float3 lightDirection)
{
    const float2 texel = 1.0 / 2048.0;
    float slope = 1.0 - saturate(dot(normal, lightDirection));
    [unroll] for (int cascade = 0; cascade < 3; ++cascade)
    {
        // Offset the receiver along its normal by a few shadow texels. This removes
        // self-shadowing at the low winter sun angle without detaching contact shadows.
        float texelWorld = 2.0 / (max(length(lightViewProjection[cascade][0].xyz), 1.0e-6) * 2048.0);
        float3 receiver = worldPosition + normal * texelWorld * (1.0 + 2.5 * slope);
        float4 shadowPosition = mul(lightViewProjection[cascade], float4(receiver, 1.0));
        float3 projected = shadowPosition.xyz / max(shadowPosition.w, 0.0001);
        if (any(abs(projected.xy) >= 0.985) || projected.z <= 0.0 || projected.z >= 1.0) continue;
        float2 uv = float2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
        float visibility = 0.0;
        [unroll] for (int y = -1; y <= 1; ++y)
            [unroll] for (int x = -1; x <= 1; ++x)
                visibility += shadowMap.SampleCmpLevelZero(shadowSampler,
                    float3(uv + float2(x, y) * texel, (float)cascade), projected.z - 0.00009);
        return visibility / 9.0;
    }
    return 1.0;
}
float HashNoise(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}
float ValueNoise(float3 p)
{
    float3 cell = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = HashNoise(cell);
    float b = HashNoise(cell + float3(1,0,0));
    float c = HashNoise(cell + float3(0,1,0));
    float d = HashNoise(cell + float3(1,1,0));
    float e = HashNoise(cell + float3(0,0,1));
    float f1 = HashNoise(cell + float3(1,0,1));
    float g = HashNoise(cell + float3(0,1,1));
    float h = HashNoise(cell + float3(1,1,1));
    return lerp(lerp(lerp(a,b,f.x),lerp(c,d,f.x),f.y),
                lerp(lerp(e,f1,f.x),lerp(g,h,f.x),f.y),f.z);
}
float4 PSMain(PixelInput input, bool isFrontFace : SV_IsFrontFace) : SV_TARGET
{
    float3 n = normalize(input.normal);
    if (emissiveFactor.w > 0.5 && !isFrontFace && !(advancedMaterial.w > 0.5 && advancedMaterial.w < 1.5)) n = -n;
    if (textureFlags.x != 0)
    {
        // Derivative-built tangent frame avoids requiring imported tangents in the OBJ vertex format.
        float3 dpdx = ddx(input.worldPosition);
        float3 dpdy = ddy(input.worldPosition);
        float2 duvdx = ddx(input.uv);
        float2 duvdy = ddy(input.uv);
        float3 tangent = normalize(dpdx * duvdy.y - dpdy * duvdx.y);
        float3 bitangent = normalize(-dpdx * duvdy.x + dpdy * duvdx.x);
        float3 mappedNormal = normalTexture.Sample(diffuseSampler, input.uv).xyz * 2.0 - 1.0;
        mappedNormal.xy *= advancedMaterial.x;
        n = normalize(tangent * mappedNormal.x + bitangent * mappedNormal.y + n * mappedNormal.z);
    }
    float3 v = normalize(cameraPosition - input.worldPosition);
    float3 l = normalize(-sunDirection);
    float3 h = normalize(v + l);
    float4 roughnessSample = roughnessTexture.Sample(diffuseSampler, input.uv);
    float4 metallicSample = metallicTexture.Sample(diffuseSampler, input.uv);
    float roughnessMapValue = textureFlags.y == 2 ? roughnessSample.g : roughnessSample.r;
    float metallicMapValue = textureFlags.z == 2 ? metallicSample.b : metallicSample.r;
    float roughness = textureFlags.y != 0
        ? clamp(roughnessMapValue, 0.04, 1.0)
        : clamp(materialProperties.x, 0.04, 1.0);
    float metallic = textureFlags.z != 0
        ? saturate(metallicMapValue)
        : saturate(materialProperties.y);
    float4 sampled = useTexture != 0 ? diffuseTexture.Sample(diffuseSampler, input.uv) : float4(input.color.rgb, 1.0);
    const float3 positionDx = ddx(input.worldPosition);
    const float3 positionDy = ddy(input.worldPosition);
    const float snowFootprint = sqrt(max(length(positionDx.xz) * length(positionDy.xz), 1.0e-8));
    if (advancedMaterial.w > 0.5 && advancedMaterial.w < 1.5)
    {
        // Dithered alpha test: the cutoff is jittered per pixel with interleaved gradient noise so
        // foliage edges resolve into soft, grainy-then-temporally-smoothed coverage instead of a
        // hard stair-stepped cut. Fully opaque and fully clear texels are unaffected.
        const float edgeNoise = frac(52.9829189 * frac(dot(input.position.xy, float2(0.06711056, 0.00583715))));
        clip(sampled.a - (advancedMaterial.z + (edgeNoise - 0.5) * 0.30));
    }
    float3 albedo = max(sampled.rgb * baseColorFactor.rgb, 0.0);
    if (useTexture == 0)
    {
        // World-space, multi-frequency material breakup gives large surfaces natural variation
        // without obvious UV repetition or the blocky cells of a single-frequency hash.
        float broad = ValueNoise(input.worldPosition * 0.11);
        float medium = ValueNoise(input.worldPosition * 0.83 + 17.0);
        float fine = HashNoise(floor(input.worldPosition * 17.0));
        float fleck = HashNoise(floor(input.worldPosition * 61.0 + 3.0));
        // World-space tiled albedo maps add coherent surface character without UV seams:
        // green-dominant vertices use moss/grass, warm vertices use weathered timber,
        // and neutral vertices use fractured stone/gravel.
        float3 baseVertexColor = max(input.color.rgb, 0.001);
        float grassWeight = step(baseVertexColor.r * 1.12, baseVertexColor.g) *
                            step(baseVertexColor.b * 1.08, baseVertexColor.g);
        float woodWeight = (1.0 - grassWeight) * step(baseVertexColor.g * 1.12, baseVertexColor.r);
        float3 projectionWeights = abs(n);
        projectionWeights /= max(projectionWeights.x + projectionWeights.y + projectionWeights.z, 0.0001);
        float3 grassX = grassAlbedoTexture.Sample(diffuseSampler, input.worldPosition.zy * 0.72).rgb;
        float3 grassY = grassAlbedoTexture.Sample(diffuseSampler, input.worldPosition.xz * 0.72).rgb;
        float3 grassZ = grassAlbedoTexture.Sample(diffuseSampler, input.worldPosition.xy * 0.72).rgb;
        float3 grassAlbedo = grassX * projectionWeights.x + grassY * projectionWeights.y + grassZ * projectionWeights.z;
        float3 rockX = rockAlbedoTexture.Sample(diffuseSampler, input.worldPosition.zy * 0.58).rgb;
        float3 rockY = rockAlbedoTexture.Sample(diffuseSampler, input.worldPosition.xz * 0.58).rgb;
        float3 rockZ = rockAlbedoTexture.Sample(diffuseSampler, input.worldPosition.xy * 0.58).rgb;
        float3 rockAlbedo = rockX * projectionWeights.x + rockY * projectionWeights.y + rockZ * projectionWeights.z;
        float3 woodAlbedo = woodAlbedoTexture.Sample(diffuseSampler,
            float2(input.worldPosition.x * 0.9, input.worldPosition.y * 1.8)).rgb;
        float3 generatedAlbedo = lerp(rockAlbedo, grassAlbedo, grassWeight);
        generatedAlbedo = lerp(generatedAlbedo, woodAlbedo, woodWeight);
        albedo *= lerp(float3(1.0, 1.0, 1.0), generatedAlbedo, 0.58);
        albedo *= lerp(0.78, 1.16, broad)
                * lerp(0.88, 1.12, medium)
                * lerp(0.94, 1.06, fine)
                * lerp(0.97, 1.035, fleck);
        // High-frequency grain and mineral flecks add non-uniform response at grazing angles.
        float micro = ValueNoise(input.worldPosition * 24.0);
        albedo *= lerp(0.94, 1.05, micro);
        roughness = saturate(roughness + (medium - 0.5) * 0.14);
        // Derivative-based procedural bump gives untextured world surfaces subtle relief
        // without requiring per-vertex tangents on the merged procedural mesh.
        float heightField = ValueNoise(input.worldPosition * 8.5) * 0.7 +
                            ValueNoise(input.worldPosition * 22.0) * 0.3;
        float3 dpdx = ddx(input.worldPosition);
        float3 tangent = normalize(dpdx - n * dot(dpdx, n));
        float3 bitangent = normalize(cross(n, tangent));
        float heightDx = ddx(heightField);
        float heightDy = ddy(heightField);
        n = normalize(n - tangent * heightDx * 1.8 - bitangent * heightDy * 1.8);
    }
    float nDotL = saturate(dot(n, l));
    float nDotV = max(saturate(dot(n, v)), 0.001);
    if (snowSurface > 0.5)
    {
        const float2 snowWind = environmentFogColor.w > 0.5 && dot(environmentWind.xy, environmentWind.xy) > 0.0001
            ? normalize(environmentWind.xy) : float2(0.914, 0.406);
        ShadeSnowSurface(input.worldPosition, snowFootprint, snowWind, n, albedo);
        h = normalize(v + l);
    }
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float3 f = FresnelSchlick(saturate(dot(h, v)), f0);
    float ndf = DistributionGGX(n, h, roughness);
    float geometry = GeometrySmith(n, v, l, roughness);
    float3 specular = (ndf * geometry * f) / max(4.0 * nDotV * max(nDotL, 0.001), 0.001);
    float3 kD = (1.0 - f) * (1.0 - metallic);
    float3 radiance = environmentFogColor.w > 0.5
        ? environmentSunColor.rgb * environmentSunColor.w
        : float3(4.2, 3.45, 2.55);
    float shadow = CalculateShadow(input.worldPosition, n, l);
    float3 direct = (kD * albedo / 3.14159265 + specular) * radiance * nDotL * shadow;
    [loop] for (uint lightIndex = 0U; lightIndex < min((uint)pointLightParameters.x, 8U); ++lightIndex)
    {
        const float3 toPointLight = pointLightPositionRange[lightIndex].xyz - input.worldPosition;
        const float distanceSquared = dot(toPointLight, toPointLight);
        const float distanceToLight = sqrt(max(distanceSquared, 0.0001));
        const float lightRange = pointLightPositionRange[lightIndex].w;
        const float rangeFade = saturate(1.0 - distanceToLight / max(lightRange, 0.001));
        const float attenuation = rangeFade * rangeFade / max(distanceSquared, 0.25);
        const float3 localL = toPointLight / distanceToLight;
        const float localNdotL = saturate(dot(n, localL));
        if (localNdotL <= 0.0) continue;
        const float3 localH = normalize(v + localL);
        const float3 localF = FresnelSchlick(saturate(dot(localH, v)), f0);
        const float localNdf = DistributionGGX(n, localH, roughness);
        const float localGeometry = GeometrySmith(n, v, localL, roughness);
        const float3 localSpecular = (localNdf * localGeometry * localF) /
            max(4.0 * nDotV * max(localNdotL, 0.001), 0.001);
        const float3 localKD = (1.0 - localF) * (1.0 - metallic);
        const float3 localRadiance = pointLightColorIntensity[lightIndex].rgb *
            pointLightColorIntensity[lightIndex].w * attenuation;
        direct += (localKD * albedo / 3.14159265 + localSpecular) * localRadiance * localNdotL;
    }
    // Snow transmits a small amount of light beneath its surface. Restrict the
    // effect to bright, rough dielectrics so timber, foliage and ice stay distinct.
    float snowSubsurfaceMask = saturate((min(albedo.r, min(albedo.g, albedo.b)) - 0.70) * 5.0) *
        saturate((roughness - 0.58) * 2.4) * (1.0 - metallic);
    float wrappedSnowDiffuse = saturate((dot(n, l) + 0.32) / 1.32);
    float snowBackScatter = pow(saturate(dot(-l, v)), 3.0);
    float3 snowTransmission = albedo * radiance *
        (wrappedSnowDiffuse * 0.075 + snowBackScatter * 0.12) *
        snowSubsurfaceMask * lerp(0.35, 1.0, shadow);
    direct += snowTransmission;
    if (snowSurface > 0.5)
        direct += radiance * shadow * saturate(dot(n, l) * 4.0) *
            SnowGlint(input.worldPosition, n, h, snowFootprint) * 1.6;
    float ambientOcclusionSample = textureFlags.w != 0
        ? saturate(ambientOcclusionTexture.Sample(diffuseSampler, input.uv).r) : 1.0;
    float ambientOcclusion = lerp(1.0, ambientOcclusionSample, saturate(advancedMaterial.y));
    float3 ambient;
    if (environmentFogColor.w > 0.5)
    {
        float3 diffuseIrradiance = input.diffuseIrradiance;
        float3 environmentReflection = EvaluateEnvironmentSH(reflect(-v, n), false, roughness);
        float3 diffuseAmbient = diffuseIrradiance * albedo * (1.0 - metallic) *
            (1.0 / 3.14159265) * ambientOcclusion;
        float3 specularAmbient = environmentReflection * f * ambientOcclusion;
        ambient = diffuseAmbient * 0.72 + specularAmbient * 0.85;
    }
    else
    {
        float3 skyZenith = float3(0.18, 0.29, 0.43);
        float3 skyGround = float3(0.055, 0.052, 0.045);
        float3 diffuseFallback = lerp(skyGround, skyZenith, saturate(n.y * 0.5 + 0.5));
        float3 reflectedFallback = lerp(
            lerp(skyGround, skyZenith, saturate(reflect(-v, n).y * 0.5 + 0.5)),
            float3(0.78, 0.47, 0.29), pow(saturate(1.0 - abs(reflect(-v, n).y)), 1.6) * 0.32);
        reflectedFallback = lerp(reflectedFallback, diffuseFallback, roughness * roughness);
        ambient = (diffuseFallback * albedo * (1.0 - metallic) * ambientOcclusion * 0.72
            + reflectedFallback * f * (1.0 - roughness * 0.72) * ambientOcclusion * 0.85);
    }
    // Keep scene shading in linear HDR. Tone mapping and display transfer happen once
    // after the full scene has been composited, so bright highlights can bloom correctly.
    // Directional shadowing also attenuates environment fill so bright snow does not wash out cast shadows.
    ambient *= lerp(0.42, 1.0, shadow);
    float3 emissive = emissiveFactor.rgb;
    if (advancedTextureFlags.x != 0)
        emissive *= emissiveTexture.Sample(diffuseSampler, input.uv).rgb;
    float3 color = direct + ambient + emissive;
    float distanceToCamera = distance(cameraPosition, input.worldPosition);
    float fog = saturate(1.0 - exp(-max(distanceToCamera - fogStart, 0.0) * fogDensity));
    float3 fogColor = environmentFogColor.w > 0.5
        ? environmentFogColor.rgb : float3(0.42, 0.48, 0.55);
    return float4(lerp(color, fogColor, fog), sampled.a * baseColorFactor.a);
}
)";

constexpr char kPostProcessShaderSource[] = R"(
Texture2D sceneTexture : register(t0);
Texture2D depthTexture : register(t1);
Texture2D historyTexture : register(t2);
SamplerState sceneSampler : register(s0);
cbuffer TemporalConstants : register(b0)
{
    float4x4 inverseCurrentViewProjection;
    float4x4 previousViewProjection;
    uint historyValid;
    float3 temporalPadding;
    float4 postProcessParameters;
    float4 gradeParameters;
    float4 gradeSeed;
};
float3 ApplyCameraGrade(float3 display, float2 uv, float4 grade, float seed)
{
    // Restrained, display-referred camera response: gentle contrast about mid grey, mild
    // desaturation, a soft lens vignette and luminance-weighted film grain.
    const float luma = dot(display, float3(0.2126, 0.7152, 0.0722));
    display = lerp(luma.xxx, display, grade.y);
    display = saturate((display - 0.5) * grade.x + 0.5);
    const float2 centred = uv * 2.0 - 1.0;
    const float radius = dot(centred, centred) * 0.5;
    display *= 1.0 - grade.z * smoothstep(0.25, 1.0, radius);
    const float2 pixel = uv * 1000.0 + seed;
    const float noise = frac(sin(dot(pixel, float2(12.9898, 78.233))) * 43758.5453) +
        frac(sin(dot(pixel.yx, float2(39.3468, 11.135))) * 24634.6345) - 1.0;
    const float weight = 1.0 - 0.6 * dot(display, float3(0.3333, 0.3333, 0.3333));
    return saturate(display + noise * grade.w * weight);
}
struct PostProcessOutput
{
    float4 displayColor : SV_TARGET0;
    float4 historyColor : SV_TARGET1;
};
struct PixelInput { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
float3 ACESFilm(float3 x)
{
    return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}
float3 LinearToSRGB(float3 linearColor)
{
    linearColor = max(linearColor, 0.0);
    float3 low = linearColor * 12.92;
    float3 high = 1.055 * pow(linearColor, 1.0 / 2.4) - 0.055;
    return lerp(low, high, step(0.0031308, linearColor));
}
PostProcessOutput PSMain(PixelInput input)
{
    float3 scene = sceneTexture.Sample(sceneSampler, input.uv).rgb;
    uint depthWidth, depthHeight;
    depthTexture.GetDimensions(depthWidth, depthHeight);
    float2 depthTexel = 1.0 / float2(max(depthWidth, 1u), max(depthHeight, 1u));
    float centerDepth = depthTexture.SampleLevel(sceneSampler, input.uv, 0).r;
    float occlusion = 0.0;
    float validSamples = 0.0;
    // Depth-aware screen-space contact occlusion. Ignore sky/far-plane pixels.
    if (centerDepth < 0.9999)
    {
        const float2 offsets[6] = {
            float2(1,0), float2(-1,0), float2(0,1), float2(0,-1),
            float2(2,1), float2(-2,-1)
        };
        [unroll] for (int i = 0; i < 6; ++i)
        {
            float sampleDepth = depthTexture.SampleLevel(sceneSampler,
                saturate(input.uv + offsets[i] * depthTexel * 2.0), 0).r;
            if (sampleDepth < 0.9999)
            {
                float delta = centerDepth - sampleDepth;
                float rangeWeight = saturate(1.0 - abs(delta) * 140.0);
                occlusion += step(0.00018, delta) * rangeWeight;
                validSamples += 1.0;
            }
        }
    }
    float ao = 1.0 - saturate(occlusion / max(validSamples, 1.0)) *
        saturate(postProcessParameters.y);
    float2 texel;
    // A thresholded 3x3 gather keeps highlight bloom while limiting full-screen texture reads.
    uint width, height;
    sceneTexture.GetDimensions(width, height);
    texel = 1.0 / float2(max(width, 1u), max(height, 1u));
    float3 bloom = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            float2 uv = saturate(input.uv + float2(x, y) * texel * 5.0);
            float3 sampleColor = sceneTexture.Sample(sceneSampler, uv).rgb;
            float luminance = dot(sampleColor, float3(0.2126, 0.7152, 0.0722));
            float contribution = smoothstep(postProcessParameters.w,
                postProcessParameters.w * 2.4, luminance);
            bloom += sampleColor * contribution;
        }
    }
    bloom *= (1.0 / 9.0);
    float3 currentHdr = max(scene * ao, 0.0);
    float3 temporalHdr = currentHdr;
    if (historyValid != 0)
    {
        float depth = centerDepth;
        float2 historyUv = input.uv;
        if (depth < 0.9999)
        {
            float4 clipPosition = float4(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0, depth, 1.0);
            float4 worldPosition = mul(inverseCurrentViewProjection, clipPosition);
            worldPosition /= max(abs(worldPosition.w), 0.00001) * sign(worldPosition.w);
            float4 previousClip = mul(previousViewProjection, worldPosition);
            if (previousClip.w > 0.0001)
            {
                float2 previousNdc = previousClip.xy / previousClip.w;
                historyUv = float2(previousNdc.x * 0.5 + 0.5, 0.5 - previousNdc.y * 0.5);
            }
            else
            {
                historyUv = float2(-1.0, -1.0);
            }
        }
        // Neighborhood clipping rejects much of the stale history at disocclusions
        // and high-contrast edges, limiting trails without requiring motion vectors.
        if (all(historyUv >= 0.001) && all(historyUv <= 0.999))
        {
            float3 neighborhoodMin = currentHdr;
            float3 neighborhoodMax = currentHdr;
            [unroll] for (int y = -1; y <= 1; ++y)
            {
                [unroll] for (int x = -1; x <= 1; ++x)
                {
                    float2 tapUv = saturate(input.uv + float2(x, y) * depthTexel);
                    float3 tap = max(sceneTexture.SampleLevel(sceneSampler, tapUv, 0).rgb * ao, 0.0);
                    neighborhoodMin = min(neighborhoodMin, tap);
                    neighborhoodMax = max(neighborhoodMax, tap);
                }
            }
            float3 history = historyTexture.SampleLevel(sceneSampler, historyUv, 0).rgb;
            history = clamp(history, neighborhoodMin - 0.04, neighborhoodMax + 0.04);
            // Conservative accumulation favors the current frame to reduce moving-object ghosting.
            temporalHdr = lerp(currentHdr, history, 0.86);
        }
    }
    float3 hdr = max(temporalHdr + bloom * postProcessParameters.z, 0.0) *
        exp2(postProcessParameters.x);
    float3 mapped = ApplyCameraGrade(LinearToSRGB(ACESFilm(hdr)), input.uv, gradeParameters, gradeSeed.x);
    PostProcessOutput output;
    output.displayColor = float4(mapped, 1.0);
    output.historyColor = float4(temporalHdr, 1.0);
    return output;
}
)";

constexpr char kShadowShaderSource[] = R"(
cbuffer SceneConstants : register(b0)
{
    float4x4 worldViewProjection;
    float4x4 world;
    uint useTexture;
    float3 padding;
    float3 cameraPosition;
    float fogDensity;
    float3 sunDirection;
    float fogStart;
    float4 materialProperties;
    float4 baseColorFactor;
    uint4 textureFlags;
    uint4 advancedTextureFlags;
    float4 emissiveFactor;
    float4 advancedMaterial;
    float4x4 lightViewProjection[3];
    float4 cascadeSplits;
};
struct VertexInput { float3 position : POSITION; };
float4 VSMain(VertexInput input) : SV_POSITION
{
    return mul(lightViewProjection[0], mul(world, float4(input.position, 1.0)));
}
)";

constexpr char kSkyShaderSource[] = VANTA_SKY_CLOUDS_HLSL R"(
cbuffer SkyConstants : register(b0)
{
    float4 horizonColor;
    float4 zenithColor;
    float4 sunColor;
    float4 sunParameters;
    float4 rayForward;
    float4 rayRight;
    float4 rayUp;
    float4 sunWorld;
};
struct SkyVertexOutput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};
SkyVertexOutput VSMain(uint vertexId : SV_VertexID)
{
    SkyVertexOutput output;
    float2 p = float2((vertexId << 1) & 2, vertexId & 2);
    output.position = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 1.0, 1.0);
    output.uv = p;
    return output;
}
float4 PSMain(SkyVertexOutput input) : SV_TARGET
{
    float t = saturate(input.uv.y);
    float customEnvironment = step(0.5, sunParameters.w);
    if (customEnvironment > 0.5)
    {
        float3 direction = normalize(rayForward.xyz + rayRight.xyz * (input.uv.x * 2.0 - 1.0) +
            rayUp.xyz * (1.0 - input.uv.y * 2.0));
        return float4(OvercastSky(direction, sunWorld.xyz, horizonColor.rgb,
            zenithColor.rgb, sunColor.rgb), 1.0);
    }
    float3 defaultZenith = float3(0.018, 0.035, 0.085);
    float3 defaultUpperSky = float3(0.055, 0.12, 0.22);
    float3 defaultHorizon = float3(0.92, 0.43, 0.22);
    float3 defaultLowerHorizon = float3(0.36, 0.40, 0.46);
    float3 skyZenith = lerp(defaultZenith, zenithColor.rgb, customEnvironment);
    float3 skyUpper = lerp(defaultUpperSky, zenithColor.rgb * 0.82, customEnvironment);
    float3 skyHorizon = lerp(defaultHorizon, horizonColor.rgb, customEnvironment);
    float3 skyLower = lerp(defaultLowerHorizon, horizonColor.rgb * 0.72, customEnvironment);
    float3 sky = lerp(skyZenith, skyUpper, smoothstep(0.0, 0.55, t));
    sky = lerp(sky, skyHorizon, smoothstep(0.48, 0.78, t) * 0.72);
    sky = lerp(sky, skyLower, smoothstep(0.74, 1.0, t) * 0.65);
    float2 sunDelta = (input.uv - sunParameters.xy) * float2(1.0, 1.7);
    float sun = exp(-dot(sunDelta, sunDelta) * 120.0);
    float glow = exp(-dot(sunDelta, sunDelta) * 10.0);
    float3 solarDisc = lerp(float3(1.0, 0.45, 0.18), sunColor.rgb, customEnvironment);
    float daylight = sunParameters.z;
    sky += solarDisc * (sun * 2.0 * daylight + glow * 0.22 * saturate(daylight + 0.18));
    float horizonScatter = exp(-abs(t - 0.58) * 8.0);
    sky += skyHorizon * horizonScatter * 0.035;
    return float4(sky, 1.0);
}
)";

bool CreateDepthResources(
    ID3D11Device* device,
    const UINT width,
    const UINT height,
    Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView>& view,
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& shaderResource)
{
    D3D11_TEXTURE2D_DESC description{};
    description.Width = width;
    description.Height = height;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_R24G8_TYPELESS;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;

    D3D11_DEPTH_STENCIL_VIEW_DESC depthViewDescription{};
    depthViewDescription.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthViewDescription.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC shaderViewDescription{};
    shaderViewDescription.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    shaderViewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    shaderViewDescription.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateTexture2D(&description, nullptr, texture.GetAddressOf())) ||
        FAILED(device->CreateDepthStencilView(texture.Get(), &depthViewDescription, view.GetAddressOf())) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), &shaderViewDescription, shaderResource.GetAddressOf())))
    {
        LogError("Could not create the shader-readable depth buffer.");
        return false;
    }
    return true;
}
}

bool ValidateD3D11SceneShader(std::string& error)
{
    const auto compile = [&error](const char* entryPoint, const char* profile)
    {
        Microsoft::WRL::ComPtr<ID3DBlob> bytecode;
        Microsoft::WRL::ComPtr<ID3DBlob> errors;
        const HRESULT result = D3DCompile(kShaderSource, sizeof(kShaderSource) - 1U,
            nullptr, nullptr, nullptr, entryPoint, profile, D3DCOMPILE_ENABLE_STRICTNESS,
            0U, bytecode.GetAddressOf(), errors.GetAddressOf());
        if (SUCCEEDED(result))
            return true;
        error = errors
            ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                errors->GetBufferSize())
            : std::string("D3D11 scene shader compilation failed without diagnostics.");
        return false;
    };
    if (!compile("VSMain", "vs_4_0") || !compile("PSMain", "ps_5_0"))
        return false;
    error.clear();
    return true;
}

bool D3D11Renderer::Initialize(const HWND window, const int width, const int height)
{
    DXGI_SWAP_CHAIN_DESC swapChainDescription{};
    swapChainDescription.BufferCount = 2;
    swapChainDescription.BufferDesc.Width = static_cast<UINT>(width);
    swapChainDescription.BufferDesc.Height = static_cast<UINT>(height);
    swapChainDescription.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapChainDescription.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDescription.OutputWindow = window;
    swapChainDescription.SampleDesc.Count = 1;
    swapChainDescription.Windowed = TRUE;
    swapChainDescription.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    constexpr D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL selectedFeatureLevel{};
    const HRESULT deviceResult = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, featureLevels,
        static_cast<UINT>(std::size(featureLevels)), D3D11_SDK_VERSION,
        &swapChainDescription, m_swapChain.GetAddressOf(), m_device.GetAddressOf(),
        &selectedFeatureLevel, m_context.GetAddressOf());

    if (FAILED(deviceResult))
    {
        LogError("Direct3D 11 device/swap-chain creation failed.");
        return false;
    }

    m_width = static_cast<UINT>(width);
    m_height = static_cast<UINT>(height);

    D3D11_QUERY_DESC timestampDescription{D3D11_QUERY_TIMESTAMP, 0};
    D3D11_QUERY_DESC disjointDescription{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    bool gpuProfilerReady = true;
    for (GpuProfileFrame& frame : m_gpuProfileFrames)
    {
        if (FAILED(m_device->CreateQuery(&timestampDescription, frame.start.GetAddressOf())) ||
            FAILED(m_device->CreateQuery(&timestampDescription, frame.end.GetAddressOf())) ||
            FAILED(m_device->CreateQuery(&disjointDescription, frame.disjoint.GetAddressOf())))
        {
            gpuProfilerReady = false;
            break;
        }
    }
    if (!gpuProfilerReady)
    {
        for (GpuProfileFrame& frame : m_gpuProfileFrames)
        {
            frame.start.Reset();
            frame.end.Reset();
            frame.disjoint.Reset();
        }
        LogInfo("D3D11 GPU timestamp profiler unavailable; continuing without GPU timing.");
    }
    else
    {
        LogInfo("D3D11 GPU timestamp profiler enabled (whole-frame GPU time, averaged every 120 samples).");
    }

    if (!CreateRenderTarget() || !CreateDepthTarget() || !CreateShadowResources() || !CreatePipeline() || !CreateTemporalTargets())
    {
        return false;
    }

    LogInfo("Direct3D 11 renderer initialized (PBR scene, cascaded shadows, HDR post-processing, temporal AA).");
    return true;
}



bool D3D11Renderer::CreateDepthTarget()
{
    m_depthTexture.Reset();
    m_depthStencil.Reset();
    m_depthShaderResource.Reset();
    return CreateDepthResources(m_device.Get(), m_width, m_height, m_depthTexture, m_depthStencil, m_depthShaderResource);
}



bool D3D11Renderer::CreatePipeline()
{
    Microsoft::WRL::ComPtr<ID3DBlob> vertexBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> pixelBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;

    const HRESULT vertexCompile = D3DCompile(
        kShaderSource, sizeof(kShaderSource) - 1, "vanta_vertex", nullptr, nullptr,
        "VSMain", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        vertexBytecode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(vertexCompile))
    {
        LogError("Vertex shader compilation failed.");
        if (errors) { OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer())); }
        return false;
    }

    errors.Reset();
    const HRESULT pixelCompile = D3DCompile(
        kShaderSource, sizeof(kShaderSource) - 1, "vanta_pixel", nullptr, nullptr,
        "PSMain", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0,
        pixelBytecode.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(pixelCompile))
    {
        std::string message = "Pixel shader compilation failed";
        if (errors && errors->GetBufferPointer()) {
            message += ": ";
            message.append(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize());
            OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        }
        LogError(message.c_str());
        return false;
    }

    if (FAILED(m_device->CreateVertexShader(vertexBytecode->GetBufferPointer(), vertexBytecode->GetBufferSize(), nullptr, m_vertexShader.GetAddressOf())) ||
        FAILED(m_device->CreatePixelShader(pixelBytecode->GetBufferPointer(), pixelBytecode->GetBufferSize(), nullptr, m_pixelShader.GetAddressOf())))
    {
        LogError("Could not create the Direct3D shader objects.");
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> shadowVertexBytecode;
    errors.Reset();
    if (FAILED(D3DCompile(kShadowShaderSource, sizeof(kShadowShaderSource) - 1, "vanta_shadow_vertex", nullptr, nullptr,
            "VSMain", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, shadowVertexBytecode.GetAddressOf(), errors.GetAddressOf()))) {
        LogError("Shadow vertex shader compilation failed.");
        if (errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        return false;
    }
    if (FAILED(m_device->CreateVertexShader(shadowVertexBytecode->GetBufferPointer(), shadowVertexBytecode->GetBufferSize(), nullptr,
            m_shadowVertexShader.GetAddressOf()))) {
        LogError("Could not create the shadow vertex shader.");
        return false;
    }
    constexpr D3D11_INPUT_ELEMENT_DESC shadowInputElement = {
        "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0
    };
    if (FAILED(m_device->CreateInputLayout(&shadowInputElement, 1, shadowVertexBytecode->GetBufferPointer(),
            shadowVertexBytecode->GetBufferSize(), m_shadowInputLayout.GetAddressOf()))) {
        LogError("Could not create the shadow input layout.");
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> skyVertexBytecode;
    Microsoft::WRL::ComPtr<ID3DBlob> skyPixelBytecode;
    errors.Reset();
    if (FAILED(D3DCompile(kSkyShaderSource, sizeof(kSkyShaderSource) - 1, "vanta_sky_vertex", nullptr, nullptr,
            "VSMain", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, skyVertexBytecode.GetAddressOf(), errors.GetAddressOf()))) {
        LogError("Sky vertex shader compilation failed.");
        if (errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        return false;
    }
    errors.Reset();
    if (FAILED(D3DCompile(kSkyShaderSource, sizeof(kSkyShaderSource) - 1, "vanta_sky_pixel", nullptr, nullptr,
            "PSMain", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, skyPixelBytecode.GetAddressOf(), errors.GetAddressOf()))) {
        LogError("Sky pixel shader compilation failed.");
        if (errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        return false;
    }
    if (FAILED(m_device->CreateVertexShader(skyVertexBytecode->GetBufferPointer(), skyVertexBytecode->GetBufferSize(), nullptr, m_skyVertexShader.GetAddressOf())) ||
        FAILED(m_device->CreatePixelShader(skyPixelBytecode->GetBufferPointer(), skyPixelBytecode->GetBufferSize(), nullptr, m_skyPixelShader.GetAddressOf()))) {
        LogError("Could not create the sky shader objects.");
        return false;
    }
    D3D11_BUFFER_DESC skyBufferDescription{};
    skyBufferDescription.ByteWidth = sizeof(SkyConstants);
    skyBufferDescription.Usage = D3D11_USAGE_DYNAMIC;
    skyBufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    skyBufferDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&skyBufferDescription, nullptr, m_skyConstantsBuffer.GetAddressOf()))) {
        LogError("Could not create world sky constants.");
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> postProcessBytecode;
    errors.Reset();
    if (FAILED(D3DCompile(kPostProcessShaderSource, sizeof(kPostProcessShaderSource) - 1,
            "vanta_postprocess", nullptr, nullptr, "PSMain", "ps_4_0",
            D3DCOMPILE_ENABLE_STRICTNESS, 0, postProcessBytecode.GetAddressOf(), errors.GetAddressOf()))) {
        LogError("HDR post-processing shader compilation failed.");
        if (errors) OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        return false;
    }
    if (FAILED(m_device->CreatePixelShader(postProcessBytecode->GetBufferPointer(),
            postProcessBytecode->GetBufferSize(), nullptr, m_postProcessPixelShader.GetAddressOf()))) {
        LogError("Could not create the HDR post-processing shader.");
        return false;
    }
    D3D11_BUFFER_DESC temporalBufferDescription{};
    temporalBufferDescription.ByteWidth = sizeof(TemporalConstants);
    temporalBufferDescription.Usage = D3D11_USAGE_DYNAMIC;
    temporalBufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    temporalBufferDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&temporalBufferDescription, nullptr, m_postProcessTemporalBuffer.GetAddressOf()))) {
        LogError("Could not create temporal anti-aliasing constants.");
        return false;
    }
    D3D11_DEPTH_STENCIL_DESC skyDepthDescription{};
    skyDepthDescription.DepthEnable = FALSE;
    skyDepthDescription.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    skyDepthDescription.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (FAILED(m_device->CreateDepthStencilState(&skyDepthDescription, m_skyDepthState.GetAddressOf()))) {
        LogError("Could not create the sky depth state.");
        return false;
    }

    constexpr D3D11_INPUT_ELEMENT_DESC inputElements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    if (FAILED(m_device->CreateInputLayout(inputElements, static_cast<UINT>(std::size(inputElements)),
            vertexBytecode->GetBufferPointer(), vertexBytecode->GetBufferSize(), m_inputLayout.GetAddressOf())))
    {
        LogError("Could not create the vertex input layout.");
        return false;
    }

    D3D11_BUFFER_DESC vertexDescription{};
    vertexDescription.ByteWidth = sizeof(kCubeVertices);
    vertexDescription.Usage = D3D11_USAGE_IMMUTABLE;
    vertexDescription.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vertexData{};
    vertexData.pSysMem = kCubeVertices;
    if (FAILED(m_device->CreateBuffer(&vertexDescription, &vertexData, m_vertexBuffer.GetAddressOf())))
    {
        LogError("Could not create the cube vertex buffer.");
        return false;
    }

    D3D11_BUFFER_DESC indexDescription{};
    indexDescription.ByteWidth = sizeof(kCubeIndices);
    indexDescription.Usage = D3D11_USAGE_IMMUTABLE;
    indexDescription.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA indexData{};
    indexData.pSysMem = kCubeIndices;
    if (FAILED(m_device->CreateBuffer(&indexDescription, &indexData, m_indexBuffer.GetAddressOf())))
    {
        LogError("Could not create the cube index buffer.");
        return false;
    }

    const std::filesystem::path modelDirectory = std::filesystem::path{VANTA_ASSET_DIR} / "models";
    const std::filesystem::path glbPath = modelDirectory / "stone_house.glb";
    const std::filesystem::path gltfPath = modelDirectory / "stone_house.gltf";
    const std::filesystem::path objPath = modelDirectory / "stone_house.obj";
    const std::filesystem::path modelPath = std::filesystem::exists(glbPath) ? glbPath
        : (std::filesystem::exists(gltfPath) ? gltfPath : objPath);
    assets::CpuModel model;
    std::string importError;
    const std::string extension = modelPath.extension().string();
    const bool loadedModel = (extension == ".glb" || extension == ".gltf")
        ? assets::LoadGltf(modelPath, model, importError)
        : assets::LoadWavefrontObj(modelPath, model, importError);
    if (!loadedModel) {
        LogError(importError.c_str());
        return false;
    }
    // Keep the OBJ/MTL loader compatible while giving both import paths the same
    // per-material/per-submesh representation consumed by the GPU renderer.
    if (model.materials.empty()) {
        assets::CpuMaterial material;
        material.diffuseTexture = model.diffuseTexture;
        material.normalTexture = model.normalTexture;
        material.roughnessTexture = model.roughnessTexture;
        material.metallicTexture = model.metallicTexture;
        material.ambientOcclusionTexture = model.ambientOcclusionTexture;
        material.baseColor = model.baseColor;
        material.roughness = model.roughness;
        material.metallic = model.metallic;
        model.materials.push_back(std::move(material));
    }
    if (model.submeshes.empty())
        model.submeshes.push_back({0U, static_cast<std::uint32_t>(model.indices.size()), 0U});
    if (model.materials.empty() || std::any_of(model.submeshes.begin(), model.submeshes.end(),
            [&](const assets::CpuSubmesh& submesh) { return submesh.materialIndex >= model.materials.size(); })) {
        LogError("Imported model has an invalid material/submesh reference.");
        return false;
    }
    m_modelSubmeshes.clear();
    for (const assets::CpuSubmesh& submesh : model.submeshes)
        m_modelSubmeshes.push_back({submesh.firstIndex, submesh.indexCount, submesh.materialIndex});
    std::vector<Vertex> modelVertices;
    modelVertices.reserve(model.vertices.size());
    for (const assets::ModelVertex& source : model.vertices) {
        modelVertices.push_back({{source.position.x, source.position.y, source.position.z},
            {source.normal.x, source.normal.y, source.normal.z}, {1.0F, 1.0F, 1.0F, 1.0F},
            {source.u, source.v}});
    }
    if (modelVertices.empty() || model.indices.empty() ||
        modelVertices.size() * sizeof(Vertex) > std::numeric_limits<UINT>::max() ||
        model.indices.size() * sizeof(unsigned int) > std::numeric_limits<UINT>::max()) {
        LogError("Imported model has invalid or excessive geometry.");
        return false;
    }

    D3D11_BUFFER_DESC modelVertexDescription{};
    modelVertexDescription.ByteWidth = static_cast<UINT>(modelVertices.size() * sizeof(Vertex));
    modelVertexDescription.Usage = D3D11_USAGE_IMMUTABLE;
    modelVertexDescription.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA modelVertexData{};
    modelVertexData.pSysMem = modelVertices.data();
    if (FAILED(m_device->CreateBuffer(&modelVertexDescription, &modelVertexData, m_modelVertexBuffer.GetAddressOf()))) {
        LogError("Could not create the imported model vertex buffer.");
        return false;
    }

    D3D11_BUFFER_DESC modelIndexDescription{};
    modelIndexDescription.ByteWidth = static_cast<UINT>(model.indices.size() * sizeof(unsigned int));
    modelIndexDescription.Usage = D3D11_USAGE_IMMUTABLE;
    modelIndexDescription.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA modelIndexData{};
    modelIndexData.pSysMem = model.indices.data();
    if (FAILED(m_device->CreateBuffer(&modelIndexDescription, &modelIndexData, m_modelIndexBuffer.GetAddressOf()))) {
        LogError("Could not create the imported model index buffer.");
        return false;
    }
    m_modelIndexCount = static_cast<UINT>(model.indices.size());

    // Use the same deterministic terrain field as D3D12 and the procedural props.
    constexpr int terrainCells = 256;
    constexpr float terrainExtent = 72.0F;
    const auto terrainHeight = [](const float x, const float z) {
        return world::TerrainHeightAt(x, z);
    };
    std::vector<Vertex> terrainVertices;
    std::vector<unsigned int> terrainIndices;
    terrainVertices.reserve(static_cast<std::size_t>(terrainCells + 1) * (terrainCells + 1));
    terrainIndices.reserve(static_cast<std::size_t>(terrainCells) * terrainCells * 6);
    for (int z = 0; z <= terrainCells; ++z) {
        for (int x = 0; x <= terrainCells; ++x) {
            const float worldX = (static_cast<float>(x) / terrainCells * 2.0F - 1.0F) * terrainExtent;
            const float worldZ = (static_cast<float>(z) / terrainCells * 2.0F - 1.0F) * terrainExtent;
            const float y = terrainHeight(worldX, worldZ);
            const float left = terrainHeight(worldX - 0.12F, worldZ);
            const float right = terrainHeight(worldX + 0.12F, worldZ);
            const float back = terrainHeight(worldX, worldZ - 0.12F);
            const float front = terrainHeight(worldX, worldZ + 0.12F);
            const float nx = (left - right) / 0.24F;
            const float nz = (back - front) / 0.24F;
            const float normalLength = std::sqrt(nx * nx + 1.0F + nz * nz);
            const float slope = 1.0F / normalLength;
            float red = 0.16F, green = 0.29F, blue = 0.13F;
            if (y > -0.15F) { red = 0.31F; green = 0.34F; blue = 0.22F; }
            if (y > 0.10F || slope < 0.88F) { red = 0.34F; green = 0.32F; blue = 0.28F; }
            if (y < -1.55F) { red = 0.12F; green = 0.24F; blue = 0.18F; }
            terrainVertices.push_back({{worldX, y, worldZ}, {nx / normalLength, 1.0F / normalLength, nz / normalLength},
                {red, green, blue, 1.0F}, {worldX * 0.12F, worldZ * 0.12F}});
        }
    }
    for (int z = 0; z < terrainCells; ++z) {
        for (int x = 0; x < terrainCells; ++x) {
            const unsigned int a = static_cast<unsigned int>(z * (terrainCells + 1) + x);
            const unsigned int b = a + static_cast<unsigned int>(terrainCells + 1);
            terrainIndices.insert(terrainIndices.end(), {a, b, a + 1U, a + 1U, b, b + 1U});
        }
    }
    D3D11_BUFFER_DESC terrainVertexDesc{};
    terrainVertexDesc.ByteWidth = static_cast<UINT>(terrainVertices.size() * sizeof(Vertex));
    terrainVertexDesc.Usage = D3D11_USAGE_IMMUTABLE;
    terrainVertexDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA terrainVertexData{};
    terrainVertexData.pSysMem = terrainVertices.data();
    D3D11_BUFFER_DESC terrainIndexDesc{};
    terrainIndexDesc.ByteWidth = static_cast<UINT>(terrainIndices.size() * sizeof(unsigned int));
    terrainIndexDesc.Usage = D3D11_USAGE_IMMUTABLE;
    terrainIndexDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA terrainIndexData{};
    terrainIndexData.pSysMem = terrainIndices.data();
    if (FAILED(m_device->CreateBuffer(&terrainVertexDesc, &terrainVertexData, m_terrainVertexBuffer.GetAddressOf())) ||
        FAILED(m_device->CreateBuffer(&terrainIndexDesc, &terrainIndexData, m_terrainIndexBuffer.GetAddressOf()))) {
        LogError("Could not create procedural terrain buffers.");
        return false;
    }
    m_terrainIndexCount = static_cast<UINT>(terrainIndices.size());

    // Merge the road, stream, timber buildings, dense trees, shrubs, rocks,
    // grass, fencing, logs and utility poles into one static environment mesh.
    std::vector<world::WorldVertex> generatedWorldVertices;
    std::vector<unsigned int> forestIndices;
    world::BuildDetailedWorld(generatedWorldVertices, forestIndices);

    // Partition the merged environment by X/Z so D3D11 can reject whole regions and
    // select progressively cheaper foliage index lists without duplicating vertices.
    struct ForestCpuChunk
    {
        std::array<std::vector<unsigned int>, 3> lodIndices;
        float minY = (std::numeric_limits<float>::max)();
        float maxY = (std::numeric_limits<float>::lowest)();
        bool occupied = false;
    };
    constexpr float forestChunkSize = 18.0F;
    constexpr float forestMinX = -72.0F;
    constexpr float forestMinZ = -72.0F;
    constexpr int forestChunksX = 8;
    constexpr int forestChunksZ = 8;
    std::vector<ForestCpuChunk> forestCpuChunks(
        static_cast<std::size_t>(forestChunksX * forestChunksZ));
    for (std::size_t triangle = 0; triangle + 2U < forestIndices.size(); triangle += 3U) {
        const unsigned int ia = forestIndices[triangle];
        const unsigned int ib = forestIndices[triangle + 1U];
        const unsigned int ic = forestIndices[triangle + 2U];
        if (ia >= generatedWorldVertices.size() || ib >= generatedWorldVertices.size() ||
            ic >= generatedWorldVertices.size()) {
            LogError("Direct3D 11: generated forest mesh contained an out-of-range index.");
            return false;
        }
        const auto& a = generatedWorldVertices[ia];
        const auto& b = generatedWorldVertices[ib];
        const auto& d = generatedWorldVertices[ic];
        const float centerX = (a.position[0] + b.position[0] + d.position[0]) / 3.0F;
        const float centerZ = (a.position[2] + b.position[2] + d.position[2]) / 3.0F;
        const int chunkX = std::clamp(static_cast<int>((centerX - forestMinX) / forestChunkSize),
                                      0, forestChunksX - 1);
        const int chunkZ = std::clamp(static_cast<int>((centerZ - forestMinZ) / forestChunkSize),
                                      0, forestChunksZ - 1);
        ForestCpuChunk& chunk = forestCpuChunks[static_cast<std::size_t>(chunkZ * forestChunksX + chunkX)];
        chunk.occupied = true;
        chunk.minY = std::min({chunk.minY, a.position[1], b.position[1], d.position[1]});
        chunk.maxY = std::max({chunk.maxY, a.position[1], b.position[1], d.position[1]});
        const Vec3 edgeA{b.position[0] - a.position[0], b.position[1] - a.position[1],
                         b.position[2] - a.position[2]};
        const Vec3 edgeB{d.position[0] - a.position[0], d.position[1] - a.position[1],
                         d.position[2] - a.position[2]};
        const float area = edgeA.Cross(edgeB).Length() * 0.5F;
        const float red = (a.color[0] + b.color[0] + d.color[0]) / 3.0F;
        const float green = (a.color[1] + b.color[1] + d.color[1]) / 3.0F;
        const float blue = (a.color[2] + b.color[2] + d.color[2]) / 3.0F;
        const bool foliage = green > red * 1.12F && green > blue * 1.10F;
        chunk.lodIndices[0].insert(chunk.lodIndices[0].end(), {ia, ib, ic});
        if (!foliage || area >= 0.035F)
            chunk.lodIndices[1].insert(chunk.lodIndices[1].end(), {ia, ib, ic});
        if (!foliage || area >= 0.14F)
            chunk.lodIndices[2].insert(chunk.lodIndices[2].end(), {ia, ib, ic});
    }

    std::vector<unsigned int> forestSortedIndices;
    forestSortedIndices.reserve(forestIndices.size());
    m_forestChunks.clear();
    for (int z = 0; z < forestChunksZ; ++z) {
        for (int x = 0; x < forestChunksX; ++x) {
            ForestCpuChunk& source = forestCpuChunks[static_cast<std::size_t>(z * forestChunksX + x)];
            if (!source.occupied || source.lodIndices[0].empty()) continue;
            ForestDrawChunk chunk{};
            chunk.centerX = forestMinX + (static_cast<float>(x) + 0.5F) * forestChunkSize;
            chunk.centerY = (source.minY + source.maxY) * 0.5F;
            chunk.centerZ = forestMinZ + (static_cast<float>(z) + 0.5F) * forestChunkSize;
            const float halfHeight = (source.maxY - source.minY) * 0.5F;
            chunk.radius = std::sqrt(forestChunkSize * forestChunkSize * 0.5F +
                                     halfHeight * halfHeight) + 2.0F;
            for (UINT lod = 0; lod < 3; ++lod) {
                chunk.startIndex[lod] = static_cast<UINT>(forestSortedIndices.size());
                chunk.indexCount[lod] = static_cast<UINT>(source.lodIndices[lod].size());
                forestSortedIndices.insert(forestSortedIndices.end(),
                    source.lodIndices[lod].begin(), source.lodIndices[lod].end());
            }
            m_forestChunks.push_back(chunk);
        }
    }
    forestIndices = std::move(forestSortedIndices);
    if (forestIndices.empty() || forestIndices.size() > UINT_MAX ||
        generatedWorldVertices.size() > UINT_MAX / sizeof(Vertex)) {
        LogError("Direct3D 11: spatial forest LOD generation produced an invalid mesh.");
        return false;
    }

    std::vector<Vertex> forestVertices;
    forestVertices.reserve(generatedWorldVertices.size());
    for (const world::WorldVertex& source : generatedWorldVertices) {
        forestVertices.push_back({{source.position[0],source.position[1],source.position[2]},
            {source.normal[0],source.normal[1],source.normal[2]},
            {source.color[0],source.color[1],source.color[2],source.color[3]},
            {source.uv[0],source.uv[1]}});
    }
    D3D11_BUFFER_DESC forestVertexDesc{};
    forestVertexDesc.ByteWidth = static_cast<UINT>(forestVertices.size() * sizeof(Vertex));
    forestVertexDesc.Usage = D3D11_USAGE_IMMUTABLE;
    forestVertexDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA forestVertexData{};
    forestVertexData.pSysMem = forestVertices.data();
    D3D11_BUFFER_DESC forestIndexDesc{};
    forestIndexDesc.ByteWidth = static_cast<UINT>(forestIndices.size() * sizeof(unsigned int));
    forestIndexDesc.Usage = D3D11_USAGE_IMMUTABLE;
    forestIndexDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA forestIndexData{};
    forestIndexData.pSysMem = forestIndices.data();
    if (forestVertices.empty() || FAILED(m_device->CreateBuffer(&forestVertexDesc, &forestVertexData, m_forestVertexBuffer.GetAddressOf())) ||
        FAILED(m_device->CreateBuffer(&forestIndexDesc, &forestIndexData, m_forestIndexBuffer.GetAddressOf()))) {
        LogError("Could not create procedural forest buffers.");
        return false;
    }
    m_forestIndexCount = static_cast<UINT>(forestIndices.size());

    // Upload each material texture with a complete GPU-generated mip chain.
    // This prevents distant surfaces from shimmering and reduces texture aliasing.
    const auto uploadMipmappedTexture = [&](const assets::CpuTexture& image, DXGI_FORMAT format,
                                             Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& destination,
                                             const char* label) -> bool {
        if (image.width == 0 || image.height == 0 || image.rgba.size() !=
                static_cast<std::size_t>(image.width) * image.height * 4U) {
            LogError((std::string("Invalid decoded texture for ") + label + ".").c_str());
            return false;
        }
        UINT mipLevels = 1;
        for (UINT dimension = (image.width > image.height ? image.width : image.height);
             dimension > 1; dimension >>= 1U) {
            ++mipLevels;
        }

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = image.width;
        desc.Height = image.height;
        desc.MipLevels = mipLevels;
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (FAILED(m_device->CreateTexture2D(&desc, nullptr, texture.GetAddressOf()))) {
            LogError((std::string("Could not create mipmapped texture for ") + label + ".").c_str());
            return false;
        }
        m_context->UpdateSubresource(texture.Get(), 0, nullptr, image.rgba.data(), image.width * 4U, 0);
        if (FAILED(m_device->CreateShaderResourceView(texture.Get(), nullptr, destination.GetAddressOf()))) {
            LogError((std::string("Could not create shader view for ") + label + ".").c_str());
            return false;
        }
        m_context->GenerateMips(destination.Get());
        return true;
    };

    const auto uploadLinearMaterialMap = [&](const std::filesystem::path& path,
                                                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& destination,
                                                const char* label) -> bool {
        if (path.empty()) return true;
        assets::CpuTexture map;
        if (!assets::LoadWicTexture(path, map)) {
            LogError((std::string("Could not load material ") + label + " map: " + path.string()).c_str());
            return false;
        }
        // Numeric PBR maps stay linear; base color is decoded from sRGB.
        return uploadMipmappedTexture(map, DXGI_FORMAT_R8G8B8A8_UNORM, destination, label);
    };

    m_modelMaterials.clear();
    m_modelMaterials.reserve(model.materials.size());
    for (std::size_t materialIndex = 0; materialIndex < model.materials.size(); ++materialIndex) {
        const assets::CpuMaterial& source = model.materials[materialIndex];
        GpuModelMaterial material;
        material.baseColor[0] = source.baseColor.x;
        material.baseColor[1] = source.baseColor.y;
        material.baseColor[2] = source.baseColor.z;
        material.baseColor[3] = 1.0F;
        material.roughnessFactor = std::clamp(source.roughness, 0.04F, 1.0F);
        material.metallicFactor = std::clamp(source.metallic, 0.0F, 1.0F);

        if (!source.diffuseTexture.empty()) {
            assets::CpuTexture diffuse;
            if (!assets::LoadWicTexture(source.diffuseTexture, diffuse) ||
                !uploadMipmappedTexture(diffuse, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                    material.diffuse, "base-color")) {
                LogError((std::string("Could not load base-color texture: ") + source.diffuseTexture.string()).c_str());
                return false;
            }
        }
        if (!uploadLinearMaterialMap(source.normalTexture, material.normal, "normal") ||
            !uploadLinearMaterialMap(source.roughnessTexture, material.roughness, "roughness/metallic-roughness") ||
            !uploadLinearMaterialMap(source.metallicTexture, material.metallic, "metallic") ||
            !uploadLinearMaterialMap(source.ambientOcclusionTexture, material.ambientOcclusion, "ambient-occlusion")) {
            return false;
        }
        material.textureFlags[0] = material.normal ? 1U : 0U;
        material.textureFlags[1] = material.roughness ? (source.packedMetallicRoughness ? 2U : 1U) : 0U;
        material.textureFlags[2] = material.metallic ? (source.packedMetallicRoughness ? 2U : 1U) : 0U;
        material.textureFlags[3] = material.ambientOcclusion ? 1U : 0U;
        m_modelMaterials.push_back(std::move(material));
    }

    // Build small, seamless procedural albedo tiles at startup. These are actual GPU
    // textures with mipmaps, not just color multipliers: grass/moss, mineral stone/gravel,
    // and weathered timber are sampled in world space for the merged environment mesh.
    const auto makeProceduralAlbedo = [](const int kind) {
        constexpr UINT size = 256;
        assets::CpuTexture texture;
        texture.width = size;
        texture.height = size;
        texture.rgba.resize(static_cast<std::size_t>(size) * size * 4U);
        for (UINT y = 0; y < size; ++y) {
            for (UINT x = 0; x < size; ++x) {
                const float u = static_cast<float>(x) / static_cast<float>(size);
                const float v = static_cast<float>(y) / static_cast<float>(size);
                const float waveA = std::sin((u * 9.0F + std::sin(v * 17.0F) * 0.12F) * 6.2831853F);
                const float waveB = std::cos((v * 13.0F + std::sin(u * 11.0F) * 0.08F) * 6.2831853F);
                const float grain = 0.5F + 0.5F * std::sin((u * 3.0F + std::sin(v * 5.0F) * 0.04F) * 6.2831853F);
                // Integer-frequency waves are periodic at the tile boundary, so wrap sampling
                // remains seamless even when the GPU selects lower mip levels.
                const float noise = std::clamp(0.5F +
                    0.24F * std::sin((u * 37.0F + std::cos(v * 2.0F * 3.14159265F * 11.0F) * 0.035F) * 6.2831853F) +
                    0.20F * std::cos((v * 29.0F + std::sin(u * 2.0F * 3.14159265F * 13.0F) * 0.03F) * 6.2831853F) +
                    0.06F * std::sin((u * 71.0F + v * 53.0F) * 6.2831853F), 0.0F, 1.0F);
                float r = 0.0F, g = 0.0F, b = 0.0F;
                if (kind == 0) { // moss and short grass
                    const float value = 0.70F + 0.22F * noise + 0.08F * waveA + 0.04F * waveB;
                    r = value * 0.62F; g = value * (0.88F + 0.08F * waveB); b = value * 0.48F;
                } else if (kind == 1) { // weathered granite and gravel
                    const float value = 0.63F + 0.27F * noise + 0.08F * waveA;
                    const float crack = (noise > 0.93F && waveB < -0.45F) ? 0.62F : 1.0F;
                    r = value * crack; g = value * crack * 0.99F; b = value * crack * 0.94F;
                } else { // aged wood with long, imperfect grain
                    const float value = 0.58F + 0.20F * noise + 0.18F * grain + 0.06F * waveA;
                    const float knot = std::pow(std::max(0.0F, 1.0F - std::abs(waveA) * 5.0F), 4.0F);
                    r = value * (0.92F + knot * 0.16F);
                    g = value * (0.63F + knot * 0.08F);
                    b = value * (0.39F + knot * 0.04F);
                }
                const std::size_t offset = (static_cast<std::size_t>(y) * size + x) * 4U;
                texture.rgba[offset] = static_cast<std::uint8_t>(std::clamp(r, 0.0F, 1.0F) * 255.0F);
                texture.rgba[offset + 1] = static_cast<std::uint8_t>(std::clamp(g, 0.0F, 1.0F) * 255.0F);
                texture.rgba[offset + 2] = static_cast<std::uint8_t>(std::clamp(b, 0.0F, 1.0F) * 255.0F);
                texture.rgba[offset + 3] = 255;
            }
        }
        return texture;
    };
    const assets::CpuTexture grassTile = makeProceduralAlbedo(0);
    const assets::CpuTexture rockTile = makeProceduralAlbedo(1);
    const assets::CpuTexture woodTile = makeProceduralAlbedo(2);
    if (!uploadMipmappedTexture(grassTile, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, m_grassAlbedoTexture, "procedural grass") ||
        !uploadMipmappedTexture(rockTile, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, m_rockAlbedoTexture, "procedural rock") ||
        !uploadMipmappedTexture(woodTile, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, m_woodAlbedoTexture, "procedural wood")) {
        return false;
    }

    D3D11_SAMPLER_DESC samplerDescription{};
    samplerDescription.Filter = D3D11_FILTER_ANISOTROPIC;
    samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDescription.MaxAnisotropy = 16U;
    samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_device->CreateSamplerState(&samplerDescription, m_textureSampler.GetAddressOf()))) {
        LogError("Could not create the material texture sampler.");
        return false;
    }

    D3D11_BUFFER_DESC constantsDescription{};
    constantsDescription.ByteWidth = sizeof(SceneConstants);
    constantsDescription.Usage = D3D11_USAGE_DYNAMIC;
    constantsDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    constantsDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&constantsDescription, nullptr, m_sceneConstants.GetAddressOf())))
    {
        LogError("Could not create the scene constant buffer.");
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depthDescription{};
    depthDescription.DepthEnable = TRUE;
    depthDescription.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthDescription.DepthFunc = D3D11_COMPARISON_LESS;
    if (FAILED(m_device->CreateDepthStencilState(&depthDescription, m_depthState.GetAddressOf())))
    {
        LogError("Could not create the depth state.");
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC transparentDepthDescription{};
    transparentDepthDescription.DepthEnable = TRUE;
    transparentDepthDescription.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    transparentDepthDescription.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    if (FAILED(m_device->CreateDepthStencilState(&transparentDepthDescription,
            m_transparentDepthState.GetAddressOf()))) {
        LogError("Could not create the transparent material depth state.");
        return false;
    }
    D3D11_BLEND_DESC alphaBlendDescription{};
    alphaBlendDescription.RenderTarget[0].BlendEnable = TRUE;
    alphaBlendDescription.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    alphaBlendDescription.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    alphaBlendDescription.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    alphaBlendDescription.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    alphaBlendDescription.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    alphaBlendDescription.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    alphaBlendDescription.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_device->CreateBlendState(&alphaBlendDescription, m_alphaBlendState.GetAddressOf()))) {
        LogError("Could not create the transparent material blend state.");
        return false;
    }

    D3D11_RASTERIZER_DESC rasterDescription{};
    rasterDescription.FillMode = D3D11_FILL_SOLID;
    rasterDescription.CullMode = D3D11_CULL_NONE;
    rasterDescription.DepthClipEnable = TRUE;
    if (FAILED(m_device->CreateRasterizerState(&rasterDescription, m_rasterizerState.GetAddressOf())))
    {
        LogError("Could not create the rasterizer state.");
        return false;
    }
    rasterDescription.CullMode = D3D11_CULL_BACK;
    rasterDescription.FrontCounterClockwise =
        renderer::kFrontFaceIsCounterClockwiseOnScreen ? TRUE : FALSE;
    if (FAILED(m_device->CreateRasterizerState(&rasterDescription, m_singleSidedRasterizerState.GetAddressOf())))
    {
        LogError("Could not create the single-sided rasterizer state.");
        return false;
    }

    return true;
}

bool D3D11Renderer::Resize(const int width, const int height)
{
    if (width <= 0 || height <= 0 ||
        (m_width == static_cast<UINT>(width) && m_height == static_cast<UINT>(height)))
    {
        return true;
    }

    m_context->OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11ShaderResourceView* nullViews[3]{};
    m_context->PSSetShaderResources(0, static_cast<UINT>(std::size(nullViews)), nullViews);
    m_renderTarget.Reset();
    m_hdrRenderTarget.Reset();
    m_hdrShaderResource.Reset();
    m_hdrTexture.Reset();
    m_depthStencil.Reset();
    m_depthTexture.Reset();
    m_depthShaderResource.Reset();
    for (auto& texture : m_historyTextures) texture.Reset();
    for (auto& target : m_historyRenderTargets) target.Reset();
    for (auto& view : m_historyShaderResources) view.Reset();
    m_historyValid = false;

    const HRESULT resizeResult = m_swapChain->ResizeBuffers(0, static_cast<UINT>(width),
        static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(resizeResult))
    {
        const HRESULT reason = m_device->GetDeviceRemovedReason();
        if (resizeResult == DXGI_ERROR_DEVICE_REMOVED || resizeResult == DXGI_ERROR_DEVICE_RESET ||
            FAILED(reason)) {
            m_deviceLost = true;
            char message[192]{};
            std::snprintf(message, sizeof(message),
                "Direct3D 11: swap-chain resize lost the device (0x%08lX).",
                static_cast<unsigned long>(reason));
            LogError(message);
        } else {
            LogError("Swap-chain resize failed.");
        }
        return false;
    }

    m_width = static_cast<UINT>(width);
    m_height = static_cast<UINT>(height);
    return CreateRenderTarget() && CreateDepthTarget() && CreateTemporalTargets();
}

bool D3D11Renderer::ReadbackPresentedFrame(std::vector<std::uint8_t>& bgra,
    UINT& width, UINT& height, std::string& error)
{
    bgra.clear();
    width = 0U;
    height = 0U;
    if (!m_context || !m_presentedCopy) {
        error = "D3D11 framebuffer readback requires EnableFrameReadback before a presented frame.";
        return false;
    }
    D3D11_TEXTURE2D_DESC description{};
    m_presentedCopy->GetDesc(&description);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_context->Map(m_presentedCopy.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        error = "D3D11 framebuffer readback staging texture could not be mapped.";
        return false;
    }
    const std::size_t stride = static_cast<std::size_t>(description.Width) * 4U;
    bgra.resize(stride * description.Height);
    for (UINT row = 0U; row < description.Height; ++row) {
        const auto* source = static_cast<const std::uint8_t*>(mapped.pData) +
            static_cast<std::size_t>(row) * mapped.RowPitch;
        std::uint8_t* target = bgra.data() + static_cast<std::size_t>(row) * stride;
        // The swap chain is R8G8B8A8; this API returns BGRA like the D3D12 backend.
        for (std::size_t offset = 0; offset < stride; offset += 4U) {
            target[offset] = source[offset + 2U];
            target[offset + 1U] = source[offset + 1U];
            target[offset + 2U] = source[offset];
            target[offset + 3U] = source[offset + 3U];
        }
    }
    m_context->Unmap(m_presentedCopy.Get(), 0);
    width = description.Width;
    height = description.Height;
    error.clear();
    return true;
}

bool D3D11Renderer::Render(const renderer::SceneFrame& submittedScene)
{
    std::string validationError;
    if (!renderer::ValidateFrameView(submittedScene.view, validationError))
    {
        m_lastFrameSucceeded = false;
        return false;
    }
    const float forwardX = submittedScene.view.view.At(2, 0);
    const float forwardY = std::clamp(submittedScene.view.view.At(2, 1), -1.0F, 1.0F);
    const float forwardZ = submittedScene.view.view.At(2, 2);
    const float yaw = std::atan2(forwardX, forwardZ);
    const float pitch = std::asin(forwardY);
    Render(submittedScene.view.elapsedSeconds, submittedScene.view.cameraPosition.x,
        submittedScene.view.cameraPosition.y, submittedScene.view.cameraPosition.z, yaw, pitch,
        &submittedScene);
    return m_lastFrameSucceeded;
}

void D3D11Renderer::ConsumeGpuProfile(const UINT frameIndex) noexcept
{
    GpuProfileFrame& frame = m_gpuProfileFrames[frameIndex];
    if (!frame.pending || frame.disjoint.Get() == nullptr ||
        frame.start.Get() == nullptr || frame.end.Get() == nullptr || m_context.Get() == nullptr)
        return;

    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
    if (m_context->GetData(frame.disjoint.Get(), &disjoint, sizeof(disjoint),
            D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
        return;

    UINT64 startTimestamp = 0;
    UINT64 endTimestamp = 0;
    if (m_context->GetData(frame.start.Get(), &startTimestamp, sizeof(startTimestamp),
            D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        m_context->GetData(frame.end.Get(), &endTimestamp, sizeof(endTimestamp),
            D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
        return;

    frame.pending = false;
    if (disjoint.Disjoint || disjoint.Frequency == 0 || endTimestamp < startTimestamp)
        return;

    m_gpuProfileAccumulatedMs += static_cast<double>(endTimestamp - startTimestamp) *
        1000.0 / static_cast<double>(disjoint.Frequency);
    ++m_gpuProfileSampleCount;
    if (m_gpuProfileSampleCount >= 120U)
    {
        char message[160]{};
        std::snprintf(message, sizeof(message),
            "D3D11 GPU ms (avg %u frames): total %.2f",
            m_gpuProfileSampleCount,
            m_gpuProfileAccumulatedMs / static_cast<double>(m_gpuProfileSampleCount));
        LogInfo(message);
        m_gpuProfileAccumulatedMs = 0.0;
        m_gpuProfileSampleCount = 0;
    }
}

void D3D11Renderer::Render(const float elapsedSeconds, const float cameraX, const float cameraY,
    const float cameraZ, const float cameraYaw, const float cameraPitch,
    const renderer::SceneFrame* submittedScene)
{
    m_lastFrameSucceeded = false;
    if (m_deviceLost || m_context.Get() == nullptr)
        return;
    const UINT profileIndex = static_cast<UINT>(m_gpuProfileFrameNumber++ % kGpuProfileFrameCount);
    ConsumeGpuProfile(profileIndex);
    GpuProfileFrame& profileFrame = m_gpuProfileFrames[profileIndex];
    const bool profileThisFrame = !profileFrame.pending &&
        profileFrame.disjoint.Get() != nullptr && profileFrame.start.Get() != nullptr &&
        profileFrame.end.Get() != nullptr;
    if (profileThisFrame)
    {
        m_context->Begin(profileFrame.disjoint.Get());
        m_context->End(profileFrame.start.Get());
        profileFrame.pending = true;
    }
    [[maybe_unused]] const D3D11GpuProfileScope profileScope{
        profileThisFrame ? m_context.Get() : nullptr,
        profileThisFrame ? profileFrame.end.Get() : nullptr,
        profileThisFrame ? profileFrame.disjoint.Get() : nullptr};
    const float adaptiveDetailScale = m_worldBudget.Update();
    constexpr float clearColor[] = {0.018F, 0.025F, 0.055F, 1.0F};
    ID3D11RenderTargetView* target = m_hdrRenderTarget.Get();
    m_context->OMSetRenderTargets(1, &target, m_depthStencil.Get());
    m_context->ClearRenderTargetView(m_hdrRenderTarget.Get(), clearColor);
    m_context->ClearDepthStencilView(m_depthStencil.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0F, 0);

    D3D11_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(m_width);
    viewport.Height = static_cast<float>(m_height);
    viewport.MinDepth = 0.0F;
    viewport.MaxDepth = 1.0F;
    m_context->RSSetViewports(1, &viewport);
    m_context->RSSetState(m_rasterizerState.Get());

    // Full-screen atmospheric sky pass uses the same world-authored sun and sky palette
    // as the surface shader, keeping the winter horizon and solar disc coherent.
    SkyConstants skyConstants{};
    skyConstants.horizonColor[0] = 0.36F;
    skyConstants.horizonColor[1] = 0.40F;
    skyConstants.horizonColor[2] = 0.46F;
    skyConstants.zenithColor[0] = 0.055F;
    skyConstants.zenithColor[1] = 0.12F;
    skyConstants.zenithColor[2] = 0.22F;
    skyConstants.sunColor[0] = 1.0F;
    skyConstants.sunColor[1] = 0.45F;
    skyConstants.sunColor[2] = 0.18F;
    skyConstants.sunParameters[0] = 0.72F;
    skyConstants.sunParameters[1] = 0.66F;
    skyConstants.sunParameters[2] = 1.0F;
    const renderer::EnvironmentSettings skyEnvironment = submittedScene != nullptr
        ? submittedScene->view.environment : renderer::EnvironmentSettings{};
    if (submittedScene != nullptr && skyEnvironment.enabled) {
        const Vec3 sunDirection = skyEnvironment.sunDirection.Normalized()
            .value_or(Vec3{0.0F, 0.3F, -0.95F});
        const float skyCosPitch = std::cos(cameraPitch);
        const Vec3 skyForward{std::sin(cameraYaw) * skyCosPitch, std::sin(cameraPitch),
            std::cos(cameraYaw) * skyCosPitch};
        const Vec3 skyRight{std::cos(cameraYaw), 0.0F, -std::sin(cameraYaw)};
        const Vec3 skyUp = skyForward.Cross(skyRight).Normalized().value_or(Vec3{0.0F, 1.0F, 0.0F});
        const float sunForward = sunDirection.Dot(skyForward);
        const float denominator = std::max(sunForward, 0.05F);
        const float tanHalfFov = submittedScene->view.projection.At(1, 1) > 0.0F
            ? 1.0F / submittedScene->view.projection.At(1, 1)
            : std::tan(math::DegreesToRadians(30.0F));
        const float skyAspect = static_cast<float>(m_width) / static_cast<float>(m_height);
        const float sunNdcX = sunDirection.Dot(skyRight) / (denominator * tanHalfFov * skyAspect);
        const float sunNdcY = sunDirection.Dot(skyUp) / (denominator * tanHalfFov);
        skyConstants.horizonColor[0] = skyEnvironment.fogColor.x;
        skyConstants.horizonColor[1] = skyEnvironment.fogColor.y;
        skyConstants.horizonColor[2] = skyEnvironment.fogColor.z;
        skyConstants.zenithColor[0] = skyEnvironment.ambientColor.x;
        skyConstants.zenithColor[1] = skyEnvironment.ambientColor.y;
        skyConstants.zenithColor[2] = skyEnvironment.ambientColor.z;
        skyConstants.sunColor[0] = skyEnvironment.sunColor.x;
        skyConstants.sunColor[1] = skyEnvironment.sunColor.y;
        skyConstants.sunColor[2] = skyEnvironment.sunColor.z;
        skyConstants.sunParameters[0] = sunForward > 0.0F ? 0.5F + 0.5F * sunNdcX : 2.0F;
        skyConstants.sunParameters[1] = 0.5F - 0.5F * sunNdcY;
        skyConstants.sunParameters[2] = std::clamp((sunDirection.y + 0.04F) / 0.42F, 0.0F, 1.0F);
        skyConstants.sunParameters[3] = 1.0F;
        const auto store = [](float (&target)[4], const Vec3 value) {
            target[0] = value.x; target[1] = value.y; target[2] = value.z; target[3] = 0.0F;
        };
        store(skyConstants.rayForward, skyForward);
        store(skyConstants.rayRight, skyRight * (tanHalfFov * skyAspect));
        store(skyConstants.rayUp, skyUp * tanHalfFov);
        store(skyConstants.sunWorld, sunDirection);
    }
    D3D11_MAPPED_SUBRESOURCE skyMapped{};
    if (FAILED(m_context->Map(m_skyConstantsBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &skyMapped))) {
        LogError("Could not map world sky constants.");
        m_lastFrameSucceeded = false;
        return;
    }
    std::memcpy(skyMapped.pData, &skyConstants, sizeof(skyConstants));
    m_context->Unmap(m_skyConstantsBuffer.Get(), 0);
    ID3D11Buffer* skyConstantBuffer = m_skyConstantsBuffer.Get();
    m_context->PSSetConstantBuffers(0, 1, &skyConstantBuffer);
    m_context->OMSetDepthStencilState(m_skyDepthState.Get(), 0);
    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(m_skyVertexShader.Get(), nullptr, 0);
    m_context->PSSetShader(m_skyPixelShader.Get(), nullptr, 0);
    m_context->Draw(3, 0);
    m_context->OMSetDepthStencilState(m_depthState.Get(), 0);

    const Vec3 cameraPosition{cameraX, cameraY, cameraZ};
    const float cosPitch = std::cos(cameraPitch);
    const Vec3 cameraForward{std::sin(cameraYaw) * cosPitch, std::sin(cameraPitch), std::cos(cameraYaw) * cosPitch};
    const Mat4 view = submittedScene != nullptr ? submittedScene->view.view :
        Mat4::LookAtLH(cameraPosition, cameraPosition + cameraForward, {0.0F, 1.0F, 0.0F})
            .value_or(Mat4::Identity());
    const float aspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    Mat4 projection = submittedScene != nullptr ? submittedScene->view.projection :
        Mat4::Perspective(math::DegreesToRadians(55.0F), aspect, 0.1F, 150.0F);
    // Eight-sample Halton jitter provides sub-pixel coverage for temporal AA.
    const auto halton = [](std::uint64_t index, std::uint32_t base) {
        float value = 0.0F;
        float fraction = 1.0F;
        while (index > 0) {
            fraction /= static_cast<float>(base);
            value += fraction * static_cast<float>(index % base);
            index /= base;
        }
        return value;
    };
    const std::uint64_t jitterIndex = (m_frameIndex % 8U) + 1U;
    const float jitterX = halton(jitterIndex, 2U) - 0.5F;
    const float jitterY = halton(jitterIndex, 3U) - 0.5F;
    projection.At(0, 2) += 2.0F * jitterX / static_cast<float>(m_width);
    projection.At(1, 2) -= 2.0F * jitterY / static_cast<float>(m_height);
    const Mat4 currentViewProjection = projection * view;

    // Three stable shadow cascades. Each is a sphere enclosing a slice of the view
    // frustum, so its extent does not change as the camera turns, and its center is
    // snapped to whole shadow texels so edges do not shimmer while moving. The pixel
    // shader picks the finest cascade that contains the receiver.
    constexpr float cascadeSliceFar[3] = {16.0F, 48.0F, 150.0F};
    constexpr float shadowResolution = 2048.0F;
    constexpr float lightDistance = 400.0F;
    constexpr float lightDepthRange = 800.0F;
    const float tanHalfVertical =
        submittedScene != nullptr && submittedScene->view.projection.At(1, 1) > 0.0F
            ? 1.0F / submittedScene->view.projection.At(1, 1)
            : std::tan(math::DegreesToRadians(30.0F));
    const float viewAspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    const float cornerSlopeSquared =
        tanHalfVertical * tanHalfVertical * (1.0F + viewAspect * viewAspect);
    const auto environmentSun = submittedScene != nullptr && submittedScene->view.environment.enabled
        ? submittedScene->view.environment.sunDirection.Normalized()
        : std::optional<Vec3>{};
    const Vec3 toSun = environmentSun ? *environmentSun
        : Vec3{30.0F, 65.0F, -40.0F}.Normalized().value_or(Vec3{0.0F, 1.0F, 0.0F});
    const Mat4 lightOrientation = Mat4::LookAtLH(toSun, {0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F})
        .value_or(Mat4::Identity());
    Mat4 lightViewProjections[3]{};
    float sliceNear = 0.0F;
    for (int cascade = 0; cascade < 3; ++cascade) {
        const float sliceFar = cascadeSliceFar[cascade];
        const float centerDistance = std::min(sliceFar,
            0.5F * (sliceNear + sliceFar) * (1.0F + cornerSlopeSquared));
        const float farOffset = sliceFar - centerDistance;
        const float radius = std::ceil(std::sqrt(
            farOffset * farOffset + sliceFar * sliceFar * cornerSlopeSquared));
        const Vec3 center = cameraPosition + cameraForward * centerDistance;
        const Mat4 lightView =
            Mat4::LookAtLH(center + toSun * lightDistance, center, {0.0F, 1.0F, 0.0F})
                .value_or(Mat4::Identity());
        const float texel = 2.0F * radius / shadowResolution;
        const auto centerInLight = lightOrientation.Transform({center.x, center.y, center.z, 1.0F});
        Mat4 lightProjection{};
        lightProjection.At(0, 0) = 1.0F / radius;
        lightProjection.At(1, 1) = 1.0F / radius;
        lightProjection.At(0, 3) =
            (centerInLight.x - std::floor(centerInLight.x / texel) * texel) / radius;
        lightProjection.At(1, 3) =
            (centerInLight.y - std::floor(centerInLight.y / texel) * texel) / radius;
        lightProjection.At(2, 2) = 1.0F / lightDepthRange;
        lightProjection.At(2, 3) = -0.1F / lightDepthRange;
        lightProjection.At(3, 3) = 1.0F;
        lightViewProjections[cascade] = lightProjection * lightView;
        sliceNear = sliceFar;
    }

    const bool hasSubmittedScene = submittedScene != nullptr;
    const renderer::SubmittedSceneGeometry& submittedGeometry = m_submittedGeometryCache.geometry;
    const renderer::HdrEnvironmentImage* submittedEnvironmentMap =
        hasSubmittedScene ? submittedScene->view.environmentMap.get() : nullptr;
    if (hasSubmittedScene && submittedScene->view.environment.enabled &&
        (!m_environmentLightingCacheValid ||
         !SameD3D11EnvironmentSettings(submittedScene->view.environment, m_cachedEnvironmentSettings) ||
         submittedEnvironmentMap != m_cachedEnvironmentMap)) {
        m_cachedEnvironmentLighting = submittedEnvironmentMap != nullptr
            ? renderer::BuildEnvironmentLighting(*submittedEnvironmentMap)
            : renderer::BuildEnvironmentLighting(submittedScene->view.environment);
        m_cachedEnvironmentSettings = submittedScene->view.environment;
        m_cachedEnvironmentMap = submittedEnvironmentMap;
        m_environmentLightingCacheValid = true;
    }
    const renderer::EnvironmentLighting& environmentLighting =
        hasSubmittedScene && submittedScene->view.environment.enabled
            ? m_cachedEnvironmentLighting : m_emptyEnvironmentLighting;
    if (hasSubmittedScene) {
        std::string geometryError;
        if (!renderer::BuildSubmittedSceneGeometry(*submittedScene, m_submittedGeometryCache, geometryError)) {
            LogError(geometryError.c_str());
            return;
        }
        if (m_submittedGeometryUploadedRevision != m_submittedGeometryCache.revision) {
        const auto loadSubmittedTexture = [this](const std::filesystem::path& path, const bool srgb,
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& destination) {
            if (path.empty())
                return true;
            assets::CpuTexture source;
            if (!assets::LoadWicTexture(path, source) || source.width == 0U || source.height == 0U ||
                source.rgba.size() < static_cast<std::size_t>(source.width) * source.height * 4U) {
                LogError((std::string("Direct3D 11: submitted material texture could not be decoded: ") +
                    path.string()).c_str());
                return false;
            }
            D3D11_TEXTURE2D_DESC description{};
            description.Width = source.width;
            description.Height = source.height;
            description.MipLevels = 0U;
            description.ArraySize = 1U;
            description.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
            description.SampleDesc.Count = 1U;
            description.Usage = D3D11_USAGE_DEFAULT;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            description.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            if (FAILED(m_device->CreateTexture2D(&description, nullptr, texture.GetAddressOf()))) {
                LogError("Direct3D 11: submitted material texture allocation failed.");
                return false;
            }
            m_context->UpdateSubresource(texture.Get(), 0U, nullptr, source.rgba.data(),
                source.width * 4U, 0U);
            D3D11_SHADER_RESOURCE_VIEW_DESC viewDescription{};
            viewDescription.Format = description.Format;
            viewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            viewDescription.Texture2D.MostDetailedMip = 0U;
            viewDescription.Texture2D.MipLevels = static_cast<UINT>(-1);
            if (FAILED(m_device->CreateShaderResourceView(texture.Get(), &viewDescription,
                destination.GetAddressOf()))) {
                LogError("Direct3D 11: submitted material shader-resource view creation failed.");
                return false;
            }
            m_context->GenerateMips(destination.Get());
            return true;
        };
        m_submittedMaterials.clear();
        m_submittedMaterials.reserve(submittedGeometry.draws.size());
        for (const renderer::SubmittedDrawRange& draw : submittedGeometry.draws) {
            GpuModelMaterial material;
            material.baseColor[0] = draw.material.baseColor.x;
            material.baseColor[1] = draw.material.baseColor.y;
            material.baseColor[2] = draw.material.baseColor.z;
            material.baseColor[3] = 1.0F;
            material.roughnessFactor = std::clamp(draw.material.roughness, 0.04F, 1.0F);
            material.metallicFactor = std::clamp(draw.material.metallic, 0.0F, 1.0F);
            if (!loadSubmittedTexture(draw.material.baseColorTexture, true, material.diffuse) ||
                !loadSubmittedTexture(draw.material.normalTexture, false, material.normal) ||
                !loadSubmittedTexture(draw.material.roughnessTexture, false, material.roughness) ||
                !loadSubmittedTexture(draw.material.metallicTexture, false, material.metallic) ||
                !loadSubmittedTexture(draw.material.ambientOcclusionTexture, false, material.ambientOcclusion) ||
                !loadSubmittedTexture(draw.material.emissiveTexture, true, material.emissive))
                return;
            if (draw.material.packedMetallicRoughness && material.roughness) {
                material.metallic = material.roughness;
            }
            material.textureFlags[0] = material.normal ? 1U : 0U;
            material.textureFlags[1] = material.roughness
                ? (draw.material.packedMetallicRoughness ? 2U : 1U) : 0U;
            material.textureFlags[2] = material.metallic
                ? (draw.material.packedMetallicRoughness ? 2U : 1U) : 0U;
            material.textureFlags[3] = material.ambientOcclusion ? 1U : 0U;
            material.advancedTextureFlags[0] = material.emissive ? 1U : 0U;
            m_submittedMaterials.push_back(std::move(material));
        }
        if (!submittedGeometry.vertices.empty()) {
            const std::size_t vertexBytes = submittedGeometry.vertices.size() *
                sizeof(renderer::SubmittedSceneVertex);
            const std::size_t indexBytes = submittedGeometry.indices.size() * sizeof(std::uint32_t);
            if (vertexBytes > std::numeric_limits<UINT>::max() ||
                indexBytes > std::numeric_limits<UINT>::max()) {
                LogError("Direct3D 11: submitted scene exceeds buffer size limits.");
                return;
            }

            const auto growCapacity = [](const UINT current, const UINT required) {
                UINT capacity = current == 0U ? 4096U : current;
                while (capacity < required) {
                    if (capacity > std::numeric_limits<UINT>::max() / 2U)
                        return required;
                    capacity *= 2U;
                }
                return capacity;
            };
            const UINT requiredVertexBytes = static_cast<UINT>(vertexBytes);
            if (m_submittedVertexBuffer.Get() == nullptr ||
                m_submittedVertexBufferCapacity < requiredVertexBytes) {
                m_submittedVertexBuffer.Reset();
                D3D11_BUFFER_DESC description{};
                description.ByteWidth = growCapacity(m_submittedVertexBufferCapacity, requiredVertexBytes);
                description.Usage = D3D11_USAGE_DYNAMIC;
                description.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                if (FAILED(m_device->CreateBuffer(&description, nullptr,
                    m_submittedVertexBuffer.GetAddressOf()))) {
                    m_submittedVertexBufferCapacity = 0U;
                    LogError("Direct3D 11: submitted scene vertex buffer creation failed.");
                    return;
                }
                m_submittedVertexBufferCapacity = description.ByteWidth;
            }

            D3D11_MAPPED_SUBRESOURCE vertexMapped{};
            if (FAILED(m_context->Map(m_submittedVertexBuffer.Get(), 0,
                D3D11_MAP_WRITE_DISCARD, 0, &vertexMapped))) {
                LogError("Direct3D 11: submitted scene vertex buffer mapping failed.");
                return;
            }
            std::memcpy(vertexMapped.pData, submittedGeometry.vertices.data(), vertexBytes);
            m_context->Unmap(m_submittedVertexBuffer.Get(), 0);

            const UINT requiredIndexBytes = static_cast<UINT>(indexBytes);
            if (m_submittedIndexBuffer.Get() == nullptr ||
                m_submittedIndexBufferCapacity < requiredIndexBytes) {
                m_submittedIndexBuffer.Reset();
                D3D11_BUFFER_DESC description{};
                description.ByteWidth = growCapacity(m_submittedIndexBufferCapacity, requiredIndexBytes);
                description.Usage = D3D11_USAGE_DYNAMIC;
                description.BindFlags = D3D11_BIND_INDEX_BUFFER;
                description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                if (FAILED(m_device->CreateBuffer(&description, nullptr,
                    m_submittedIndexBuffer.GetAddressOf()))) {
                    m_submittedIndexBufferCapacity = 0U;
                    LogError("Direct3D 11: submitted scene index buffer creation failed.");
                    return;
                }
                m_submittedIndexBufferCapacity = description.ByteWidth;
            }

            D3D11_MAPPED_SUBRESOURCE indexMapped{};
            if (FAILED(m_context->Map(m_submittedIndexBuffer.Get(), 0,
                D3D11_MAP_WRITE_DISCARD, 0, &indexMapped))) {
                LogError("Direct3D 11: submitted scene index buffer mapping failed.");
                return;
            }
            std::memcpy(indexMapped.pData, submittedGeometry.indices.data(), indexBytes);
            m_context->Unmap(m_submittedIndexBuffer.Get(), 0);
        }
        m_submittedGeometryUploadedRevision = m_submittedGeometryCache.revision;
        }
    }

    ID3D11ShaderResourceView* noShadowTexture = nullptr;
    m_context->PSSetShaderResources(1, 1, &noShadowTexture);
    D3D11_VIEWPORT shadowViewport{};
    shadowViewport.Width = 2048.0F;
    shadowViewport.Height = 2048.0F;
    shadowViewport.MinDepth = 0.0F;
    shadowViewport.MaxDepth = 1.0F;
    m_context->RSSetViewports(1, &shadowViewport);
    m_context->RSSetState(m_shadowRasterizerState.Get());
    m_context->IASetInputLayout(m_shadowInputLayout.Get());
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(m_shadowVertexShader.Get(), nullptr, 0);
    m_context->PSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* shadowConstantsBuffer = m_sceneConstants.Get();
    m_context->VSSetConstantBuffers(0, 1, &shadowConstantsBuffer);

    const auto drawShadowMesh = [&](ID3D11Buffer* vertices, ID3D11Buffer* indices, DXGI_FORMAT indexFormat,
                                    UINT indexCount, const Mat4& worldTransform, const Mat4& lightViewProjection) {
        SceneConstants constants{};
        constants.world = worldTransform;
        constants.lightViewProjection[0] = lightViewProjection;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_sceneConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
        *static_cast<SceneConstants*>(mapped.pData) = constants;
        m_context->Unmap(m_sceneConstants.Get(), 0);
        constexpr UINT vertexStride = sizeof(Vertex);
        constexpr UINT vertexOffset = 0;
        m_context->IASetVertexBuffers(0, 1, &vertices, &vertexStride, &vertexOffset);
        m_context->IASetIndexBuffer(indices, indexFormat, 0);
        m_context->DrawIndexed(indexCount, 0, 0);
    };

    const auto shadowPropA = Quaternion::FromAxisAngle({0.0F, 1.0F, 0.0F}, 0.55F + elapsedSeconds * 0.35F);
    const auto shadowPropB = Quaternion::FromAxisAngle({0.0F, 1.0F, 0.0F}, -0.8F);
    const auto shadowPropC = Quaternion::FromAxisAngle({0.3F, 1.0F, 0.0F}, 0.35F);
    const Mat4 shadowHouseWorld = Mat4::Translation({0.0F, -1.0F, 0.0F}) * Mat4::Scale({0.8F, 0.8F, 0.8F});
    for (UINT cascade = 0; cascade < 3; ++cascade) {
        m_context->OMSetRenderTargets(0, nullptr, m_shadowDepthStencil[cascade].Get());
        m_context->ClearDepthStencilView(m_shadowDepthStencil[cascade].Get(), D3D11_CLEAR_DEPTH, 1.0F, 0);
        if (!hasSubmittedScene) {
        drawShadowMesh(m_terrainVertexBuffer.Get(), m_terrainIndexBuffer.Get(), DXGI_FORMAT_R32_UINT,
            m_terrainIndexCount, Mat4::Identity(), lightViewProjections[cascade]);
        // Update shadow constants once per cascade, then draw only nearby chunks using
        // a lower-detail foliage index list for the wider cascades.
        SceneConstants forestShadowConstants{};
        forestShadowConstants.world = Mat4::Identity();
        forestShadowConstants.lightViewProjection[0] = lightViewProjections[cascade];
        D3D11_MAPPED_SUBRESOURCE forestShadowMapped{};
        if (SUCCEEDED(m_context->Map(m_sceneConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0,
                                     &forestShadowMapped))) {
            *static_cast<SceneConstants*>(forestShadowMapped.pData) = forestShadowConstants;
            m_context->Unmap(m_sceneConstants.Get(), 0);
            constexpr UINT forestStride = sizeof(Vertex);
            constexpr UINT forestOffset = 0;
            ID3D11Buffer* forestVertex = m_forestVertexBuffer.Get();
            m_context->IASetVertexBuffers(0, 1, &forestVertex, &forestStride, &forestOffset);
            m_context->IASetIndexBuffer(m_forestIndexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
            const float shadowRange = cascade == 0 ? 38.0F : (cascade == 1 ? 86.0F : 155.0F);
            const UINT shadowLod = cascade == 0 ? 0U : (cascade == 1 ? 1U : 2U);
            for (const ForestDrawChunk& chunk : m_forestChunks) {
                const Vec3 toChunk{chunk.centerX - cameraX, chunk.centerY - cameraY,
                                   chunk.centerZ - cameraZ};
                if (toChunk.Length() > shadowRange + chunk.radius * 1.5F ||
                    chunk.indexCount[shadowLod] == 0U) continue;
                m_context->DrawIndexed(chunk.indexCount[shadowLod],
                                       chunk.startIndex[shadowLod], 0);
            }
        }
        drawShadowMesh(m_modelVertexBuffer.Get(), m_modelIndexBuffer.Get(), DXGI_FORMAT_R32_UINT,
            m_modelIndexCount, shadowHouseWorld, lightViewProjections[cascade]);
        drawShadowMesh(m_vertexBuffer.Get(), m_indexBuffer.Get(), DXGI_FORMAT_R16_UINT,
            static_cast<UINT>(std::size(kCubeIndices)),
            Mat4::Translation({-3.0F, -0.4F, 1.5F}) * Mat4::Rotation(shadowPropA.value_or(Quaternion::Identity())) * Mat4::Scale({0.6F, 0.6F, 0.6F}),
            lightViewProjections[cascade]);
        drawShadowMesh(m_vertexBuffer.Get(), m_indexBuffer.Get(), DXGI_FORMAT_R16_UINT,
            static_cast<UINT>(std::size(kCubeIndices)),
            Mat4::Translation({2.4F, -0.4F, 2.6F}) * Mat4::Rotation(shadowPropB.value_or(Quaternion::Identity())) * Mat4::Scale({0.6F, 0.6F, 0.6F}),
            lightViewProjections[cascade]);
        drawShadowMesh(m_vertexBuffer.Get(), m_indexBuffer.Get(), DXGI_FORMAT_R16_UINT,
            static_cast<UINT>(std::size(kCubeIndices)),
            Mat4::Translation({3.4F, -0.4F, -2.4F}) * Mat4::Rotation(shadowPropC.value_or(Quaternion::Identity())) * Mat4::Scale({0.6F, 0.6F, 0.6F}),
            lightViewProjections[cascade]);
        drawShadowMesh(m_vertexBuffer.Get(), m_indexBuffer.Get(), DXGI_FORMAT_R16_UINT,
            static_cast<UINT>(std::size(kCubeIndices)),
            Mat4::Translation({-2.8F, -0.4F, -3.0F}) * Mat4::Scale({0.6F, 0.6F, 0.6F}),
            lightViewProjections[cascade]);
        }
        if (hasSubmittedScene && m_submittedVertexBuffer.Get() != nullptr &&
            m_submittedIndexBuffer.Get() != nullptr) {
            constexpr UINT submittedStride = sizeof(renderer::SubmittedSceneVertex);
            constexpr UINT submittedOffset = 0;
            ID3D11Buffer* submittedVertices = m_submittedVertexBuffer.Get();
            m_context->IASetVertexBuffers(0, 1, &submittedVertices, &submittedStride, &submittedOffset);
            m_context->IASetIndexBuffer(m_submittedIndexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
            // Submitted geometry must populate every cascade selected by the
            // lighting shader; otherwise mid/far objects sample cleared depth slices.
            for (const renderer::SubmittedDrawRange& draw : submittedGeometry.draws) {
                if (draw.material.alphaMode == renderer::MaterialAlphaMode::Blend ||
                    !renderer::IsSubmittedDrawVisible(draw, lightViewProjections[cascade])) continue;
                SceneConstants constants{};
                constants.world = draw.world;
                constants.lightViewProjection[0] = lightViewProjections[cascade];
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (FAILED(m_context->Map(m_sceneConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                    LogError("Direct3D 11: submitted shadow constants mapping failed.");
                    continue;
                }
                *static_cast<SceneConstants*>(mapped.pData) = constants;
                m_context->Unmap(m_sceneConstants.Get(), 0);
                m_context->RSSetState(draw.material.doubleSided
                    ? m_rasterizerState.Get() : m_singleSidedRasterizerState.Get());
                m_context->DrawIndexed(draw.indexCount, draw.firstIndex, static_cast<INT>(draw.firstVertex));
            }
        }
    }

    // Restore the main color/depth targets and camera viewport.
    // Continue drawing the 3D scene into the HDR target; the swap-chain target is only for final compositing.
    ID3D11RenderTargetView* mainTarget = m_hdrRenderTarget.Get();
    m_context->OMSetRenderTargets(1, &mainTarget, m_depthStencil.Get());
    D3D11_VIEWPORT mainViewport{};
    mainViewport.Width = static_cast<float>(m_width);
    mainViewport.Height = static_cast<float>(m_height);
    mainViewport.MinDepth = 0.0F;
    mainViewport.MaxDepth = 1.0F;
    m_context->RSSetViewports(1, &mainViewport);
    m_context->RSSetState(m_rasterizerState.Get());
    m_context->IASetInputLayout(m_inputLayout.Get());
    m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
    m_context->PSSetShader(m_pixelShader.Get(), nullptr, 0);
    ID3D11ShaderResourceView* shadowView = m_shadowShaderResource.Get();
    m_context->PSSetShaderResources(1, 1, &shadowView);
    ID3D11SamplerState* shadowSampler = m_shadowSampler.Get();
    m_context->PSSetSamplers(1, 1, &shadowSampler);

    constexpr UINT stride = sizeof(Vertex);
    constexpr UINT offset = 0;
    ID3D11Buffer* vertexBuffer = m_vertexBuffer.Get();
    m_context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
    m_context->IASetIndexBuffer(m_indexBuffer.Get(), DXGI_FORMAT_R16_UINT, 0);
    m_context->IASetInputLayout(m_inputLayout.Get());
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(m_vertexShader.Get(), nullptr, 0);
    ID3D11Buffer* constantsBuffer = m_sceneConstants.Get();
    m_context->VSSetConstantBuffers(0, 1, &constantsBuffer);
    m_context->PSSetConstantBuffers(0, 1, &constantsBuffer);
    m_context->PSSetShader(m_pixelShader.Get(), nullptr, 0);
    ID3D11ShaderResourceView* environmentMaterialTextures[] = {
        m_grassAlbedoTexture.Get(), m_rockAlbedoTexture.Get(), m_woodAlbedoTexture.Get()};
    m_context->PSSetShaderResources(6, static_cast<UINT>(std::size(environmentMaterialTextures)),
        environmentMaterialTextures);
    ID3D11SamplerState* environmentSampler = m_textureSampler.Get();
    m_context->PSSetSamplers(0, 1, &environmentSampler);

    const auto drawCube = [&](const Mat4& worldTransform)
    {
        SceneConstants constants{projection * view * worldTransform, worldTransform, 0U, {0.0F, 0.0F, 0.0F},
            {cameraX, cameraY, cameraZ}, 0.018F, {-0.45F, -0.8F, 0.55F}, 5.0F,
            {0.32F, 0.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F, 1.0F}};
        for (std::size_t cascade = 0; cascade < 3; ++cascade) constants.lightViewProjection[cascade] = lightViewProjections[cascade];
        constants.cascadeSplits[0] = 25.0F; constants.cascadeSplits[1] = 60.0F; constants.cascadeSplits[2] = 130.0F;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_sceneConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            LogError("Could not update the per-object scene constants.");
            return;
        }
        *static_cast<SceneConstants*>(mapped.pData) = constants;
        m_context->Unmap(m_sceneConstants.Get(), 0);
        m_context->DrawIndexed(static_cast<UINT>(std::size(kCubeIndices)), 0, 0);
    };

    if (!hasSubmittedScene) {
    // Render terrain and forest as merged static meshes; the ground is now a real walkable-scale landscape.
    const Mat4 identity = Mat4::Identity();
    SceneConstants worldConstants{projection * view, identity, 0U, {0.0F, 0.0F, 0.0F},
        {cameraX, cameraY, cameraZ}, 0.018F, {-0.45F, -0.8F, 0.55F}, 5.0F,
        {0.92F, 0.0F, 0.0F, 0.0F}, {1.0F, 1.0F, 1.0F, 1.0F}};
    for (std::size_t cascade = 0; cascade < 3; ++cascade) worldConstants.lightViewProjection[cascade] = lightViewProjections[cascade];
    worldConstants.cascadeSplits[0] = 25.0F; worldConstants.cascadeSplits[1] = 60.0F; worldConstants.cascadeSplits[2] = 130.0F;
    D3D11_MAPPED_SUBRESOURCE worldMapped{};
    if (SUCCEEDED(m_context->Map(m_sceneConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &worldMapped))) {
        *static_cast<SceneConstants*>(worldMapped.pData) = worldConstants;
        m_context->Unmap(m_sceneConstants.Get(), 0);
        constexpr UINT worldStride = sizeof(Vertex);
        constexpr UINT worldOffset = 0;
        ID3D11Buffer* terrainVertex = m_terrainVertexBuffer.Get();
        m_context->IASetVertexBuffers(0, 1, &terrainVertex, &worldStride, &worldOffset);
        m_context->IASetIndexBuffer(m_terrainIndexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
        m_context->DrawIndexed(m_terrainIndexCount, 0, 0);
        ID3D11Buffer* forestVertex = m_forestVertexBuffer.Get();
        m_context->IASetVertexBuffers(0, 1, &forestVertex, &worldStride, &worldOffset);
        m_context->IASetIndexBuffer(m_forestIndexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
        const Vec3 cameraRight{std::cos(cameraYaw), 0.0F, -std::sin(cameraYaw)};
        const Vec3 cameraUp = cameraForward.Cross(cameraRight).Normalized()
            .value_or(Vec3{0.0F, 1.0F, 0.0F});
        const float tanHalfFov = std::tan(math::DegreesToRadians(27.5F));
        for (const ForestDrawChunk& chunk : m_forestChunks) {
            const Vec3 toChunk{chunk.centerX - cameraX, chunk.centerY - cameraY,
                               chunk.centerZ - cameraZ};
            const float distance = toChunk.Length();
            if (distance > 150.0F + chunk.radius) continue;
            const float forwardDistance = toChunk.Dot(cameraForward);
            if (forwardDistance < -chunk.radius) continue;
            const float horizontalLimit = std::max(forwardDistance, 0.0F) * tanHalfFov * aspect +
                                          chunk.radius;
            if (std::abs(toChunk.Dot(cameraRight)) > horizontalLimit) continue;
            const float verticalLimit = std::max(forwardDistance, 0.0F) * tanHalfFov + chunk.radius;
            if (std::abs(toChunk.Dot(cameraUp)) > verticalLimit) continue;
            const UINT lod = distance < 45.0F * adaptiveDetailScale ? 0U :
                (distance < 95.0F * adaptiveDetailScale ? 1U : 2U);
            if (chunk.indexCount[lod] != 0U)
                m_context->DrawIndexed(chunk.indexCount[lod], chunk.startIndex[lod], 0);
        }
        ID3D11Buffer* cubeVertex = m_vertexBuffer.Get();
        m_context->IASetVertexBuffers(0, 1, &cubeVertex, &stride, &offset);
        m_context->IASetIndexBuffer(m_indexBuffer.Get(), DXGI_FORMAT_R16_UINT, 0);
    } else {
        LogError("Could not update constants for terrain and forest rendering.");
    }

    // Render every imported submesh with its own glTF/MTL PBR material.
    const Mat4 houseWorld = Mat4::Translation({0.0F, -1.0F, 0.0F}) * Mat4::Scale({0.8F, 0.8F, 0.8F});
    constexpr UINT modelStride = sizeof(Vertex);
    constexpr UINT modelOffset = 0;
    ID3D11Buffer* modelVertexBuffer = m_modelVertexBuffer.Get();
    m_context->IASetVertexBuffers(0, 1, &modelVertexBuffer, &modelStride, &modelOffset);
    m_context->IASetIndexBuffer(m_modelIndexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
    ID3D11SamplerState* materialSampler = m_textureSampler.Get();
    for (const GpuSubmesh& submesh : m_modelSubmeshes) {
        if (submesh.materialIndex >= m_modelMaterials.size()) continue;
        const GpuModelMaterial& material = m_modelMaterials[submesh.materialIndex];
        SceneConstants houseConstants{projection * view * houseWorld, houseWorld,
            material.diffuse ? 1U : 0U, {0.0F, 0.0F, 0.0F},
            {cameraX, cameraY, cameraZ}, 0.018F, {-0.45F, -0.8F, 0.55F}, 5.0F,
            {material.roughnessFactor, material.metallicFactor, 0.0F, 0.0F},
            {material.baseColor[0], material.baseColor[1], material.baseColor[2], material.baseColor[3]}};
        for (std::size_t cascade = 0; cascade < 3; ++cascade)
            houseConstants.lightViewProjection[cascade] = lightViewProjections[cascade];
        houseConstants.cascadeSplits[0] = 25.0F;
        houseConstants.cascadeSplits[1] = 60.0F;
        houseConstants.cascadeSplits[2] = 130.0F;
        std::copy(std::begin(material.textureFlags), std::end(material.textureFlags),
            std::begin(houseConstants.textureFlags));
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_sceneConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            LogError("Could not update constants for an imported submesh.");
            continue;
        }
        *static_cast<SceneConstants*>(mapped.pData) = houseConstants;
        m_context->Unmap(m_sceneConstants.Get(), 0);
        ID3D11ShaderResourceView* materialViews[] = {
            material.diffuse.Get(), m_shadowShaderResource.Get(), material.normal.Get(),
            material.roughness.Get(), material.metallic.Get(), material.ambientOcclusion.Get()};
        m_context->PSSetShaderResources(0, static_cast<UINT>(std::size(materialViews)), materialViews);
        m_context->PSSetSamplers(0, 1, &materialSampler);
        m_context->DrawIndexed(submesh.indexCount, submesh.firstIndex, 0);
    }
    ID3D11ShaderResourceView* noModelTextures[6]{};
    m_context->PSSetShaderResources(0, static_cast<UINT>(std::size(noModelTextures)), noModelTextures);
    ID3D11Buffer* cubeVertexBuffer = m_vertexBuffer.Get();
    m_context->IASetVertexBuffers(0, 1, &cubeVertexBuffer, &stride, &offset);
    m_context->IASetIndexBuffer(m_indexBuffer.Get(), DXGI_FORMAT_R16_UINT, 0);

    const auto propA = Quaternion::FromAxisAngle({0.0F, 1.0F, 0.0F}, 0.55F + elapsedSeconds * 0.35F);
    const auto propB = Quaternion::FromAxisAngle({0.0F, 1.0F, 0.0F}, -0.8F);
    const auto propC = Quaternion::FromAxisAngle({0.3F, 1.0F, 0.0F}, 0.35F);
    drawCube(Mat4::Translation({-3.0F, -0.4F, 1.5F}) * Mat4::Rotation(propA.value_or(Quaternion::Identity())) * Mat4::Scale({0.6F, 0.6F, 0.6F}));
    drawCube(Mat4::Translation({2.4F, -0.4F, 2.6F}) * Mat4::Rotation(propB.value_or(Quaternion::Identity())) * Mat4::Scale({0.6F, 0.6F, 0.6F}));
    drawCube(Mat4::Translation({3.4F, -0.4F, -2.4F}) * Mat4::Rotation(propC.value_or(Quaternion::Identity())) * Mat4::Scale({0.6F, 0.6F, 0.6F}));
    drawCube(Mat4::Translation({-2.8F, -0.4F, -3.0F}) * Mat4::Scale({0.6F, 0.6F, 0.6F}));
    }

    if (hasSubmittedScene && m_submittedVertexBuffer.Get() != nullptr &&
        m_submittedIndexBuffer.Get() != nullptr) {
        constexpr UINT submittedStride = sizeof(renderer::SubmittedSceneVertex);
        constexpr UINT submittedOffset = 0;
        ID3D11Buffer* submittedVertices = m_submittedVertexBuffer.Get();
        m_context->IASetVertexBuffers(0, 1, &submittedVertices, &submittedStride, &submittedOffset);
        m_context->IASetIndexBuffer(m_submittedIndexBuffer.Get(), DXGI_FORMAT_R32_UINT, 0);
        std::vector<std::size_t> submittedDrawOrder;
        submittedDrawOrder.reserve(submittedGeometry.draws.size());
        for (std::size_t drawIndex = 0; drawIndex < submittedGeometry.draws.size(); ++drawIndex)
            if (renderer::IsSubmittedDrawVisible(submittedGeometry.draws[drawIndex], currentViewProjection))
                submittedDrawOrder.push_back(drawIndex);
        const auto cameraDistanceSquared = [&](const renderer::SubmittedDrawRange& draw) {
            const float centerX = (draw.localBoundsMin.x + draw.localBoundsMax.x) * 0.5F;
            const float centerY = (draw.localBoundsMin.y + draw.localBoundsMax.y) * 0.5F;
            const float centerZ = (draw.localBoundsMin.z + draw.localBoundsMax.z) * 0.5F;
            const math::Vec4 worldCenter = draw.world.Transform({centerX, centerY, centerZ, 1.0F});
            const float dx = worldCenter.x - cameraX;
            const float dy = worldCenter.y - cameraY;
            const float dz = worldCenter.z - cameraZ;
            return dx * dx + dy * dy + dz * dz;
        };
        std::stable_sort(submittedDrawOrder.begin(), submittedDrawOrder.end(),
            [&](const std::size_t left, const std::size_t right) {
                const auto leftMode = submittedGeometry.draws[left].material.alphaMode;
                const auto rightMode = submittedGeometry.draws[right].material.alphaMode;
                const bool leftTransparent = leftMode == renderer::MaterialAlphaMode::Blend;
                const bool rightTransparent = rightMode == renderer::MaterialAlphaMode::Blend;
                if (leftTransparent != rightTransparent) return !leftTransparent;
                return leftTransparent && cameraDistanceSquared(submittedGeometry.draws[left]) >
                    cameraDistanceSquared(submittedGeometry.draws[right]);
            });
        const float blendFactor[4] = {0.0F, 0.0F, 0.0F, 0.0F};
        for (const std::size_t drawIndex : submittedDrawOrder) {
            const renderer::SubmittedDrawRange& draw = submittedGeometry.draws[drawIndex];
            const bool transparent = draw.material.alphaMode == renderer::MaterialAlphaMode::Blend;
            m_context->OMSetBlendState(transparent ? m_alphaBlendState.Get() : nullptr,
                blendFactor, 0xffffffffU);
            m_context->RSSetState(draw.material.doubleSided
                ? m_rasterizerState.Get() : m_singleSidedRasterizerState.Get());
            m_context->OMSetDepthStencilState(
                transparent ? m_transparentDepthState.Get() : m_depthState.Get(), 0U);
            const GpuModelMaterial& material = m_submittedMaterials[drawIndex];
            ID3D11ShaderResourceView* materialViews[] = {
                material.diffuse.Get(), m_shadowShaderResource.Get(), material.normal.Get(),
                material.roughness.Get(), material.metallic.Get(), material.ambientOcclusion.Get()
            };
            ID3D11ShaderResourceView* emissiveView = material.emissive.Get();
            m_context->PSSetShaderResources(9, 1, &emissiveView);
            m_context->PSSetShaderResources(0, static_cast<UINT>(std::size(materialViews)), materialViews);
            SceneConstants constants{};
            constants.world = draw.world;
            constants.worldViewProjection = projection * view * draw.world;
            constants.useTexture = material.diffuse ? 1U : 0U;
            constants.cameraPosition[0] = cameraX;
            constants.cameraPosition[1] = cameraY;
            constants.cameraPosition[2] = cameraZ;
            const auto& environment = submittedScene->view.environment;
            std::memcpy(constants.diffuseIrradianceSH, environmentLighting.diffuse.data(), sizeof(constants.diffuseIrradianceSH));
            std::memcpy(constants.specularPrefilterSH, environmentLighting.specular.data(), sizeof(constants.specularPrefilterSH));
            constants.fogDensity = environment.enabled ? environment.fogDensity : 0.018F;
            constants.lightDirection[0] = environment.enabled ? -environment.sunDirection.x : -0.45F;
            constants.lightDirection[1] = environment.enabled ? -environment.sunDirection.y : -0.8F;
            constants.lightDirection[2] = environment.enabled ? -environment.sunDirection.z : 0.55F;
            constants.fogStart = environment.enabled ? environment.fogStart : 5.0F;
            if (environment.enabled) {
                constants.environmentSunColor[0] = environment.sunColor.x;
                constants.environmentSunColor[1] = environment.sunColor.y;
                constants.environmentSunColor[2] = environment.sunColor.z;
                constants.environmentSunColor[3] = environment.sunIntensity;
                constants.environmentAmbient[0] = environment.ambientColor.x;
                constants.environmentAmbient[1] = environment.ambientColor.y;
                constants.environmentAmbient[2] = environment.ambientColor.z;
                constants.environmentAmbient[3] = environment.ambientIntensity;
                constants.environmentFogColor[0] = environment.fogColor.x;
                constants.environmentFogColor[1] = environment.fogColor.y;
                constants.environmentFogColor[2] = environment.fogColor.z;
                constants.environmentFogColor[3] = 1.0F;
                constants.environmentWind[0] = environment.windDirectionX;
                constants.environmentWind[1] = environment.windDirectionZ;
                constants.environmentWind[2] = environment.windStrength;
                constants.environmentWind[3] = submittedScene->view.elapsedSeconds;
                constants.pointLightParameters[0] = static_cast<float>(submittedScene->view.pointLightCount);
                for (std::uint32_t lightIndex = 0U;
                    lightIndex < submittedScene->view.pointLightCount; ++lightIndex)
                {
                    const renderer::PointLight& light = submittedScene->view.pointLights[lightIndex];
                    constants.pointLightPositionRange[lightIndex][0] = light.position.x;
                    constants.pointLightPositionRange[lightIndex][1] = light.position.y;
                    constants.pointLightPositionRange[lightIndex][2] = light.position.z;
                    constants.pointLightPositionRange[lightIndex][3] = light.range;
                    constants.pointLightColorIntensity[lightIndex][0] = light.color.x;
                    constants.pointLightColorIntensity[lightIndex][1] = light.color.y;
                    constants.pointLightColorIntensity[lightIndex][2] = light.color.z;
                    constants.pointLightColorIntensity[lightIndex][3] = light.intensity;
                }
            }
            constants.materialProperties[0] = draw.material.roughness;
            constants.padding[0] = draw.material.snowSurface ? 1.0F : 0.0F;
            constants.materialProperties[1] = draw.material.metallic;
            constants.emissiveFactor[0] = draw.material.emissive.x;
            constants.emissiveFactor[1] = draw.material.emissive.y;
            constants.emissiveFactor[2] = draw.material.emissive.z;
            constants.emissiveFactor[3] = draw.material.doubleSided ? 1.0F : 0.0F;
            constants.advancedMaterial[0] = draw.material.normalScale;
            constants.advancedMaterial[1] = draw.material.occlusionStrength;
            constants.advancedMaterial[2] = draw.material.alphaCutoff;
            constants.advancedMaterial[3] = static_cast<float>(draw.material.alphaMode);
            // Untextured surfaces take the base color from the packed vertex color. With an
            // albedo map the shader samples the map instead, so the tint is applied here
            // (matching the Direct3D 12 path, which multiplies vertex color by the map).
            const bool hasAlbedoMap = !draw.material.baseColorTexture.empty();
            constants.baseColorFactor[0] = hasAlbedoMap ? draw.material.baseColor.x : 1.0F;
            constants.baseColorFactor[1] = hasAlbedoMap ? draw.material.baseColor.y : 1.0F;
            constants.baseColorFactor[2] = hasAlbedoMap ? draw.material.baseColor.z : 1.0F;
            constants.baseColorFactor[3] = 1.0F;
            for (std::size_t flag = 0; flag < std::size(material.textureFlags); ++flag)
                constants.textureFlags[flag] = material.textureFlags[flag];
            for (std::size_t flag = 0; flag < std::size(material.advancedTextureFlags); ++flag)
                constants.advancedTextureFlags[flag] = material.advancedTextureFlags[flag];
            for (std::size_t cascade = 0; cascade < 3; ++cascade)
                constants.lightViewProjection[cascade] = lightViewProjections[cascade];
            constants.cascadeSplits[0] = 25.0F;
            constants.cascadeSplits[1] = 60.0F;
            constants.cascadeSplits[2] = 130.0F;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(m_context->Map(m_sceneConstants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                LogError("Direct3D 11: submitted scene constants mapping failed.");
                continue;
            }
            *static_cast<SceneConstants*>(mapped.pData) = constants;
            m_context->Unmap(m_sceneConstants.Get(), 0);
            m_context->DrawIndexed(draw.indexCount, draw.firstIndex, static_cast<INT>(draw.firstVertex));
        }
        m_context->OMSetBlendState(nullptr, blendFactor, 0xffffffffU);
        m_context->OMSetDepthStencilState(m_depthState.Get(), 0U);
        m_context->RSSetState(m_rasterizerState.Get());
        ID3D11ShaderResourceView* nullMaterialViews[6]{};
        m_context->PSSetShaderResources(0, static_cast<UINT>(std::size(nullMaterialViews)), nullMaterialViews);
        ID3D11ShaderResourceView* nullEmissiveView = nullptr;
        m_context->PSSetShaderResources(9, 1, &nullEmissiveView);
    }

    // Composite the complete linear HDR scene into the swap chain. The HDR target must
    // be unbound before it is sampled, otherwise D3D11 reports a read/write hazard.
    ID3D11RenderTargetView* backBufferTarget = m_renderTarget.Get();
    const UINT writeIndex = m_historyWriteIndex;
    const UINT readIndex = 1U - writeIndex;
    ID3D11RenderTargetView* postTargets[] = {backBufferTarget, m_historyRenderTargets[writeIndex].Get()};
    m_context->OMSetRenderTargets(static_cast<UINT>(std::size(postTargets)), postTargets, nullptr);
    m_context->RSSetViewports(1, &mainViewport);
    m_context->OMSetDepthStencilState(m_skyDepthState.Get(), 0);
    m_context->IASetInputLayout(nullptr);
    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->VSSetShader(m_skyVertexShader.Get(), nullptr, 0);
    m_context->PSSetShader(m_postProcessPixelShader.Get(), nullptr, 0);
    ID3D11ShaderResourceView* hdrView = m_hdrShaderResource.Get();
    ID3D11ShaderResourceView* depthView = m_depthShaderResource.Get();
    ID3D11ShaderResourceView* historyView = m_historyShaderResources[readIndex].Get();
    ID3D11ShaderResourceView* postViews[] = {hdrView, depthView, historyView};
    m_context->PSSetShaderResources(0, static_cast<UINT>(std::size(postViews)), postViews);
    TemporalConstants temporalConstants{};
    // Gauss-Jordan inverse of the jittered camera view-projection matrix.
    double augmented[4][8]{};
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) augmented[row][column] = currentViewProjection.At(row, column);
        augmented[row][row + 4] = 1.0;
    }
    bool inverseValid = true;
    for (int column = 0; column < 4; ++column) {
        int pivot = column;
        for (int row = column + 1; row < 4; ++row)
            if (std::abs(augmented[row][column]) > std::abs(augmented[pivot][column])) pivot = row;
        if (std::abs(augmented[pivot][column]) < 1.0e-10) { inverseValid = false; break; }
        if (pivot != column) for (int j = 0; j < 8; ++j) std::swap(augmented[pivot][j], augmented[column][j]);
        const double divisor = augmented[column][column];
        for (int j = 0; j < 8; ++j) augmented[column][j] /= divisor;
        for (int row = 0; row < 4; ++row) if (row != column) {
            const double factor = augmented[row][column];
            for (int j = 0; j < 8; ++j) augmented[row][j] -= factor * augmented[column][j];
        }
    }
    if (inverseValid) {
        for (int row = 0; row < 4; ++row)
            for (int column = 0; column < 4; ++column)
                temporalConstants.inverseCurrentViewProjection.At(row, column) =
                    static_cast<float>(augmented[row][column + 4]);
    } else {
        temporalConstants.inverseCurrentViewProjection = Mat4::Identity();
    }
    const float cameraDeltaX = cameraX - m_previousCameraX;
    const float cameraDeltaY = cameraY - m_previousCameraY;
    const float cameraDeltaZ = cameraZ - m_previousCameraZ;
    const bool cameraCut = cameraDeltaX * cameraDeltaX + cameraDeltaY * cameraDeltaY +
        cameraDeltaZ * cameraDeltaZ > 9.0F;
    temporalConstants.previousViewProjection = m_previousViewProjection;
    temporalConstants.historyValid = (m_historyValid && inverseValid && !cameraCut) ? 1U : 0U;
    const renderer::PostProcessSettings postProcess = submittedScene != nullptr
        ? submittedScene->view.postProcess : renderer::PostProcessSettings{};
    temporalConstants.postProcessParameters[0] = postProcess.exposureCompensationEV;
    temporalConstants.postProcessParameters[1] = postProcess.ambientOcclusionStrength;
    temporalConstants.postProcessParameters[2] = postProcess.bloomIntensity;
    temporalConstants.postProcessParameters[3] = postProcess.bloomThreshold;
    temporalConstants.gradeParameters[0] = postProcess.contrast;
    temporalConstants.gradeParameters[1] = postProcess.saturation;
    temporalConstants.gradeParameters[2] = postProcess.vignette;
    temporalConstants.gradeParameters[3] = postProcess.filmGrain;
    temporalConstants.gradeSeed[0] = static_cast<float>((submittedScene != nullptr ? submittedScene->view.frameNumber : 0U) % 97U) * 7.31F;
    D3D11_MAPPED_SUBRESOURCE temporalMapped{};
    if (SUCCEEDED(m_context->Map(m_postProcessTemporalBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &temporalMapped))) {
        *static_cast<TemporalConstants*>(temporalMapped.pData) = temporalConstants;
        m_context->Unmap(m_postProcessTemporalBuffer.Get(), 0);
        ID3D11Buffer* temporalBuffer = m_postProcessTemporalBuffer.Get();
        m_context->PSSetConstantBuffers(0, 1, &temporalBuffer);
    }
    ID3D11SamplerState* postSampler = m_textureSampler.Get();
    m_context->PSSetSamplers(0, 1, &postSampler);
    m_context->Draw(3, 0);
    ID3D11ShaderResourceView* noPostViews[3]{};
    m_context->PSSetShaderResources(0, static_cast<UINT>(std::size(noPostViews)), noPostViews);
    m_historyValid = inverseValid;
    m_previousViewProjection = currentViewProjection;
    m_previousCameraX = cameraX;
    m_previousCameraY = cameraY;
    m_previousCameraZ = cameraZ;
    m_historyWriteIndex = 1U - writeIndex;
    ++m_frameIndex;
    m_context->OMSetDepthStencilState(m_depthState.Get(), 0);
    if (m_retainPresentedFrame) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
        if (SUCCEEDED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf())))) {
            D3D11_TEXTURE2D_DESC description{};
            backBuffer->GetDesc(&description);
            D3D11_TEXTURE2D_DESC existing{};
            if (m_presentedCopy) m_presentedCopy->GetDesc(&existing);
            if (!m_presentedCopy || existing.Width != description.Width ||
                existing.Height != description.Height) {
                m_presentedCopy.Reset();
                description.Usage = D3D11_USAGE_STAGING;
                description.BindFlags = 0;
                description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                description.MiscFlags = 0;
                if (FAILED(m_device->CreateTexture2D(&description, nullptr, m_presentedCopy.GetAddressOf())))
                    LogError("Direct3D 11: frame readback staging texture allocation failed.");
            }
            if (m_presentedCopy) m_context->CopyResource(m_presentedCopy.Get(), backBuffer.Get());
        }
    }
    const HRESULT presentResult = m_swapChain->Present(0, 0);
    if (presentResult == DXGI_ERROR_DEVICE_REMOVED || presentResult == DXGI_ERROR_DEVICE_RESET) {
        m_deviceLost = true;
        const HRESULT reason = m_device->GetDeviceRemovedReason();
        char message[192]{};
        std::snprintf(message, sizeof(message),
            "Direct3D 11: presentation lost the device (0x%08lX).",
            static_cast<unsigned long>(reason));
        LogError(message);
    } else if (FAILED(presentResult)) {
        const HRESULT reason = m_device->GetDeviceRemovedReason();
        if (FAILED(reason))
            m_deviceLost = true;
        LogError("Direct3D 11: swap-chain presentation failed.");
    } else {
        m_lastFrameSucceeded = true;
    }
}
} // namespace vanta
