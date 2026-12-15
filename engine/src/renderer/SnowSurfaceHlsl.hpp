#pragma once

// HLSL shared by both backends for wind-worked snow. Terrain triangles are metres
// across, so the structure a low winter sun reveals (dunes, wind-cut ridges, lumps)
// is evaluated per pixel in world space with analytic-style finite-difference
// normals, and each band fades out before it becomes smaller than a pixel.
#define VANTA_SNOW_SURFACE_HLSL R"VSNOW(
float SnowHash(float2 p)
{
    float3 q = frac(float3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}
float SnowNoise(float2 p)
{
    float2 cell = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(SnowHash(cell), SnowHash(cell + float2(1, 0)), f.x),
                lerp(SnowHash(cell + float2(0, 1)), SnowHash(cell + float2(1, 1)), f.x), f.y);
}
// Height in metres. footprint is the world-space size of the shaded pixel.
float SnowHeight(float2 p, float2 wind, float footprint)
{
    float2 along = float2(dot(p, wind), dot(p, float2(-wind.y, wind.x)));
    float duneFade = saturate(2.0 - footprint * 1.6);
    float ridgeFade = saturate(1.6 - footprint * 6.0);
    float lumpFade = saturate(1.6 - footprint * 14.0);
    float height = SnowNoise(along * float2(0.115, 0.19) + 4.7) * 0.34 * duneFade;
    float warp = SnowNoise(along * 0.33 + 23.0) * 2.2;
    float ridge = SnowNoise(float2(along.x * 0.52, along.y * 1.85 + warp));
    float exposed = smoothstep(0.34, 0.68, SnowNoise(p * 0.085 - 13.0));
    height += ridge * ridge * 0.15 * (0.25 + 0.75 * exposed) * ridgeFade;
    height += SnowNoise(p * 2.6 + 61.0) * 0.032 * lumpFade;
    height += SnowNoise(p * 9.5 - 7.0) * 0.007 * saturate(1.6 - footprint * 45.0);
    return height;
}
void ShadeSnowSurface(float3 worldPosition, float footprint, float2 wind,
                      inout float3 normal, inout float3 albedo)
{
    const float e = clamp(footprint, 0.035, 0.6);
    float2 p = worldPosition.xz;
    float h = SnowHeight(p, wind, footprint);
    float2 gradient = float2(SnowHeight(p + float2(e, 0), wind, footprint) - h,
                             SnowHeight(p + float2(0, e), wind, footprint) - h) / e;
    normal = normalize(normal + float3(-gradient.x, 0.0, -gradient.y));
    // Fresh powder settles bright in hollows' lee and wind-packed crust reads cooler.
    float crust = SnowNoise(p * 0.21 + 71.0);
    float patchiness = SnowNoise(p * 0.047 - 29.0);
    // Real snow albedo is 0.8-0.9, never pure white; keeping it there stops overcast exposure from clipping the relief.
    albedo *= 0.88 * lerp(float3(0.925, 0.95, 0.985), float3(1.025, 1.02, 1.015),
        saturate(crust * 0.65 + patchiness * 0.65 - 0.15));
}
// Isolated ice facets that catch direct sun near the camera.
float SnowGlint(float3 worldPosition, float3 normal, float3 halfVector, float footprint)
{
    float2 cell = floor(worldPosition.xz * 42.0);
    float pick = SnowHash(cell);
    if (pick < 0.965) return 0.0;
    float3 facet = normalize(normal + (float3(SnowHash(cell + 17.0), SnowHash(cell + 41.0),
        SnowHash(cell + 73.0)) - 0.5) * 1.1);
    return pow(saturate(dot(facet, halfVector)), 90.0) * saturate(1.5 - footprint * 28.0);
}
)VSNOW"

// Boot prints pressed into the snow. Included after a cbuffer that declares
// `float4 snowFootprintCount` and `float4 snowFootprints[64]` (x, z, yaw, heel depth in metres).
// The print is an analytic height field in world space: a boot-shaped pit with a steep wall, a
// deeper heel, tread ridges and a rim of displaced snow, so it stays sharp at any camera distance.
#define VANTA_SNOW_FOOTPRINT_HLSL R"VFOOT(
float SnowFootprintHeight(float2 p, float4 stamp)
{
    float2 d = p - stamp.xy;
    float2 forward = float2(cos(stamp.z), sin(stamp.z));
    float u = dot(d, forward);
    float v = dot(d, float2(-forward.y, forward.x));
    float t = u / 0.16;
    float halfWidth = lerp(0.034, 0.053, smoothstep(-0.9, 0.25, t));
    halfWidth *= 1.0 - 0.5 * smoothstep(0.5, 1.0, t);
    float r = sqrt(t * t + (v * v) / (halfWidth * halfWidth));
    float depth = stamp.w * (1.0 + 0.30 * smoothstep(-0.2, -0.85, t));
    depth *= 1.0 - 0.30 * exp(-pow((t + 0.05) * 2.6, 2.0));
    float pit = depth * (1.0 - smoothstep(0.58, 1.0, r));
    pit *= 1.0 + 0.10 * sin(u * 120.0) * (1.0 - smoothstep(0.55, 0.85, r));
    float rim = 0.26 * stamp.w * exp(-pow((r - 1.24) / 0.17, 2.0));
    return rim - pit;
}
void ApplySnowFootprints(float3 worldPosition, float pixelFootprint, inout float3 normal, inout float3 albedo)
{
    const float fade = saturate(1.0 - pixelFootprint * 6.5);
    const uint count = (uint)snowFootprintCount.x;
    if (fade <= 0.0 || count == 0u) return;
    const float e = clamp(pixelFootprint * 0.6, 0.004, 0.03);
    const float2 p = worldPosition.xz;
    float h0 = 0.0, hx = 0.0, hz = 0.0;
    [loop] for (uint i = 0u; i < count; ++i)
    {
        float4 stamp = snowFootprints[i];
        float2 d = p - stamp.xy;
        if (stamp.w <= 0.0 || dot(d, d) > 0.09) continue;
        h0 += SnowFootprintHeight(p, stamp);
        hx += SnowFootprintHeight(p + float2(e, 0.0), stamp);
        hz += SnowFootprintHeight(p + float2(0.0, e), stamp);
    }
    h0 = max(h0, -0.22);
    float2 gradient = float2(hx - h0, hz - h0) / e;
    normal = normalize(normal + float3(-gradient.x, 0.0, -gradient.y) * (2.4 * fade));
    float pitted = saturate(-h0 * 16.0) * fade;
    // Compressed snow is denser and bluer; the pit floor sits in its own shadow.
    albedo *= lerp(float3(1.0, 1.0, 1.0), float3(0.84, 0.90, 1.0), pitted);
    albedo *= 1.0 - 0.34 * saturate(-h0 / 0.05) * fade;
}
)VFOOT"
