#include "common.hlsli"
#include "fullscreen.hlsli"

// gPush: index0 = HDR scene, index1 = sampler, index2 = bloom texture, flags bit0 = encode sRGB,
//        bit1 = bloom present, bit2 = perceptual luma into alpha (input of FXAA),
//        bit3 = linear output: the scene's HDR radiance unchanged (probe baking),
//        bit4 = automatic exposure: param0 is asfloat(the R32F exposure texture);
//        bits 5..6 = tonemapper (0 = ACES, 1 = AgX Punchy, 2 = Khronos PBR Neutral);
//        param0 = exposure, param1 = bloom strength, param2 = vignette,
//        param3 = bloom normalisation (1 / number of summed chain levels).

FullscreenOut VSMain(uint id : SV_VertexID) {
    return fullscreenTriangle(id);
}

/// ACES filmic approximation (Narkowicz 2015).
float3 acesFilm(float3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

/// AgX filmic tone mapping (Troy Sobotka / Blender 4.x) with punchy look:
/// preserves smooth natural highlight desaturation without ACES hue shifts.
float3 agxDefaultContrastApprox(float3 x) {
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return +15.5 * x4 * x2
           - 40.14 * x4 * x
           + 31.96 * x4
           - 6.868 * x2 * x
           + 0.4298 * x2
           + 0.1191 * x
           - 0.00232;
}

float3 agxFilmic(float3 val) {
    const float3x3 agxMat = float3x3(
        0.842479062253094, 0.0784335999999992, 0.0792237451477643,
        0.0423282422610123, 0.878468636469772, 0.0791661274605434,
        0.0423756549057051, 0.0784336, 0.879142973793104);
    const float3x3 agxMatInv = float3x3(
        1.19687900512017, -0.0980208811401368, -0.0990297440797205,
        -0.0528968517574562, 1.15190312990417, -0.0989611768448433,
        -0.0529716355144438, -0.0980434501171241, 1.15107367264116);
    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    val = mul(agxMat, max(val, 1e-6.xxx));
    val = clamp(log2(val), minEv, maxEv);
    val = (val - minEv) / (maxEv - minEv);
    val = agxDefaultContrastApprox(val);
    val = mul(agxMatInv, val);
    // Subtle punchy look (contrast power + slight saturation boost) in linear display space.
    val = saturate(val);
    float luma = dot(val, float3(0.2126, 0.7152, 0.0722));
    val = pow(max(val, 0.0.xxx), 1.12.xxx);
    val = saturate(lerp(luma.xxx, val, 1.15));
    return val;
}

/// Khronos PBR Neutral tone mapper: true-to-albedo midtones with smooth highlight roll-off.
float3 pbrNeutral(float3 color) {
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;
    color = max(color, 0.0.xxx);
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) {
        return saturate(color);
    }
    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return saturate(lerp(color, newPeak.xxx, g));
}

float3 linearToSrgb(float3 c) {
    float3 low = c * 12.92;
    float3 high = 1.055 * pow(max(c, 0.0.xxx), 1.0 / 2.4) - 0.055;
    return lerp(high, low, step(c, 0.0031308.xxx));
}

/// Interleaved gradient noise, used to dither away 8-bit banding.
float gradientNoise(float2 pixel) {
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float4 PSMain(FullscreenOut input) : SV_Target0 {
    float3 hdr = gTextures[gPush.index0].SampleLevel(gSamplers[gPush.index1], input.uv, 0.0).rgb;
    if ((gPush.flags & 8u) != 0u) {
        return float4(hdr, 1.0);
    }
    if ((gPush.flags & 2u) != 0u) {
        float3 bloom = gTextures[gPush.index2].SampleLevel(gSamplers[gPush.index1], input.uv, 0.0).rgb;
        hdr = lerp(hdr, bloom * gPush.param3, gPush.param1);
    }
    float2 centered = input.uv - 0.5;
    float vignette = saturate(1.0 - gPush.param2 * pow(dot(centered, centered) * 2.2, 1.3));
    // White balance in linear light: warm adds red and takes blue, tint trades green for magenta.
    float temperature = gFrame.grading.z;
    float tint = gFrame.grading.w;
    hdr *= float3(1.0 + 0.2 * temperature + 0.1 * tint, 1.0 - 0.2 * tint, 1.0 - 0.2 * temperature + 0.1 * tint);
    // An if, not ?: (HLSL evaluates both sides: param0's bits as a texture index would read
    // outside the table, which software Vulkan does not survive).
    float exposure = gPush.param0;
    if ((gPush.flags & 16u) != 0u) {
        exposure = gTextures[asuint(gPush.param0)].Load(int3(0, 0, 0)).r;
    }
    uint tmMode = (gPush.flags >> 5u) & 3u;
    float3 exposed = hdr * exposure * vignette;
    float3 color = tmMode == 1u ? agxFilmic(exposed) : (tmMode == 2u ? pbrNeutral(exposed) : acesFilm(exposed));
    // Contrast around middle grey, then saturation, on the display-referred image.
    color = saturate((color - 0.18) * gFrame.grading.x + 0.18);
    float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
    color = saturate(lerp(luma.xxx, color, gFrame.grading.y));
    if ((gPush.flags & 1u) != 0u) {
        color = linearToSrgb(color);
    }
    float noise = (gradientNoise(input.position.xy) - 0.5) / 255.0;
    color += noise;
    // FXAA reads luma from alpha: of the gamma-encoded colour, like the eye sees contrast.
    float alpha = (gPush.flags & 4u) != 0u ? dot(saturate(color), float3(0.299, 0.587, 0.114)) : 1.0;
    return float4(color, alpha);
}
