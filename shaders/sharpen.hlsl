// AMD FidelityFX Contrast Adaptive Sharpening (CAS) compute shader.
// Restores micro-contrast after TAA / dynamic resolution upscaling without haloing or ringing.
// gPush:
//   index0 = input HDR/LDR color texture (bindless)
//   param0 = sharpness [0..1] (0.65 default when upscaling, 0.35 at native)
// Output (set 1, u0): RGBA16_FLOAT sharpened image.
#define LUMORA_COMPUTE 1
#include "common.hlsli"

[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture2D<float4> gCasOut DX_REGISTER_SPACE(u0, space1);

float casLuma(float3 c) {
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint2 size;
    gCasOut.GetDimensions(size.x, size.y);
    int2 p = int2(id.xy);
    if (any(p >= int2(size))) {
        return;
    }

    Texture2D src = gTextures[gPush.index0];
    int2 maxP = int2(size) - 1;
    float4 centerRaw = src.Load(int3(p, 0));
    float sharpness = saturate(gPush.param0);
    if (sharpness <= 1e-4) {
        gCasOut[p] = centerRaw;
        return;
    }

    // 3x3 cross + corners neighborhood (FidelityFX CAS).
    float3 a = src.Load(int3(clamp(p + int2(-1, -1), int2(0, 0), maxP), 0)).rgb;
    float3 b = src.Load(int3(clamp(p + int2( 0, -1), int2(0, 0), maxP), 0)).rgb;
    float3 c = src.Load(int3(clamp(p + int2( 1, -1), int2(0, 0), maxP), 0)).rgb;
    float3 d = src.Load(int3(clamp(p + int2(-1,  0), int2(0, 0), maxP), 0)).rgb;
    float3 e = centerRaw.rgb;
    float3 f = src.Load(int3(clamp(p + int2( 1,  0), int2(0, 0), maxP), 0)).rgb;
    float3 g = src.Load(int3(clamp(p + int2(-1,  1), int2(0, 0), maxP), 0)).rgb;
    float3 h = src.Load(int3(clamp(p + int2( 0,  1), int2(0, 0), maxP), 0)).rgb;
    float3 i = src.Load(int3(clamp(p + int2( 1,  1), int2(0, 0), maxP), 0)).rgb;

    // Soft min and max (averaged cross + 3x3) to avoid single-pixel noise amplification.
    float3 mn = min(min(min(d, e), min(f, b)), h);
    float3 mn2 = min(mn, min(min(a, c), min(g, i)));
    mn += mn2;

    float3 mx = max(max(max(d, e), max(f, b)), h);
    float3 mx2 = max(mx, max(max(a, c), max(g, i)));
    mx += mx2;

    // Smooth minimum distance to signal limit divided by smooth max.
    float3 rcpMx = rcp(max(mx, 1e-5.xxx));
    float3 amp = saturate(min(mn, 2.0 - mx) * rcpMx);
    amp = sqrt(amp);

    float peak = -rcp(lerp(8.0, 5.0, sharpness));
    float3 w = amp * peak;
    float3 rcpWeight = rcp(1.0 + 4.0 * w);

    float3 outColor = ((b + d + f + h) * w + e) * rcpWeight;
    gCasOut[p] = float4(max(outColor, 0.0.xxx), centerRaw.a);
}
