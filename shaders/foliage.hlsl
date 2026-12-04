// Foliage & Grass shader: multi-frequency wind vertex animation (primary sway + leaf flutter)
// and physically inspired backlit subsurface translucency + alpha cutout.
// gPush: index0 = first object, index1 = shadow map, index2 = AO, flags = lighting flags.
#include "common.hlsli"

struct VSInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
};

struct VSOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    nointerpolation uint objectIndex : TEXCOORD3;
};

VSOutput VSMain(VSInput input, uint instance : SV_InstanceID) {
    const uint objectIndex = gPush.index0 + instance;
    GpuObject object = gObjects[objectIndex];
    float3 worldPos = mul(object.world, float4(input.position, 1.0)).xyz;

    // Wind weight increases with local height (roots stay anchored, tips sway freely).
    float time = gFrame.cameraPositionTime.w;
    float heightWeight = saturate(input.position.y + 0.5);
    float windStrength = max(length(gFrame.cloudWind.xy) * 0.015, 0.12);
    float2 windDir = length(gFrame.cloudWind.xy) > 1e-3 ? normalize(gFrame.cloudWind.xy) : float2(0.85, 0.52);

    // Primary trunk/stem sway + high-frequency leaf flutter.
    float phase = dot(worldPos.xz, windDir) * 0.65 + time * 1.85;
    float primarySway = sin(phase) * 0.6 + sin(phase * 1.7 + 1.3) * 0.4;
    float flutter = sin(dot(worldPos, float3(5.3, 3.7, 4.9)) + time * 7.5) * 0.18;

    float bend = heightWeight * heightWeight * windStrength;
    worldPos.xz += windDir * (primarySway * bend + flutter * heightWeight * windStrength * 0.35);
    worldPos.y -= abs(primarySway) * bend * 0.12;  // arc-length preservation

    VSOutput o;
    o.worldPosition = worldPos;
    o.position = toTarget(mul(gFrame.viewProjection, float4(worldPos, 1.0)));
    o.normal = normalize(mul((float3x3)object.normalMatrix, input.normal));
    o.uv = input.uv;
    o.objectIndex = objectIndex;
    return o;
}

#if defined(LUMORA_STAGE_FRAG)
#include "lighting.hlsli"
#include "shadows.hlsli"

float4 PSMain(VSOutput input, bool frontFace : SV_IsFrontFace) : SV_Target0 {
    GpuObject object = gObjects[input.objectIndex];
    float2 uv = float2(dot(float3(input.uv, 1.0), object.uvTransformU.xyz),
                       dot(float3(input.uv, 1.0), object.uvTransformV.xyz));

    float4 baseSample = float4(1.0, 1.0, 1.0, 1.0);
    if (object.textures.x != NO_TEXTURE) {
        baseSample = gTextures[object.textures.x].Sample(gSamplers[object.textures.w], uv);
    }
    float alpha = baseSample.a * object.surface.w;
    float cutoff = max(object.surface.x, 0.35);
    if (alpha < cutoff) {
        discard;
    }

    float3 n = normalize(input.normal) * (frontFace ? 1.0 : -1.0);
    float3 v = normalize(gFrame.cameraPositionTime.xyz - input.worldPosition);

    Surface s;
    s.position = input.worldPosition;
    s.normal = n;
    s.geometricNormal = n;
    s.view = v;
    s.albedo = baseSample.rgb * object.baseColorMetallic.rgb;
    s.metallic = 0.0;
    s.roughness = clamp(object.emissiveRoughness.w, 0.25, 0.95);
    surfaceDefaults(s);

    float3 specularWeight;
    float3 color = evaluateAmbient(s, specularWeight, false, 0.0.xxx);

    float3 dpdx = ddx(s.position);
    float3 dpdy = ddy(s.position);
    uint lightCount = min(gFrame.counts.x, (uint)MAX_LIGHTS);
    for (uint i = 0u; i < lightCount; ++i) {
        GpuLight light = gFrame.lights[i];
        float3 L = -light.directionType.xyz;
        float3 radiance = light.colorIntensity.rgb * light.colorIntensity.w;
        if (i == gFrame.counts.y) {
            radiance *= sunShadow(s.position, n, L, dpdx, dpdy);
        }
        color += evaluateLight(s, L, radiance);

        // Backlit subsurface translucency: sunlight transmitting through thin leaves/grass.
        float3 backDir = normalize(L + n * 0.45);
        float backScatter = pow(saturate(dot(v, -backDir)), 3.0);
        float wrapDiffuse = saturate((-dot(n, L) + 0.35) / 1.35);
        float3 translucencyTint = s.albedo * float3(1.15, 1.25, 0.65);
        color += translucencyTint * radiance * (backScatter * 0.55 + wrapDiffuse * 0.22);
    }

    color += object.emissiveRoughness.rgb;
    return float4(max(color, 0.0.xxx), 1.0);
}
#endif
