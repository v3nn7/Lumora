// GPU-driven particle billboard rendering (vertex-buffer-less, driven by DrawIndirectCommand).
// Reads sorted particle indices from gSortEntries and expands camera-facing quads on the GPU.
// Set 0: Lumora frame bindings (common.hlsli).
// Set 1: Particle draw resources (b0 = EmitterConstants, t1 = gParticles, t2 = gSortEntries).
// Set 2: Lumora bindless textures (placed after regular sets by NVRHI).
#define LUMORA_COMPUTE 1
#include "common.hlsli"

static const uint GPU_PARTICLE_FLAG_WORLD_SPACE = 1u;
static const uint GPU_PARTICLE_FLAG_ADDITIVE    = 8u;

struct GpuParticle {
    float3 position;
    float age;
    float3 velocity;
    float life;
};

struct GpuSortEntry {
    float depth;
    uint particleIndex;
};

struct GpuEmitterConstants {
    column_major float4x4 emitterWorld;
    float4 startColorIntensity;
    float4 endColorIntensity;
    float4 sizeLife;
    float4 motion;
    float4 physics;
    float4 cameraRight;
    float4 cameraUp;
    float4 cameraForward;
    uint4 counts;
};

[[vk::binding(0, 1)]] cbuffer EmitterCB DX_REGISTER_SPACE(b0, space1) { GpuEmitterConstants gEmitter; };
[[vk::binding(1, 1)]] StructuredBuffer<GpuParticle> gParticles DX_REGISTER_SPACE(t1, space1);
[[vk::binding(2, 1)]] StructuredBuffer<GpuSortEntry> gSortEntries DX_REGISTER_SPACE(t2, space1);

struct VSOutput {
    float4 position : SV_Position;
    float2 corner : TEXCOORD0;
    float4 color : COLOR0;
};

static const float2 kQuadCorners[6] = {
    float2(-1.0, -1.0), float2( 1.0, -1.0), float2( 1.0,  1.0),
    float2(-1.0, -1.0), float2( 1.0,  1.0), float2(-1.0,  1.0)
};

VSOutput VSMain(uint vertexId : SV_VertexID) {
    VSOutput o;
    const uint slot = vertexId / 6u;
    const uint cornerIdx = vertexId % 6u;
    const float2 corner = kQuadCorners[cornerIdx];
    o.corner = corner;

    const GpuSortEntry entry = gSortEntries[slot];
    if (entry.particleIndex >= gEmitter.counts.x) {
        o.position = float4(0.0, 0.0, 2.0, 1.0);
        o.color = float4(0.0, 0.0, 0.0, 0.0);
        return o;
    }

    const GpuParticle p = gParticles[entry.particleIndex];
    if (p.life <= 0.0 || p.age < 0.0 || p.age >= p.life) {
        o.position = float4(0.0, 0.0, 2.0, 1.0);
        o.color = float4(0.0, 0.0, 0.0, 0.0);
        return o;
    }

    const float t = saturate(p.age / p.life);
    const float halfSize = lerp(gEmitter.sizeLife.x, gEmitter.sizeLife.y, t) * 0.5;
    const float alpha = lerp(gEmitter.startColorIntensity.w, gEmitter.endColorIntensity.w, t);
    const float3 rgb = lerp(gEmitter.startColorIntensity.rgb, gEmitter.endColorIntensity.rgb, t);

    const uint flags = asuint(gEmitter.cameraForward.w);
    const bool worldSpace = (flags & GPU_PARTICLE_FLAG_WORLD_SPACE) != 0u;
    float3 center = worldSpace ? p.position : mul(gEmitter.emitterWorld, float4(p.position, 1.0)).xyz;
    float3 worldPos = center + gEmitter.cameraRight.xyz * (corner.x * halfSize) + gEmitter.cameraUp.xyz * (corner.y * halfSize);

    o.position = toTarget(mul(gFrame.viewProjection, float4(worldPos, 1.0)));
    o.color = float4(rgb, alpha);
    return o;
}

#if defined(LUMORA_STAGE_FRAG)
float4 PSMain(VSOutput input) : SV_Target0 {
    const float r2 = dot(input.corner, input.corner);
    float shape = saturate(1.0 - r2);
    shape *= shape;
    const float alpha = input.color.a * shape;
    if ((gPush.flags & 1u) != 0u) {
        return float4(input.color.rgb * alpha, 0.0);
    }
    return float4(input.color.rgb, alpha);
}
#endif
