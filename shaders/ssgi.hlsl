// Half-resolution Screen-Space Global Illumination (SSGI) compute shader.
// Traces cosine-weighted hemisphere rays in screen space to capture fine-scale indirect
// colour bleeding (centimetre detail complementing coarse 3D SDF GI).
// gPush:
//   index0 = scene depth (bindless)
//   index1 = lit HDR scene color (bindless)
//   index2 = linear clamp sampler
//   param0 = rayLength (world metres, e.g. 4.0)
//   param1 = intensity (e.g. 0.75)
//   param2 = frameIndex (asfloat)
// Output (set 1, u0): RGBA16_FLOAT indirect diffuse irradiance (rgb) + confidence (a).
#define LUMORA_COMPUTE 1
#include "common.hlsli"

[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture2D<float4> gSsgiOut DX_REGISTER_SPACE(u0, space1);

float ssgiHash(float2 p) {
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float3 ssgiWorldPos(float2 uv, float depth) {
    float4 w = mul(gFrame.inverseViewProjection, float4(uv * 2.0 - 1.0, depth, 1.0));
    return w.xyz / max(abs(w.w), 1e-6);
}

float3 ssgiCosineHemisphere(float3 n, float u1, float u2) {
    float3 up = abs(n.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 t = normalize(cross(up, n));
    float3 b = cross(n, t);
    float r = sqrt(saturate(u1));
    float phi = 2.0 * PI * u2;
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(saturate(1.0 - u1)));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint2 outSize;
    gSsgiOut.GetDimensions(outSize.x, outSize.y);
    int2 p = int2(id.xy);
    if (any(p >= int2(outSize))) {
        return;
    }

    SamplerState smp = gSamplers[gPush.index2];
    float2 uv = (float2(p) + 0.5) / float2(outSize);
    float depth = gTextures[gPush.index0].SampleLevel(smp, uv, 0.0).r;
    if (depth <= 0.0) {
        gSsgiOut[p] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    // Reconstruct world position and normal from depth neighbors.
    float2 texel = gFrame.viewportSize.zw;
    float3 pos = ssgiWorldPos(uv, depth);
    float dR = gTextures[gPush.index0].SampleLevel(smp, clamp(uv + float2(texel.x, 0.0), 0.0.xx, 1.0.xx), 0.0).r;
    float dU = gTextures[gPush.index0].SampleLevel(smp, clamp(uv + float2(0.0, texel.y), 0.0.xx, 1.0.xx), 0.0).r;
    float3 pR = ssgiWorldPos(uv + float2(texel.x, 0.0), dR > 0.0 ? dR : depth);
    float3 pU = ssgiWorldPos(uv + float2(0.0, texel.y), dU > 0.0 ? dU : depth);
    float3 n = normalize(cross(pU - pos, pR - pos));
    float3 toCam = normalize(gFrame.cameraPositionTime.xyz - pos);
    if (dot(n, toCam) < 0.0) {
        n = -n;
    }

    float rayLen = max(gPush.param0, 0.5);
    float intensity = max(gPush.param1, 0.0);
    float frame = gPush.param2;
    float nearPlane = gFrame.projection[2][3];

    const int kRays = 4;
    const int kSteps = 8;
    float3 giSum = 0.0.xxx;
    float hits = 0.0;

    [loop] for (int r = 0; r < kRays; ++r) {
        float2 seedBase = float2(p) + float2(float(r) * 19.7, frame * 7.3);
        float u1 = ssgiHash(seedBase);
        float u2 = ssgiHash(seedBase.yx + 31.4);
        float3 dir = ssgiCosineHemisphere(n, u1, u2);
        float jitter = ssgiHash(seedBase + 53.1);

        [loop] for (int s = 1; s <= kSteps; ++s) {
            float t = (float(s) - 0.5 + jitter * 0.5) / float(kSteps);
            float dist = t * t * rayLen;
            float3 q = pos + n * 0.04 + dir * dist;
            float4 clip = mul(gFrame.viewProjection, float4(q, 1.0));
            if (clip.w <= 1e-4) {
                break;
            }
            float2 qUv = clip.xy / clip.w * 0.5 + 0.5;
            if (any(qUv <= 0.0) || any(qUv >= 1.0)) {
                break;
            }
            float sceneD = gTextures[gPush.index0].SampleLevel(smp, qUv, 0.0).r;
            if (sceneD <= 0.0) {
                continue;
            }
            float rayDist = clip.w;
            float sceneDist = nearPlane / sceneD;
            float thickness = 0.25 + 0.05 * sceneDist;
            if (rayDist > sceneDist && rayDist - sceneDist < thickness) {
                float3 sampleHdr = min(gTextures[gPush.index1].SampleLevel(smp, qUv, 0.0).rgb, 16.0.xxx);
                float2 edge = smoothstep(0.0, 0.08, min(qUv, 1.0 - qUv));
                float fade = edge.x * edge.y * (1.0 - t * t);
                giSum += sampleHdr * fade;
                hits += fade;
                break;
            }
        }
    }

    float3 irradiance = (giSum / float(kRays)) * intensity;
    gSsgiOut[p] = float4(max(irradiance, 0.0.xxx), saturate(hits / float(kRays)));
}
