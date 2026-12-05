// Projected PBR Decal shader (screen-space box projection from depth & normal buffers).
// Projects along the decal entity's local -Y axis inside [-0.5, +0.5]^3 with smooth box edge fade,
// receiver normal-angle fade, optional albedo & normal maps, and full PBR sun + ambient lighting.
//
// gPush: index0 = GpuObject index in gObjects (world = box matrix, normalMatrix = inverse box),
//        index1 = scene depth buffer (bindless), index2 = linear clamp sampler,
//        param0 = asfloat(surfaceNormal bindless index) when flags bit0 is set.
#include "lighting.hlsli"

struct VSInput {
    float3 position : POSITION;
};

struct PSInput {
    float4 position : SV_Position;
};

PSInput VSMain(VSInput input) {
    GpuObject obj = gObjects[gPush.index0];
    float4 worldPos = mul(obj.world, float4(input.position, 1.0));
    PSInput output;
    output.position = mul(gFrame.viewProjection, worldPos);
    return output;
}

float4 PSMain(PSInput input) : SV_Target {
    int2 vpSize = int2(gFrame.viewportSize.xy);
    int2 px = clamp(int2(input.position.xy), int2(0, 0), vpSize - 1);
    float2 screenUv = input.position.xy * gFrame.viewportSize.zw;

    float depth = gTextures[gPush.index1].Load(int3(px, 0)).r;
    if (depth <= 0.0) {
        discard;
    }

    float4 worldH = mul(gFrame.inverseViewProjection, float4(screenUv * 2.0 - 1.0, depth, 1.0));
    float3 worldPos = worldH.xyz / worldH.w;

    // Reconstruct geometric normal from depth derivatives before any discard/branching.
    float3 dpdx = ddx(worldPos);
    float3 dpdy = ddy(worldPos);
    float3 geoN = cross(dpdy, dpdx);
    float geoLen2 = dot(geoN, geoN);
    float3 receiverN = geoLen2 > 1e-12 ? geoN * rsqrt(geoLen2) : float3(0.0, 1.0, 0.0);
    if ((gPush.flags & 1u) != 0u) {
        float3 gN = gTextures[asuint(gPush.param0)].Load(int3(px, 0)).xyz;
        if (dot(gN, gN) > 0.25) {
            receiverN = normalize(gN);
        }
    }

    GpuObject obj = gObjects[gPush.index0];
    float3 localPos = mul(obj.normalMatrix, float4(worldPos, 1.0)).xyz;
    if (any(abs(localPos) > 0.5)) {
        discard;
    }

    // Smooth 3D projection box edge fade (X, Y depth, Z).
    float edgeFade = max(obj.emissiveRoughness.y, 1e-4);
    float3 distToEdge = 0.5 - abs(localPos);
    float3 boxMask = smoothstep(0.0, edgeFade, distToEdge);
    float mask = boxMask.x * boxMask.y * boxMask.z;

    // Receiver normal-angle fade (prevents ugly stretching on walls perpendicular to projection).
    float3 decalUp = normalize(mul((float3x3)obj.world, float3(0.0, 1.0, 0.0)));
    float angleFade = clamp(obj.emissiveRoughness.z, 0.0, 0.95);
    float align = abs(dot(receiverN, decalUp));
    mask *= smoothstep(angleFade, min(angleFade + 0.25, 0.999), align);

    float2 decalUv = localPos.xz + 0.5;
    float3 albedo = obj.baseColorMetallic.rgb;
    float opacity = obj.emissiveRoughness.x;
    float alpha = opacity * mask;

    uint smp = gPush.index2;
    if (obj.textures.x != NO_TEXTURE) {
        float4 tex = gTextures[obj.textures.x].Sample(gSamplers[smp], decalUv);
        albedo *= tex.rgb;
        alpha *= tex.a;
    }

    if (alpha < 0.002) {
        discard;
    }

    // Optional tangent-space normal map perturbation (bullet holes, cracks, relief).
    float3 N = receiverN;
    if (obj.textures.w != NO_TEXTURE) {
        float3 T = normalize(mul((float3x3)obj.world, float3(1.0, 0.0, 0.0)));
        float3 orthoT = T - receiverN * dot(receiverN, T);
        if (dot(orthoT, orthoT) > 1e-6) {
            T = normalize(orthoT);
            float3 B = cross(receiverN, T);
            float3 nSample = gTextures[obj.textures.w].Sample(gSamplers[smp], decalUv).xyz * 2.0 - 1.0;
            nSample.xy *= obj.surface.w;
            N = normalize(T * nSample.x + B * nSample.y + receiverN * max(nSample.z, 0.01));
        }
    }

    Surface s;
    s.position = worldPos;
    s.normal = N;
    s.geometricNormal = receiverN;
    s.view = normalize(gFrame.cameraPositionTime.xyz - worldPos);
    s.albedo = albedo;
    s.metallic = saturate(obj.baseColorMetallic.w);
    s.roughness = clamp(obj.emissiveRoughness.w, 0.04, 1.0);
    surfaceDefaults(s);

    float3 color = evaluateAmbient(s);
    if (gFrame.sunDirection.w > 0.0) {
        float3 L = normalize(gFrame.sunDirection.xyz);
        float3 sunRad = gFrame.sunColor.rgb * gFrame.sunDirection.w;
        color += evaluateLight(s, L, sunRad);
    }

    return float4(max(color, 0.0), saturate(alpha));
}
