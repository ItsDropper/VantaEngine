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
