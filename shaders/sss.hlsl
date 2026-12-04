// Separable Screen-Space Subsurface Scattering (Jimenez et al. 2015).
// Two-pass bilateral blur (horizontal then vertical) with physically inspired RGB diffusion
// profile (red scatters deepest, green medium, blue shallow — ideal for skin, foliage, wax, marble).
// gPush:
//   index0 = HDR input color (bindless)
//   index1 = scene depth (bindless)
//   index2 = linear clamp sampler
//   flags  = bit0: 0 = horizontal pass, 1 = vertical pass
//   param0 = scattering width (world metres, e.g. 0.015 for skin)
//   param1 = strength [0..1]
//   param2 = depth falloff sharpness (e.g. 300.0)
// Output (set 1, u0): RGBA16_FLOAT scattered HDR radiance.
#define LUMORA_COMPUTE 1
#include "common.hlsli"

[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture2D<float4> gSssOut DX_REGISTER_SPACE(u0, space1);

// 7-tap separable Jimenez SSSSS profile: (weight.rgb, offset in [-1, 1]).
static const float4 kSssKernel[7] = {
    float4(0.036, 0.004, 0.001, -1.000),
    float4(0.088, 0.024, 0.008, -0.580),
    float4(0.184, 0.118, 0.068, -0.240),
    float4(0.384, 0.708, 0.846,  0.000),
    float4(0.184, 0.118, 0.068,  0.240),
    float4(0.088, 0.024, 0.008,  0.580),
    float4(0.036, 0.004, 0.001,  1.000)
};

float sssLinearDepth(float depth) {
    float nearPlane = gFrame.projection[2][3];
    return nearPlane / max(depth, 1e-6);
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint2 size;
    gSssOut.GetDimensions(size.x, size.y);
    int2 p = int2(id.xy);
    if (any(p >= int2(size))) {
        return;
    }

    float2 uv = (float2(p) + 0.5) / float2(size);
    SamplerState smp = gSamplers[gPush.index2];
    float4 centerColor = gTextures[gPush.index0].SampleLevel(smp, uv, 0.0);
    float centerDepthRaw = gTextures[gPush.index1].SampleLevel(smp, uv, 0.0).r;
    float strength = saturate(gPush.param1);
    if (centerDepthRaw <= 0.0 || strength <= 1e-4) {
        gSssOut[p] = centerColor;
        return;
    }

    float centerDist = sssLinearDepth(centerDepthRaw);
    float worldWidth = max(gPush.param0, 0.001);
    float projScale = abs(gFrame.projection[1][1]) * 0.5;
    float screenRadius = clamp(worldWidth * projScale / max(centerDist, 0.05), 0.0, 0.035);
    if (screenRadius < 1e-4) {
        gSssOut[p] = centerColor;
        return;
    }

    float2 dir = ((gPush.flags & 1u) != 0u)
                     ? float2(0.0, screenRadius)
                     : float2(screenRadius * (float(size.y) / max(float(size.x), 1.0)), 0.0);
    float falloff = max(gPush.param2, 10.0);

    float3 sum = 0.0.xxx;
    float3 weightSum = 0.0.xxx;

    [unroll] for (int i = 0; i < 7; ++i) {
        float2 sampleUv = clamp(uv + dir * kSssKernel[i].w, 0.0.xx, 1.0.xx);
        float sampleDepthRaw = gTextures[gPush.index1].SampleLevel(smp, sampleUv, 0.0).r;
        float sampleDist = sssLinearDepth(sampleDepthRaw);
        float dz = abs(centerDist - sampleDist);
        // Prevent bleeding across silhouette discontinuities.
        float depthWeight = saturate(1.0 - dz * falloff / max(centerDist, 0.25));
        float3 sampleColor = gTextures[gPush.index0].SampleLevel(smp, sampleUv, 0.0).rgb;
        float3 w = kSssKernel[i].rgb;
        sum += lerp(centerColor.rgb, sampleColor, depthWeight) * w;
        weightSum += w;
    }

    float3 scattered = sum / max(weightSum, 1e-5.xxx);
    gSssOut[p] = float4(lerp(centerColor.rgb, scattered, strength), centerColor.a);
}
