// 2D batched textured sprites and tilemap quads (XY plane, sorted by sortingLayer / orderInLayer / Z).
// Supports 2D tangent-space normal maps, 2D Point/Spot/Ambient lighting, and soft 2D shadows
// cast by ShadowCaster2DComponent & solid TilemapComponent tiles.
// Reuses ParticleVertex layout: float3 position, float2 uv, float4 color (linear HDR RGBA).
// gPush.index0 = bindless albedo texture (NO_TEXTURE = solid colour quad)
// gPush.index1 = sampler index
// gPush.index2 = bindless 2D normal map texture (NO_TEXTURE = flat (0,0,1))
// gPush.flags  = bit 0: 2D lighting active | bits 1..7: light2dCount | bits 8..15: segCount | bits 16..31: normalStrength*256
#include "common.hlsli"

struct VSInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float4 color : COLOR0;
};

struct VSOutput {
    float4 position : SV_Position;
    float3 worldPos : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float4 color : COLOR0;
};

VSOutput VSMain(VSInput input) {
    VSOutput o;
    o.position = toTarget(mul(gFrame.viewProjection, float4(input.position, 1.0)));
    o.worldPos = input.position;
    o.uv = input.uv;
    o.color = input.color;
    return o;
}

#if defined(LUMORA_STAGE_FRAG)

float4 fetchShadowSeg2D(uint segBase, uint idx) {
    GpuLight pack = gPointLights[segBase + (idx >> 2u)];
    uint lane = idx & 3u;
    if (lane == 0u) return pack.positionRange;
    if (lane == 1u) return pack.colorIntensity;
    if (lane == 2u) return pack.directionType;
    return pack.spot;
}

/// Soft 2D shadow occlusion for ray from fragXY to lightXY against segment (a -> b).
/// Returns visibility in [0, 1] (0 = fully occluded, 1 = fully lit).
float segmentShadow2D(float2 fragXY, float2 lightXY, float2 a, float2 b, float softness) {
    float2 r = lightXY - fragXY;
    float2 s = b - a;
    float rxs = r.x * s.y - r.y * s.x;
    if (abs(rxs) < 1e-6) return 1.0;

    float2 qmp = a - fragXY;
    float t = (qmp.x * s.y - qmp.y * s.x) / rxs;  // along ray [0..1]
    float u = (qmp.x * r.y - qmp.y * r.x) / rxs;  // along segment [0..1]

    // Ignore intersections behind the fragment or past the light (or right at the receiver surface).
    if (t <= 0.015 || t >= 0.995) return 1.0;

    float segLen = max(length(s), 1e-4);
    float penumbra = max(softness * t, 0.002) / segLen;
    // Smooth penumbra falloff past segment endpoints u in [0, 1].
    float inside = smoothstep(-penumbra, penumbra, u) * smoothstep(1.0 + penumbra, 1.0 - penumbra, u);
    return 1.0 - inside;
}

float4 PSMain(VSOutput input) : SV_Target0 {
    float4 c = input.color;
    if (gPush.index0 != NO_TEXTURE) {
        c *= gTextures[gPush.index0].Sample(gSamplers[gPush.index1], input.uv);
    }
    if (c.a < 0.004) {
        discard;
    }

    if ((gPush.flags & 1u) != 0u) {
        const uint lightCount = (gPush.flags >> 1u) & 0x7Fu;
        const uint segCount = (gPush.flags >> 8u) & 0xFFu;
        const float normalStrength = float((gPush.flags >> 16u) & 0xFFFFu) / 256.0;

        float3 N = float3(0.0, 0.0, 1.0);
        if (gPush.index2 != NO_TEXTURE) {
            float3 nm = gTextures[gPush.index2].Sample(gSamplers[gPush.index1], input.uv).xyz * 2.0 - 1.0;
            nm.xy *= normalStrength;
            N = normalize(float3(nm.x, nm.y, max(nm.z, 0.05)));
        }

        const uint base = gFrame.lightGrid.w;
        const uint segBase = base + 1u + lightCount;
        float3 totalLight = gPointLights[base].colorIntensity.rgb;  // global 2D ambient

        const float2 fragXY = input.worldPos.xy;
        for (uint i = 0u; i < lightCount; ++i) {
            GpuLight l = gPointLights[base + 1u + i];
            float2 lightXY = l.positionRange.xy;
            float lightZ = l.positionRange.z;
            float radius = l.positionRange.w;
            float2 delta = lightXY - fragXY;
            float dist = length(delta);
            if (dist >= radius) continue;

            float falloff = l.directionType.z;
            float atten = pow(saturate(1.0 - dist / radius), falloff);

            // Spot light cone attenuation
            if (l.directionType.w > 0.5) {
                float2 toFrag = dist > 1e-4 ? (-delta / dist) : float2(1.0, 0.0);
                float cosAngle = dot(toFrag, normalize(l.directionType.xy));
                atten *= smoothstep(l.spot.x, l.spot.y, cosAngle);
            }
            if (atten <= 0.0005) continue;

            // Soft 2D shadow occlusion
            float shadowVis = 1.0;
            if (l.spot.z > 0.5 && segCount > 0u) {
                float softness = l.spot.w;
                for (uint s = 0u; s < segCount; ++s) {
                    float4 seg = fetchShadowSeg2D(segBase, s);
                    shadowVis = min(shadowVis, segmentShadow2D(fragXY, lightXY, seg.xy, seg.zw, softness));
                    if (shadowVis <= 0.001) break;
                }
            }

            float3 L = normalize(float3(delta.x, delta.y, lightZ));
            float ndotl = saturate(dot(N, L));
            totalLight += l.colorIntensity.rgb * (l.colorIntensity.w * atten * shadowVis * ndotl);
        }

        c.rgb *= totalLight;
    }

    return c;
}
#endif
