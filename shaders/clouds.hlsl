// Half-resolution Volumetric Clouds compute shader with temporal reprojection,
// dual-lobe Henyey-Greenstein silver lining, and multi-scattering approximation.
// gPush:
//   index0 = scene depth (bindless, for occlusion behind geometry)
//   index1 = previous frame clouds (bindless, or NO_TEXTURE on reset)
//   index2 = linear clamp sampler
//   flags  = bit0: history valid
//   param0 = frameIndex (asfloat)
//   param1 = temporal blend factor (e.g. 0.9)
// Output (set 1, u0): RGBA16_FLOAT (rgb = scattered radiance, a = transmittance).
#define LUMORA_COMPUTE 1
#include "common.hlsli"

[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture2D<float4> gCloudsOut DX_REGISTER_SPACE(u0, space1);

float hash13(float3 p) {
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float valueNoise3(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash13(i);
    float n100 = hash13(i + float3(1, 0, 0));
    float n010 = hash13(i + float3(0, 1, 0));
    float n110 = hash13(i + float3(1, 1, 0));
    float n001 = hash13(i + float3(0, 0, 1));
    float n101 = hash13(i + float3(1, 0, 1));
    float n011 = hash13(i + float3(0, 1, 1));
    float n111 = hash13(i + float3(1, 1, 1));
    return lerp(lerp(lerp(n000, n100, f.x), lerp(n010, n110, f.x), f.y),
                lerp(lerp(n001, n101, f.x), lerp(n011, n111, f.x), f.y), f.z);
}

float cloudFbm(float3 p, int octaves) {
    float sum = 0.0;
    float amp = 0.5;
    float norm = 0.0;
    [loop] for (int i = 0; i < octaves; ++i) {
        sum += valueNoise3(p) * amp;
        norm += amp;
        p = p * 2.03 + float3(17.1, 31.7, 13.3);
        amp *= 0.5;
    }
    return sum / max(norm, 1e-4);
}

float sampleCloudDensity(float3 p, int octaves) {
    float bottom = gFrame.clouds.y;
    float thickness = max(gFrame.clouds.z, 1.0);
    float h = (p.y - bottom) / thickness;
    if (h <= 0.0 || h >= 1.0) {
        return 0.0;
    }
    // Cumulus vertical profile: flat base, rounded billowy tops.
    float heightProfile = saturate(h * 5.0) * saturate((1.0 - h) * 2.4);
    float3 wind = float3(gFrame.cloudWind.x, 0.0, gFrame.cloudWind.y);
    float3 q = (p + wind) / 1500.0;
    float base = cloudFbm(q, min(octaves, 3)) * heightProfile;
    float coverage = saturate(gFrame.clouds.x);
    float d = saturate((base - (1.0 - coverage) * 0.68) / max(0.16 + coverage * 0.22, 1e-3));
    if (octaves > 2 && d > 0.0) {
        // High-frequency erosion at cloud borders for wispy edges.
        float detail = cloudFbm(q * 5.2 + float3(0.0, gFrame.cameraPositionTime.w * 0.003, 0.0), 2);
        d = saturate(d - detail * (1.0 - d) * 0.78);
    }
    return d * gFrame.clouds.w * 0.013;
}

float henyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint2 outSize;
    gCloudsOut.GetDimensions(outSize.x, outSize.y);
    int2 p = int2(id.xy);
    if (any(p >= int2(outSize))) {
        return;
    }

    float2 uv = (float2(p) + 0.5) / float2(outSize);
    float sceneDepth = gTextures[gPush.index0].SampleLevel(gSamplers[gPush.index2], uv, 0.0).r;
    if (sceneDepth > 1e-6 || gFrame.clouds.x <= 0.001) {
        gCloudsOut[p] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float3 dir = viewRay(uv);
    float3 camera = gFrame.cameraPositionTime.xyz;
    float bottom = gFrame.clouds.y;
    float top = bottom + max(gFrame.clouds.z, 1.0);
    if (dir.y <= 0.01 || camera.y >= top) {
        gCloudsOut[p] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float t0 = max(0.0, (bottom - camera.y) / dir.y);
    float t1 = min((top - camera.y) / dir.y, t0 + 14000.0);
    const int kSteps = 32;
    float stepLen = (t1 - t0) / float(kSteps);

    float frame = gPush.param0;
    float jitter = frac(52.9829189 * frac(dot(float2(p) + frame * 5.588238, float2(0.06711056, 0.00583715))));

    float3 sunDir = normalize(gFrame.sunDirection.xyz);
    float3 sunColor = gFrame.sunDirection.w > 0.0 ? gFrame.sunColor.rgb : 0.0.xxx;
    float cosTheta = dot(dir, sunDir);
    // Dual-lobe HG + silver lining forward peak.
    float phase = (lerp(henyeyGreenstein(cosTheta, -0.22), henyeyGreenstein(cosTheta, 0.68), 0.72) +
                   0.35 * henyeyGreenstein(cosTheta, 0.88)) * (4.0 * PI);
    float3 ambient = (gFrame.skyZenith.rgb + gFrame.skyHorizon.rgb) * 0.58 + sunColor * 0.05;

    float3 scattered = 0.0.xxx;
    float transmittance = 1.0;

    [loop] for (int i = 0; i < kSteps && transmittance > 0.02; ++i) {
        float t = t0 + (float(i) + jitter) * stepLen;
        float3 pos = camera + dir * t;
        float density = sampleCloudDensity(pos, 4);
        if (density <= 0.0) {
            continue;
        }
        float lightOpticalDepth = 0.0;
        [unroll] for (int j = 1; j <= 4; ++j) {
            float stepDist = float(j * j) * 42.0;
            lightOpticalDepth += sampleCloudDensity(pos + sunDir * stepDist, 2) * float(2 * j - 1) * 42.0;
        }
        // Multi-scattering approximation (Wrenninge 2013) + beer-powder silver lining.
        float ms = exp(-lightOpticalDepth) + 0.5 * exp(-lightOpticalDepth * 0.25) + 0.25 * exp(-lightOpticalDepth * 0.0625);
        float powder = 1.0 - exp(-density * 280.0);
        float h = saturate((pos.y - bottom) / max(gFrame.clouds.z, 1.0));
        float3 light = sunColor * ms * phase * lerp(1.0, powder, 0.45) * 0.28 + ambient * lerp(0.32, 1.0, h);

        float sliceT = exp(-density * stepLen);
        scattered += transmittance * light * (1.0 - sliceT);
        transmittance *= sliceT;
    }

    float horizonFade = exp(-t0 / 26000.0);
    float4 current = float4(scattered * horizonFade, lerp(1.0, transmittance, horizonFade));

    // Temporal reprojection using the previous frame's viewProjection on the cloud dome.
    if ((gPush.flags & 1u) != 0u && gPush.index1 != NO_TEXTURE) {
        float3 farPos = camera + dir * max(t0, 4000.0);
        float4 prevClip = mul(gFrame.previousViewProjection, float4(farPos, 1.0));
        if (prevClip.w > 1e-4) {
            float2 prevUv = prevClip.xy / prevClip.w * 0.5 + 0.5;
            if (all(prevUv > 0.0) && all(prevUv < 1.0)) {
                float4 hist = gTextures[gPush.index1].SampleLevel(gSamplers[gPush.index2], prevUv, 0.0);
                float blend = clamp(gPush.param1, 0.0, 0.95);
                current = lerp(current, hist, blend);
            }
        }
    }

    gCloudsOut[p] = current;
}
