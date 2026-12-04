// Physical Bokeh Depth of Field compute shader (Golden-Angle 32-tap spiral gather).
// Separates sharp foreground from blurred background, weights bright HDR bokeh discs naturally.
// gPush:
//   index0 = HDR input color (bindless)
//   index1 = scene depth (bindless)
//   index2 = linear clamp sampler
//   param0 = focusDistance (m)
//   param1 = focusRange / aperture width (m)
//   param2 = maxBlurPx (e.g. 12.0)
//   param3 = nearPlane (m)
// Output (set 1, u0): RGBA16_FLOAT bokeh-blurred HDR image.
#define LUMORA_COMPUTE 1
#include "common.hlsli"

[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture2D<float4> gDofOut DX_REGISTER_SPACE(u0, space1);

static const float kGoldenAngle = 2.39996323;

float dofLinearDepth(float rawDepth, float nearPlane) {
    return nearPlane / max(rawDepth, 1e-7);
}

float dofSignedCoc(float rawDepth, float focusDist, float focusRange, float maxBlur, float nearPlane) {
    float d = dofLinearDepth(rawDepth, nearPlane);
    float delta = d - focusDist;
    float outside = max(abs(delta) - focusRange * 0.5, 0.0);
    float coc = saturate(outside / max(focusRange, 1e-3)) * maxBlur;
    return delta < 0.0 ? -coc : coc;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint2 size;
    gDofOut.GetDimensions(size.x, size.y);
    int2 p = int2(id.xy);
    if (any(p >= int2(size))) {
        return;
    }

    SamplerState smp = gSamplers[gPush.index2];
    float2 invSize = 1.0 / float2(size);
    float2 uv = (float2(p) + 0.5) * invSize;
    float4 center = gTextures[gPush.index0].SampleLevel(smp, uv, 0.0);
    float centerDepth = gTextures[gPush.index1].SampleLevel(smp, uv, 0.0).r;

    float focusDist = max(gPush.param0, 0.1);
    float focusRange = max(gPush.param1, 0.05);
    float maxBlur = max(gPush.param2, 0.0);
    float nearPlane = max(gPush.param3, 0.01);

    float centerCoc = dofSignedCoc(centerDepth, focusDist, focusRange, maxBlur, nearPlane);
    float absCenterCoc = abs(centerCoc);
    if (absCenterCoc < 0.35 || maxBlur <= 0.1) {
        gDofOut[p] = center;
        return;
    }

    const int kSamples = 32;
    float3 colorSum = center.rgb;
    float weightSum = 1.0;

    [loop] for (int i = 1; i <= kSamples; ++i) {
        float fracIdx = float(i) / float(kSamples);
        float radius = sqrt(fracIdx) * absCenterCoc;
        float angle = float(i) * kGoldenAngle;
        float2 offset = float2(cos(angle), sin(angle)) * radius * invSize;
        float2 sampleUv = clamp(uv + offset, 0.0.xx, 1.0.xx);

        float sampleDepth = gTextures[gPush.index1].SampleLevel(smp, sampleUv, 0.0).r;
        float sampleCoc = dofSignedCoc(sampleDepth, focusDist, focusRange, maxBlur, nearPlane);
        float absSampleCoc = abs(sampleCoc);

        // Foreground bleed is allowed onto background; sharp foreground never bleeds onto blurred background.
        float w = (sampleCoc < 0.0) ? 1.0 : saturate(absSampleCoc / max(absCenterCoc, 1e-3));
        w *= smoothstep(radius - 0.5, radius + 0.5, absSampleCoc + 0.5);

        float3 sampleColor = gTextures[gPush.index0].SampleLevel(smp, sampleUv, 0.0).rgb;
        // Subtle HDR bokeh highlight boost (cat's-eye / bright circular bokeh).
        float luma = dot(sampleColor, float3(0.2126, 0.7152, 0.0722));
        float bokehWeight = w * (1.0 + saturate(luma - 1.5) * 0.25);

        colorSum += sampleColor * bokehWeight;
        weightSum += bokehWeight;
    }

    gDofOut[p] = float4(max(colorSum / max(weightSum, 1e-5), 0.0.xxx), center.a);
}
