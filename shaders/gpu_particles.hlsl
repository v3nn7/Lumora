// GPU Compute Particle System: parallel emission, physics integration, screen-space depth-buffer
// collision with surface normal estimation, GPU bitonic depth sorting, and indirect draw generation.
//
// Set 0: Lumora frame bindings (common.hlsli: gFrame, gSamplers).
// Set 1: Emitter resources (b0 = EmitterConstants, u1 = particles, u2 = sortEntries,
//        u3 = counters [0=aliveCount, 1=emittedCount], u4 = drawIndirectArgs).
// Set 2: Lumora bindless textures (gTextures[], used to sample the reversed-Z depth buffer).
#define LUMORA_COMPUTE 1
#include "common.hlsli"

static const uint GPU_PARTICLE_FLAG_WORLD_SPACE     = 1u;
static const uint GPU_PARTICLE_FLAG_DEPTH_COLLISION = 2u;
static const uint GPU_PARTICLE_FLAG_SORT_DEPTH      = 4u;
static const uint GPU_PARTICLE_FLAG_ADDITIVE        = 8u;

struct GpuParticle {
    float3 position;
    float age;       // < 0 or >= life => dead slot
    float3 velocity;
    float life;      // <= 0 => dead slot
};

struct GpuSortEntry {
    float depth;         // camera-forward distance; -1e30 for dead slots
    uint particleIndex;  // index into gParticles (0xFFFFFFFF for dead)
};

struct DrawIndirectCommand {
    uint vertexCount;
    uint instanceCount;
    uint startVertexLocation;
    uint startInstanceLocation;
};

struct GpuEmitterConstants {
    column_major float4x4 emitterWorld;
    float4 startColorIntensity;  // rgb linear startColor * intensity, w startAlpha
    float4 endColorIntensity;    // rgb linear endColor * intensity, w endAlpha
    float4 sizeLife;             // x startSize, y endSize, z lifetime, w lifetimeVariation
    float4 motion;               // x speed, y speedVariation, z spreadRad, w shapeSize
    float4 physics;              // x gravity (-9.81 * g), y drag, z bounce, w dt
    float4 cameraRight;          // xyz right, w depthTexIndex (asfloat)
    float4 cameraUp;             // xyz up, w shapeKind (asfloat)
    float4 cameraForward;        // xyz forward, w flags (asfloat)
    uint4 counts;                // x capacity, y sortCapacity, z emitCount, w frameSeed
};

[[vk::binding(0, 1)]] cbuffer EmitterCB DX_REGISTER_SPACE(b0, space1) { GpuEmitterConstants gEmitter; };
[[vk::binding(1, 1)]] RWStructuredBuffer<GpuParticle> gParticles DX_REGISTER_SPACE(u1, space1);
[[vk::binding(2, 1)]] RWStructuredBuffer<GpuSortEntry> gSortEntries DX_REGISTER_SPACE(u2, space1);
[[vk::binding(3, 1)]] RWStructuredBuffer<uint> gCounters DX_REGISTER_SPACE(u3, space1);
[[vk::binding(4, 1)]] RWStructuredBuffer<DrawIndirectCommand> gDrawArgs DX_REGISTER_SPACE(u4, space1);

uint pcgHash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float rand01(inout uint rng) {
    rng = pcgHash(rng);
    return float(rng & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

float vary(float val, float frac, inout uint rng) {
    return val * (1.0 + frac * (rand01(rng) * 2.0 - 1.0));
}

float3 coneDirection(float spreadRad, inout uint rng) {
    float cosMax = cos(clamp(spreadRad, 0.0, PI));
    float z = 1.0 - rand01(rng) * (1.0 - cosMax);
    float phi = rand01(rng) * (2.0 * PI);
    float r = sqrt(max(0.0, 1.0 - z * z));
    return float3(r * cos(phi), z, r * sin(phi));
}

float3 shapeOffset(uint shapeKind, float shapeSize, inout uint rng) {
    if (shapeKind == 1u) {  // Sphere
        float3 d = coneDirection(PI, rng);
        return d * (shapeSize * pow(rand01(rng), 1.0 / 3.0));
    }
    if (shapeKind == 2u) {  // Box
        return (float3(rand01(rng), rand01(rng), rand01(rng)) * 2.0 - 1.0) * shapeSize;
    }
    return float3(0.0, 0.0, 0.0);
}

float3 reconstructWorld(float2 uv, float depth) {
    float2 ndc = uv * 2.0 - 1.0;
    float4 world = mul(gFrame.inverseViewProjection, float4(ndc, depth, 1.0));
    return world.xyz / max(abs(world.w), 1e-6) * (world.w < 0.0 ? -1.0 : 1.0);
}

[numthreads(64, 1, 1)]
void CSSimulate(uint3 tid : SV_DispatchThreadID) {
    const uint idx = tid.x;
    const uint capacity = gEmitter.counts.x;
    const uint sortCapacity = gEmitter.counts.y;
    if (idx >= sortCapacity) {
        return;
    }

    const uint flags = asuint(gEmitter.cameraForward.w);
    const bool sortDepth = (flags & GPU_PARTICLE_FLAG_SORT_DEPTH) != 0u;
    if (idx >= capacity) {
        if (sortDepth) {
            GpuSortEntry deadEntry;
            deadEntry.depth = -1e30;
            deadEntry.particleIndex = 0xFFFFFFFFu;
            gSortEntries[idx] = deadEntry;
        }
        return;
    }

    GpuParticle p = gParticles[idx];
    const float dt = gEmitter.physics.w;
    bool alive = (p.life > 0.0) && (p.age >= 0.0) && (p.age < p.life);
    const bool worldSpace = (flags & GPU_PARTICLE_FLAG_WORLD_SPACE) != 0u;

    if (alive) {
        p.age += dt;
        if (p.age >= p.life) {
            alive = false;
            p.life = 0.0;
            p.age = -1.0;
        }
    }

    // Reuse dead slots for new emissions in the same dispatch.
    if (!alive && gEmitter.counts.z > 0u) {
        uint ticket = 0u;
        InterlockedAdd(gCounters[1], 1u, ticket);
        if (ticket < gEmitter.counts.z) {
            uint rng = pcgHash(idx ^ (gEmitter.counts.w * 2654435761u) ^ (ticket * 97531u));
            const uint shapeKind = asuint(gEmitter.cameraUp.w);
            float3 local = shapeOffset(shapeKind, gEmitter.motion.w, rng);
            float3 dir = coneDirection(gEmitter.motion.z, rng);
            float spd = max(0.0, vary(gEmitter.motion.x, gEmitter.motion.y, rng));
            float3x3 basis = (float3x3)gEmitter.emitterWorld;
            float3 origin = mul(gEmitter.emitterWorld, float4(0.0, 0.0, 0.0, 1.0)).xyz;
            if (worldSpace) {
                p.position = origin + mul(basis, local);
                float3 axis = mul(basis, dir);
                float len = length(axis);
                p.velocity = (len > 1e-6 ? axis / len : float3(0.0, 1.0, 0.0)) * spd;
            } else {
                p.position = local;
                p.velocity = dir * spd;
            }
            p.life = max(0.01, vary(gEmitter.sizeLife.z, gEmitter.sizeLife.w, rng));
            float head = rand01(rng) * dt;
            p.age = head;
            p.position += p.velocity * head;
            alive = true;
        }
    }

    if (alive) {
        // Gravity + exponential drag integration.
        float3 gravity = float3(0.0, gEmitter.physics.x, 0.0);
        float damping = exp(-max(gEmitter.physics.y, 0.0) * dt);
        p.velocity = (p.velocity + gravity * dt) * damping;
        float3 nextPos = p.position + p.velocity * dt;

        // Screen-space reversed-Z depth buffer collision (world-space particles).
        const uint depthTex = asuint(gEmitter.cameraRight.w);
        if (worldSpace && (flags & GPU_PARTICLE_FLAG_DEPTH_COLLISION) != 0u && depthTex != NO_TEXTURE) {
            float4 clip = mul(gFrame.viewProjection, float4(nextPos, 1.0));
            if (clip.w > 0.05) {
                float3 ndc = clip.xyz / clip.w;
                float2 uv = ndc.xy * 0.5 + 0.5;
                if (uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0 && ndc.z > 0.0 && ndc.z < 1.0) {
                    int2 dim = int2(gFrame.viewportSize.xy);
                    int2 px = clamp(int2(uv * gFrame.viewportSize.xy), int2(0, 0), max(dim - 1, int2(0, 0)));
                    float sceneDepth = gTextures[depthTex].Load(int3(px, 0)).r;
                    // Reversed-Z: larger depth is closer to camera. Collide if particle passed behind surface
                    // within a thin surface thickness slab (avoids colliding behind distant foreground pillars).
                    if (sceneDepth > 1e-5 && ndc.z < sceneDepth) {
                        float3 surfWorld = reconstructWorld(uv, sceneDepth);
                        float distBehind = length(nextPos - surfWorld);
                        if (distBehind < 0.75) {
                            // Estimate world-space surface normal via neighboring depth samples.
                            int2 pxR = min(px + int2(1, 0), max(dim - 1, int2(0, 0)));
                            int2 pxU = min(px + int2(0, 1), max(dim - 1, int2(0, 0)));
                            float dR = gTextures[depthTex].Load(int3(pxR, 0)).r;
                            float dU = gTextures[depthTex].Load(int3(pxU, 0)).r;
                            float3 pR = reconstructWorld((float2(pxR) + 0.5) * gFrame.viewportSize.zw, dR);
                            float3 pU = reconstructWorld((float2(pxU) + 0.5) * gFrame.viewportSize.zw, dU);
                            float3 n = cross(pU - surfWorld, pR - surfWorld);
                            float nLen = length(n);
                            float3 normal = nLen > 1e-6 ? n / nLen : float3(0.0, 1.0, 0.0);
                            if (dot(normal, gFrame.cameraPositionTime.xyz - surfWorld) < 0.0) {
                                normal = -normal;
                            }
                            float vn = dot(p.velocity, normal);
                            if (vn < 0.0) {
                                float bounce = saturate(gEmitter.physics.z);
                                float3 vNormal = normal * vn;
                                float3 vTangent = p.velocity - vNormal;
                                p.velocity = vTangent * 0.85 - vNormal * bounce;
                                nextPos = surfWorld + normal * 0.03;
                            }
                        }
                    }
                }
            }
        }
        p.position = nextPos;
    }

    gParticles[idx] = p;

    if (alive) {
        float3 worldPos = worldSpace ? p.position : mul(gEmitter.emitterWorld, float4(p.position, 1.0)).xyz;
        float viewDepth = dot(worldPos - gFrame.cameraPositionTime.xyz, gEmitter.cameraForward.xyz);
        uint aliveSlot = 0u;
        InterlockedAdd(gCounters[0], 1u, aliveSlot);
        GpuSortEntry entry;
        entry.depth = viewDepth;
        entry.particleIndex = idx;
        if (sortDepth) {
            gSortEntries[idx] = entry;
        } else {
            gSortEntries[aliveSlot] = entry;
        }
    } else if (sortDepth) {
        GpuSortEntry deadEntry;
        deadEntry.depth = -1e30;
        deadEntry.particleIndex = 0xFFFFFFFFu;
        gSortEntries[idx] = deadEntry;
    }
}

// GPU Bitonic Sort: sorts gSortEntries[0 .. sortCapacity-1] in descending order of depth
// (far-to-near), placing all alive particles at [0 .. aliveCount-1].
// gPush.index0 = sub-step j (distance between compared elements), gPush.index1 = stage k.
[numthreads(64, 1, 1)]
void CSBitonicSort(uint3 tid : SV_DispatchThreadID) {
    const uint i = tid.x;
    const uint n = gEmitter.counts.y;
    const uint j = gPush.index0;
    const uint k = gPush.index1;
    if (i >= n) {
        return;
    }
    const uint ixj = i ^ j;
    if (ixj > i && ixj < n) {
        GpuSortEntry a = gSortEntries[i];
        GpuSortEntry b = gSortEntries[ixj];
        // Descending order for primary direction ((i & k) == 0): larger depth (farther) first.
        bool descending = ((i & k) == 0u);
        bool swapNeeded = descending ? (a.depth < b.depth) : (a.depth > b.depth);
        if (swapNeeded) {
            gSortEntries[i] = b;
            gSortEntries[ixj] = a;
        }
    }
}

// Writes the indirect draw command from gCounters[0] (aliveCount) with zero CPU readback.
[numthreads(1, 1, 1)]
void CSFinalize(uint3 tid : SV_DispatchThreadID) {
    if (tid.x > 0u) return;
    const uint alive = min(gCounters[0], gEmitter.counts.x);
    DrawIndirectCommand cmd;
    cmd.vertexCount = alive * 6u;
    cmd.instanceCount = 1u;
    cmd.startVertexLocation = 0u;
    cmd.startInstanceLocation = 0u;
    gDrawArgs[0] = cmd;
}
