// 2D batched textured sprites and tilemap quads (XY plane, sorted by sortingLayer / orderInLayer / Z).
// Reuses ParticleVertex layout: float3 position, float2 uv, float4 color (linear HDR RGBA).
// gPush.index0 = bindless texture index (NO_TEXTURE = solid colour quad), gPush.index1 = sampler index.
#include "common.hlsli"

struct VSInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float4 color : COLOR0;
};

struct VSOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

VSOutput VSMain(VSInput input) {
    VSOutput o;
    o.position = toTarget(mul(gFrame.viewProjection, float4(input.position, 1.0)));
    o.uv = input.uv;
    o.color = input.color;
    return o;
}

#if defined(LUMORA_STAGE_FRAG)
float4 PSMain(VSOutput input) : SV_Target0 {
    float4 c = input.color;
    if (gPush.index0 != NO_TEXTURE) {
        c *= gTextures[gPush.index0].Sample(gSamplers[gPush.index1], input.uv);
    }
    if (c.a < 0.004) {
        discard;
    }
    return c;
}
#endif
