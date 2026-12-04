// Post effects on the HDR image before tone mapping.
//   PSDepthOfField: gPush.index0 = HDR, index1 = depth, index2 = sampler. A 24-tap disk gather
//                   whose radius follows each pixel's circle of confusion (gFrame.depthOfField).
//   PSShafts:       gPush.index0 = HDR, index1 = depth, index2 = sampler. Radial blur of the sky
//                   seen through the scene towards the sun (half resolution).
//   PSShaftsAdd:    gPush.index0 = shafts, index2 = sampler; added onto the HDR image.
#include "common.hlsli"
#include "fullscreen.hlsli"

FullscreenOut VSMain(uint id : SV_VertexID) {
    return fullscreenTriangle(id);
}

#if defined(LUMORA_STAGE_FRAG)
/// Metres from the camera of a reversed infinite-Z depth (depth = near / distance).
float linearDistance(float depth) {
    return gFrame.depthOfField.w / max(depth, 1e-7);
}

float circleOfConfusion(float depth) {
    float d = linearDistance(depth);
    float outside = max(abs(d - gFrame.depthOfField.x) - gFrame.depthOfField.y * 0.5, 0.0);
    return saturate(outside / max(gFrame.depthOfField.y, 1e-3)) * gFrame.depthOfField.z;
}

static const float2 kDisk[24] = {
    float2(0.000, 0.333), float2(0.289, -0.167), float2(-0.289, -0.167), float2(0.000, -0.667),
    float2(0.577, 0.333), float2(-0.577, 0.333), float2(0.471, -0.471), float2(-0.471, -0.471),
    float2(0.667, 0.000), float2(-0.667, 0.000), float2(0.000, 0.667), float2(0.866, 0.500),
    float2(-0.866, 0.500), float2(0.000, -1.000), float2(0.500, 0.866), float2(-0.500, 0.866),
    float2(0.966, -0.259), float2(-0.966, -0.259), float2(0.707, -0.707), float2(-0.707, -0.707),
    float2(1.000, 0.000), float2(-1.000, 0.000), float2(0.259, 0.966), float2(-0.259, 0.966)};

float4 PSDepthOfField(FullscreenOut input) : SV_Target0 {
    SamplerState smp = gSamplers[gPush.index2];
    float depth = gTextures[gPush.index1].SampleLevel(smp, input.uv, 0.0).r;
    float coc = circleOfConfusion(depth);
    float3 sum = gTextures[gPush.index0].SampleLevel(smp, input.uv, 0.0).rgb;
    float weight = 1.0;
    if (coc > 0.5) {
        float2 texel = gFrame.outputSize.zw;  // after TAA: the output's pixels
        for (int i = 0; i < 24; ++i) {
            float2 uv = input.uv + kDisk[i] * coc * texel;
            float sampleDepth = gTextures[gPush.index1].SampleLevel(smp, uv, 0.0).r;
            // A sharp foreground must not bleed into a blurred background behind it.
            float w = saturate(circleOfConfusion(sampleDepth) / coc + (sampleDepth < depth ? 1.0 : 0.0));
            sum += gTextures[gPush.index0].SampleLevel(smp, uv, 0.0).rgb * w;
            weight += w;
        }
    }
    return float4(sum / weight, 1.0);
}

float4 PSShafts(FullscreenOut input) : SV_Target0 {
    SamplerState smp = gSamplers[gPush.index2];
    float2 sun = gFrame.sunShafts.xy;
    float2 step = (sun - input.uv) / 48.0;
    float2 uv = input.uv;
    float decay = 1.0;
    float3 sum = 0.0.xxx;
    for (int i = 0; i < 48; ++i) {
        uv += step;
        // Only the sky (depth at the far plane) emits; the scene blocks it.
        float sky = gTextures[gPush.index1].SampleLevel(smp, uv, 0.0).r <= 1e-7 ? 1.0 : 0.0;
        float3 c = min(gTextures[gPush.index0].SampleLevel(smp, uv, 0.0).rgb, 8.0.xxx);
        sum += c * sky * decay;
        decay *= 0.965;
    }
    return float4(sum / 48.0 * gFrame.sunShafts.z * gFrame.sunShafts.w, 1.0);
}

float4 PSShaftsAdd(FullscreenOut input) : SV_Target0 {
    return float4(gTextures[gPush.index0].SampleLevel(gSamplers[gPush.index2], input.uv, 0.0).rgb, 1.0);
}

/// Anamorphic Lens Flare / Glare + Radial Chromatic Aberration + Temporal Film Grain.
/// gPush: index0 = HDR scene, index2 = sampler,
///        param0 = chromatic aberration strength (e.g. 0.0025),
///        param1 = anamorphic glare strength (e.g. 0.18),
///        param2 = film grain strength (e.g. 0.015),
///        param3 = timeSeconds.
float4 PSLensOptics(FullscreenOut input) : SV_Target0 {
    SamplerState smp = gSamplers[gPush.index2];
    float2 uv = input.uv;
    float2 fromCenter = uv - 0.5;
    float dist2 = dot(fromCenter, fromCenter);

    // 1. Subtle radial chromatic aberration at lens edges.
    float ca = max(gPush.param0, 0.0) * dist2;
    float r = gTextures[gPush.index0].SampleLevel(smp, clamp(uv + fromCenter * ca, 0.0.xx, 1.0.xx), 0.0).r;
    float g = gTextures[gPush.index0].SampleLevel(smp, uv, 0.0).g;
    float b = gTextures[gPush.index0].SampleLevel(smp, clamp(uv - fromCenter * ca, 0.0.xx, 1.0.xx), 0.0).b;
    float3 color = float3(r, g, b);

    // 2. Anamorphic horizontal glare streak + ghosting from bright HDR highlights.
    float glareStrength = max(gPush.param1, 0.0);
    if (glareStrength > 1e-4) {
        float3 streak = 0.0.xxx;
        [unroll] for (int i = -4; i <= 4; ++i) {
            if (i == 0) continue;
            float2 sUv = clamp(uv + float2(float(i) * 0.012, 0.0), 0.0.xx, 1.0.xx);
            float3 s = gTextures[gPush.index0].SampleLevel(smp, sUv, 0.0).rgb;
            float bright = max(max(s.r, max(s.g, s.b)) - 1.6, 0.0);
            float w = exp(-abs(float(i)) * 0.45);
            streak += s * (bright / max(bright + 1.0, 1e-4)) * w;
        }
        // Anamorphic cool-blue tint + opposite-quadrant lens ghost.
        float2 ghostUv = clamp(1.0 - uv, 0.0.xx, 1.0.xx);
        float3 ghost = gTextures[gPush.index0].SampleLevel(smp, ghostUv, 0.0).rgb;
        float ghostBright = max(max(ghost.r, max(ghost.g, ghost.b)) - 2.0, 0.0);
        color += streak * float3(0.65, 0.85, 1.25) * (glareStrength * 0.14);
        color += ghost * (ghostBright / max(ghostBright + 1.0, 1e-4)) * float3(1.1, 0.85, 0.7) * (glareStrength * 0.06);
    }

    // 3. Organic temporal film grain (stronger in shadows, subtle in highlights).
    float grainStrength = max(gPush.param2, 0.0);
    if (grainStrength > 1e-4) {
        float seed = dot(input.position.xy + frac(gPush.param3 * 13.7) * 512.0, float2(12.9898, 78.233));
        float grain = frac(sin(seed) * 43758.5453) * 2.0 - 1.0;
        float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
        color += grain * grainStrength * saturate(1.0 - luma * 0.4);
    }

    return float4(max(color, 0.0.xxx), 1.0);
}
#endif
