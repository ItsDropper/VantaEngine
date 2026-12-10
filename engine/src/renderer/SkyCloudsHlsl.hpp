#pragma once

// HLSL shared by both backends so the overcast sky is identical on D3D11 and D3D12.
// Clouds are a single stratus deck evaluated along the world-space view ray: it stays
// anchored when the camera turns, compresses toward the horizon, and converges to the
// scene fog color there so distant terrain and sky meet without a seam.
#define VANTA_SKY_CLOUDS_HLSL R"VSKY(
float SkyHash(float2 p)
{
    float3 q = frac(float3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}
float SkyNoise(float2 p)
{
    float2 cell = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(SkyHash(cell), SkyHash(cell + float2(1, 0)), f.x),
                lerp(SkyHash(cell + float2(0, 1)), SkyHash(cell + float2(1, 1)), f.x), f.y);
}
float SkyFbm(float2 p)
{
    float sum = 0.0;
    float amplitude = 0.5;
    [unroll] for (int octave = 0; octave < 5; ++octave)
    {
        sum += SkyNoise(p) * amplitude;
        p = float2(p.x * 1.6 - p.y * 1.2, p.x * 1.2 + p.y * 1.6) + 11.7;
        amplitude *= 0.5;
    }
    return sum / 0.96875;
}
float3 OvercastSky(float3 direction, float3 sunDirection, float3 horizonColor,
                   float3 zenithColor, float3 sunColor)
{
    float elevation = saturate(direction.y);
    float3 clearSky = lerp(horizonColor, zenithColor, pow(elevation, 0.55));
    float2 plane = direction.xz / (elevation + 0.11);
    float2 warp = float2(SkyFbm(plane * 0.55 + 3.1), SkyFbm(plane * 0.55 + 19.4)) - 0.5;
    float body = SkyFbm(plane * float2(0.62, 0.95) + warp * 1.7);
    float detail = SkyFbm(plane * 2.7 + warp * 2.4 + 41.0);
    float density = body * 0.78 + detail * 0.22;
    float coverage = smoothstep(0.52, 0.74, density);
    float thickness = smoothstep(0.58, 0.84, density);
    float cosSun = saturate(dot(direction, sunDirection));
    // Thin cloud transmits and forward-scatters sunlight; thick cloud bases darken.
    float3 lit = horizonColor * 1.18 + sunColor * (0.08 + 0.55 * pow(cosSun, 6.0));
    float3 shaded = lerp(horizonColor, zenithColor, 0.45) * 0.86;
    float3 cloud = lerp(lit, shaded, thickness);
    float3 sky = lerp(clearSky, cloud, coverage * 0.94);
    sky += sunColor * (pow(cosSun, 900.0) * 3.0 + pow(cosSun, 24.0) * 0.20) *
        (1.0 - coverage * 0.82);
    float haze = 1.0 - smoothstep(0.0, 0.16, elevation);
    return lerp(sky, horizonColor + sunColor * pow(cosSun, 5.0) * 0.16, haze);
}
)VSKY"
