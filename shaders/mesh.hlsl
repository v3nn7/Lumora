#include "lighting.hlsli"
#include "material_graph.hlsli"

struct VSInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
    [[vk::location(3)]] float4 tangent : TANGENT;
#if defined(LUMORA_SKINNED)
    [[vk::location(4)]] uint4 joints : BLENDINDICES;
    [[vk::location(5)]] float4 weights : BLENDWEIGHT;
#endif
#if defined(LUMORA_SKINNED)
    [[vk::location(6)]] float2 uv1 : UVSET;  // second UV set (after the skin stream)
#else
    [[vk::location(4)]] float2 uv1 : UVSET;  // second UV set
#endif
};

struct VSOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 tangent : TEXCOORD3;  // world-space tangent, w = bitangent sign
    nointerpolation uint objectIndex : TEXCOORD4;
    float2 uv1 : TEXCOORD5;      // second UV set (maps flagged in the object's uv1Maps)
};

// Instanced draws: copies of one mesh are consecutive objects starting at gPush.index0.
VSOutput VSMain(VSInput input, uint instance : SV_InstanceID) {
    const uint objectIndex = gPush.index0 + instance;
    GpuObject object = gObjects[objectIndex];
    float3 position = input.position;
    float3 normal = input.normal;
    float3 tangent = input.tangent.xyz;
#if defined(LUMORA_SKINNED)
    // Joint matrices bring the vertex from bind pose into the mesh node's space.
    float4x4 skin = skinMatrix(input.joints, input.weights, (uint)object.flags.z);
    position = mul(skin, float4(position, 1.0)).xyz;
    normal = mul((float3x3)skin, normal);
    tangent = mul((float3x3)skin, tangent);
#endif
    float4 world = mul(object.world, float4(position, 1.0));
    world.xyz += graphWorldOffset(object, position, world.xyz);  // material graph (wind); same in every pass
    VSOutput o;
    o.position = toTarget(mul(gFrame.viewProjection, world));
    o.worldPosition = world.xyz;
    o.normal = mul((float3x3)object.normalMatrix, normal);
    o.uv = materialUv(object, input.uv);
    o.uv1 = input.uv1;
    o.tangent = float4(mul((float3x3)object.world, tangent), input.tangent.w);
    o.objectIndex = objectIndex;
    return o;
}

/// Antialiased line mask for a world-space grid with the given cell size (1 on a line).
float gridMask(float2 coord, float cell) {
    float2 c = coord / cell;
    float2 width = max(fwidth(c), 1e-5.xx);
    float2 g = abs(frac(c - 0.5) - 0.5) / width;
    float onLine = 1.0 - saturate(min(g.x, g.y) / 1.2);
    // Fade out once cells approach pixel size to avoid moire.
    return onLine * saturate(1.0 - max(width.x, width.y) * 3.0);
}

/// Procedural prototyping patterns, projected along the dominant normal axis (world metres).
float surfacePattern(float3 p, float3 n, uint pattern) {
    if (pattern == 0u || pattern == 3u) {
        return 1.0;  // (3 = terrain: coloured in terrainAlbedo)
    }
    float3 an = abs(n);
    float2 coord = (an.y >= an.x && an.y >= an.z) ? p.xz : (an.x >= an.z ? p.zy : p.xy);
    if (pattern == 1u) {
        float minor = gridMask(coord, 1.0);
        float major = gridMask(coord, 10.0);
        return 1.0 - 0.16 * minor - 0.28 * major;
    }
    float2 cell = floor(coord);
    float parity = abs(fmod(cell.x + cell.y, 2.0));
    return lerp(0.72, 1.0, parity);
}

float terrainHash(float2 p) {
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float terrainNoise(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(terrainHash(i), terrainHash(i + float2(1, 0)), f.x),
                lerp(terrainHash(i + float2(0, 1)), terrainHash(i + float2(1, 1)), f.x), f.y);
}

/// Precision-safe 2D hash in [0, 1]^2 (avoids sin() banding at large coordinates).
float2 mudHash2(float2 p) {
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}

/// Quintic-interpolated value noise (C2 continuous: smooth analytic/finite-diff normals, zero 2x2 blocks).
float mudNoise(float2 p) {
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float a = mudHash2(i).x;
    float b = mudHash2(i + float2(1.0, 0.0)).x;
    float c = mudHash2(i + float2(0.0, 1.0)).x;
    float d = mudHash2(i + float2(1.0, 1.0)).x;
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

/// Rotated 5-octave FBM for organic clay/mud smears.
float mudFbm(float2 p) {
    const float2x2 rot = float2x2(0.80, -0.60, 0.60, 0.80);
    float v = 0.0;
    float amp = 0.5;
    [unroll] for (int i = 0; i < 5; ++i) {
        v += amp * mudNoise(p);
        p = mul(rot, p) * 2.04 + float2(13.7, 7.1);
        amp *= 0.5;
    }
    return v;
}

/// Ridged multifractal for smeared clay folds, troughs and dried ridges.
float mudRidged(float2 p) {
    const float2x2 rot = float2x2(0.80, -0.60, 0.60, 0.80);
    float v = 0.0;
    float amp = 0.55;
    [unroll] for (int i = 0; i < 4; ++i) {
        float n = 1.0 - abs(mudNoise(p) * 2.0 - 1.0);
        v += amp * n * n;
        p = mul(rot, p) * 2.13 + float2(5.3, 19.1);
        amp *= 0.48;
    }
    return v;
}

/// Cellular clump field: x = raised mud clump height, y = crevice edge distance.
float2 mudClumps(float2 p) {
    float2 n = floor(p);
    float2 f = frac(p);
    float f1 = 8.0;
    float f2 = 8.0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            float2 g = float2((float)i, (float)j);
            float2 o = mudHash2(n + g);
            float2 r = g + o - f;
            float d = dot(r, r);
            if (d < f1) {
                f2 = f1;
                f1 = d;
            } else if (d < f2) {
                f2 = d;
            }
        }
    }
    float d1 = sqrt(f1);
    float d2 = sqrt(f2);
    float clump = saturate(1.0 - d1 * 1.12);
    float edge = saturate((d2 - d1) * 1.85);
    return float2(clump * clump, edge);
}

/// Evaluates realistic procedural clay/mud splatter at UV p.
/// Returns float4(height, wetness, cavityAO, splashField).
float4 evaluateMudSample(float2 p) {
    // Domain warp gives directional clay smears and ragged splash streaks.
    float2 q = float2(mudFbm(p * 1.35 + float2(1.7, 9.2)),
                      mudFbm(p * 1.35 + float2(8.3, 2.8)));
    float2 warped = p * 2.15 + (q - 0.5) * 2.1;

    float smears = mudRidged(warped * 1.45);
    float baseClay = mudFbm(warped * 0.95);
    float2 clumps = mudClumps(warped * 3.1 + q * 1.15);
    float fineGrit = mudNoise(warped * 11.5) * 0.55 + mudNoise(warped * 23.0) * 0.45;

    // Detailed clay surface relief inside each mud splash.
    float height = saturate(baseClay * 0.35 + smears * 0.34 + clumps.x * 0.23 + fineGrit * 0.14);

    // Wet puddles settle in low depressions and broad pockets.
    float wetPocket = mudFbm(p * 0.9 + float2(21.4, -6.8));
    float wetness = smoothstep(0.55, 0.28, height) * smoothstep(0.36, 0.68, wetPocket);

    // Cavity ambient occlusion in crevices between smeared ridges and clumps.
    float cavity = saturate(0.38 + 0.62 * smoothstep(0.14, 0.72, height) * lerp(0.70, 1.0, clumps.y));

    // Organic mud splatter mask: irregular splash blotches + scattered fine droplets around them.
    // Stays patchy so the underlying model remains clearly visible rather than fully covered.
    float2 splashWarp = float2(mudFbm(p * 0.9 + float2(4.1, -3.7)),
                               mudFbm(p * 0.9 + float2(-6.2, 5.4)));
    float blotch = mudFbm(p * 1.15 + (splashWarp - 0.5) * 2.4);
    float streaks = mudRidged(p * 1.6 + (splashWarp - 0.5) * 1.8);
    float droplets = mudClumps(p * 3.8 + (splashWarp - 0.5) * 1.5).x;
    float fineDrops = mudClumps(p * 7.5 + q * 1.1).x;
    float splashField = saturate(max(blotch * 0.78 + streaks * 0.22,
                                     max(droplets * 0.92, fineDrops * 0.78)));

    return float4(height, wetness, cavity, splashField);
}

/// Terrain: grass on flat ground, rock (packed in flags.z as sqrt-encoded RGB8) on slopes, or
/// 4-layer splatmap (R=grass, G=rock, B=sand in emissiveRoughness.rgb, A=snow in sheen.rgb) when
/// a splatmap texture is bound in textures.z.
#if defined(LUMORA_STAGE_FRAG)
// Implicit-LOD sampling is fragment-only; glslang mis-compiles it when merely present in the
// vertex stage, so fragment code is compiled only for that stage.
float4 sampleMaterial(uint textureIndex, float2 uv) {
    return gTextures[textureIndex].Sample(gSamplers[gFrame.counts.z], uv);
}

/// Triplanar rock strata detail for steep terrain cliffs (avoids UV stretching on vertical walls).
float triplanarCliffDetail(float3 pos, float3 normal) {
    float3 w = pow(abs(normal), 4.0.xxx);
    w /= max(w.x + w.y + w.z, 1e-4);
    float strataX = terrainNoise(float2(pos.z * 0.35, pos.y * 1.45)) * 0.65 + terrainNoise(pos.zy * 2.2) * 0.35;
    float strataZ = terrainNoise(float2(pos.x * 0.35, pos.y * 1.45)) * 0.65 + terrainNoise(pos.xy * 2.2) * 0.35;
    float top = terrainNoise(pos.xz * 0.45) * 0.6 + terrainNoise(pos.xz * 2.0) * 0.4;
    return strataX * w.x + top * w.y + strataZ * w.z;
}

float3 terrainAlbedo(float3 grass, float packedRock, float3 sand, float3 snow, uint splatTex, float2 splatUv,
                     float3 position, float3 normal) {
    uint packed = (uint)packedRock;
    float3 rock = float3(packed & 255u, (packed >> 8) & 255u, (packed >> 16) & 255u) / 255.0;
    rock *= rock;
    float variation = terrainNoise(position.xz * 0.08) * 0.6 + terrainNoise(position.xz * 0.5) * 0.4;
    float cliffDetail = triplanarCliffDetail(position, normal);
    float slope = 1.0 - saturate(normal.y);
    float3 g = grass * lerp(0.82, 1.15, variation);
    float3 r = rock * lerp(0.76, 1.18, lerp(variation, cliffDetail, saturate(slope * 2.2)));
    if (splatTex != NO_TEXTURE) {
        float4 splat = sampleMaterial(splatTex, saturate(splatUv));
        splat.rgb = sqrt(max(splat.rgb, 0.0.xxx));  // sRGB-encoded RGB weights back to linear blend weights
        // Height-based texture blending: sharp crevice transitions (sand/snow settle into rock cracks).
        float4 layerHeights = float4(
            0.35 + variation * 0.45,
            0.40 + cliffDetail * 0.55,
            0.25 + terrainNoise(position.xz * 1.1) * 0.35,
            0.50 + terrainNoise(position.xz * 0.35) * 0.35);
        float4 h = splat + layerHeights * step(0.001, splat) * 0.35;
        float maxH = max(max(h.r, h.g), max(h.b, h.a)) - 0.18;
        float4 bw = max(h - maxH, 0.0.xxxx);
        float sum = max(bw.r + bw.g + bw.b + bw.a, 1e-4);
        bw /= sum;
        float3 sa = sand * lerp(0.88, 1.10, variation);
        float3 sn = snow * lerp(0.92, 1.06, variation);
        return g * bw.r + r * bw.g + sa * bw.b + sn * bw.a;
    }
    float rocky = smoothstep(0.20, 0.36, slope + (cliffDetail - 0.5) * 0.16);
    return lerp(g, r, rocky);
}
#endif

#include "shadows.hlsli"

#if defined(LUMORA_STAGE_FRAG)

/// Radiance arriving through a transmissive surface: the scene behind, where the refracted ray
/// leaves a volume of the material's thickness (thin walls: straight through), blurred by the
/// roughness and absorbed along the way (Beer-Lambert towards the attenuation colour).
float3 transmittedLight(Surface s, GpuObject object, float ior) {
    float thickness = object.transmission.z;
    float3 refracted = refract(-s.view, s.normal, 1.0 / max(ior, 1.0));
    if (dot(refracted, refracted) < 1e-6) {
        refracted = -s.view;
    }
    float3 exitPoint = s.position + normalize(refracted) * thickness;
    float4 clip = mul(gFrame.viewProjection, float4(exitPoint, 1.0));
    float2 uv = clip.xy / max(clip.w, 1e-4) * 0.5 + 0.5;  // NDC y points down the image here
    Texture2D scene = gTextures[asuint(gPush.param3)];
    SamplerState clampSampler = gSamplers[gPush.index2];
    // Rough glass: a small disk of taps, wider with roughness (the copy has no mip chain).
    float radius = s.roughness * s.roughness * 0.04;
    float3 sum = scene.SampleLevel(clampSampler, uv, 0.0).rgb;
    float weight = 1.0;
    if (radius > 1e-4) {
        static const float2 kTaps[6] = {float2(1.0, 0.0), float2(0.5, 0.866), float2(-0.5, 0.866), float2(-1.0, 0.0),
                                        float2(-0.5, -0.866), float2(0.5, -0.866)};
        float2 aspect = float2(gFrame.viewportSize.y * gFrame.viewportSize.z, 1.0);  // height / width
        for (int i = 0; i < 6; ++i) {
            sum += scene.SampleLevel(clampSampler, uv + kTaps[i] * radius * aspect, 0.0).rgb;
            weight += 1.0;
        }
    }
    float3 transmitted = sum / weight;
    float distance = object.transmission.w;
    if (distance > 0.0 && thickness > 0.0) {
        transmitted *= pow(max(object.attenuation.rgb, 1e-4.xxx), thickness / distance);
    }
    return transmitted;
}

#if defined(LUMORA_REFLECTIONS)
// The opaque pass for screen-space reflections also writes what they need per pixel.
struct PSOutput {
    float4 color : SV_Target0;
    float4 normalRoughness : SV_Target1;  // world shading normal, perceptual roughness
    float4 specular : SV_Target2;         // weight of the environment's specular (see evaluateAmbient)
#if defined(LUMORA_RESTIR)
    float4 albedoMetallic : SV_Target3;   // linear surface albedo (rgb) * (1 - transmission), metallic (a)
#endif
};
PSOutput PSMain(VSOutput input, bool frontFace : SV_IsFrontFace) {
#else
float4 PSMain(VSOutput input, bool frontFace : SV_IsFrontFace) : SV_Target0 {
#endif
    GpuObject object = gObjects[input.objectIndex];
    // LOD blending: the pixels the other level draws (as in the depth prepass), discarded at the
    // end so this quad's derivatives stay valid until then.
    const bool lodHidden = lodDitheredOut(object, input.position.xy);
    const uint uv1Maps = asuint(object.attenuation.w);
    // Each map's UV set: bit 0 base colour, 1 metallic-roughness, 2 emissive, 3 normal, 4 occlusion.
    const float2 baseUv = (uv1Maps & 1u) != 0u ? input.uv1 : input.uv;
    const float2 mrUv = (uv1Maps & 2u) != 0u ? input.uv1 : input.uv;
    const float2 emissiveUv = (uv1Maps & 4u) != 0u ? input.uv1 : input.uv;
    const float2 normalUv = (uv1Maps & 8u) != 0u ? input.uv1 : input.uv;
    const float2 occlusionUv = (uv1Maps & 16u) != 0u ? input.uv1 : input.uv;
    // Screen-space derivatives must be taken in uniform control flow (used by shadow filtering).
    float3 dpdx = ddx(input.worldPosition);
    float3 dpdy = ddy(input.worldPosition);
    Surface s;
    s.position = input.worldPosition;
    float faceSign = frontFace ? 1.0 : -1.0;
    float3 geometricNormal = normalize(input.normal) * faceSign;
    s.normal = geometricNormal;
    // A material graph computes the surface (gGraph) instead of the object's factors and maps.
    const bool graphMaterial = object.graph.x != NO_TEXTURE;
    if (graphMaterial) {
        GraphInputs g;
        g.uv0 = input.uv;
        g.uv1 = input.uv1;
        g.worldPosition = input.worldPosition;
        g.localPosition = 0.0;
        g.normal = geometricNormal;
        g.view = normalize(gFrame.cameraPositionTime.xyz - input.worldPosition);
        runMaterialGraph(object, object.graph.x, object.graph.y, g);
    }
    if (graphMaterial || object.textures.w != NO_TEXTURE) {
        // Tangent-space normal map (glTF convention: +Y up in the texture, bitangent sign in w).
        float3 n = geometricNormal;
        float3 t = input.tangent.xyz - n * dot(n, input.tangent.xyz);
        if (dot(t, t) > 1e-10) {
            t = normalize(t);
            float3 b = cross(n, t) * input.tangent.w * faceSign;
            // x and y from the map (BC5 keeps only those), z rebuilt: the normal has unit length.
            float3 m;
            if (graphMaterial) {
                m = normalize(gGraph[GRAPH_NORMAL].xyz + float3(0.0, 0.0, 1e-6));
            } else {
                m.xy = sampleMaterial(object.textures.w, normalUv).xy * 2.0 - 1.0;
                m.z = sqrt(saturate(1.0 - dot(m.xy, m.xy)));
                m.xy *= object.surface.w;  // glTF normalTexture.scale
            }
            s.normal = normalize(t * m.x + b * m.y + n * m.z);
        }
    }
    s.geometricNormal = geometricNormal;
    s.view = normalize(gFrame.cameraPositionTime.xyz - input.worldPosition);
    float3 albedo = graphMaterial ? gGraph[GRAPH_BASE_COLOR].rgb : object.baseColorMetallic.rgb;
    const bool isTerrain = ((uint)object.flags.y == 3u);
    if (isTerrain) {
        albedo = terrainAlbedo(albedo, object.flags.z, object.emissiveRoughness.rgb, object.sheen.rgb,
                               object.textures.z, input.uv1, input.worldPosition, geometricNormal);
    }
    // See-through (surface.y bit 1): surface.x is the opacity, which the map's alpha scales.
    const bool seeThrough = ((uint)object.surface.y & 2u) != 0u;
    float alpha = seeThrough ? object.surface.x : 1.0;
    if (graphMaterial) {
        const float opacity = gGraph[GRAPH_OPACITY].x;
        if (seeThrough) {
            alpha *= saturate(opacity);
        } else if (opacity < object.surface.x) {
            discard;  // cut out, as in the depth prepass
        }
    } else if (object.textures.x != NO_TEXTURE) {
        float4 base = sampleMaterial(object.textures.x, baseUv);  // sRGB view: sampled in linear
        albedo *= base.rgb;
        if (seeThrough) {
            alpha *= base.a;
        } else if (base.a < object.surface.x) {
            discard;  // cut out (leaves, fences): the depth prepass cut the same hole
        }
    }
    s.albedo = albedo * surfacePattern(input.worldPosition, geometricNormal, (uint)object.flags.y);
    s.metallic = saturate(graphMaterial ? gGraph[GRAPH_METALLIC].x : object.baseColorMetallic.w);
    s.roughness = graphMaterial ? gGraph[GRAPH_ROUGHNESS].x : object.emissiveRoughness.w;
    if (!graphMaterial && object.textures.y != NO_TEXTURE) {
        float4 mr = sampleMaterial(object.textures.y, mrUv);  // glTF: G = roughness, B = metallic
        s.roughness *= mr.g;
        s.metallic *= mr.b;
    }
    // Surface dirt / grime / blood / mud overlay: raises roughness, suppresses metallic sheen,
    // adds realistic clay/mud micro-relief, wet puddles and cavity darkening without 2x2 quad aliasing.
    float dirtMask = 0.0;
    float dirtAo = 1.0;
    const float dirtAmount = saturate(object.dirtParams.x);
    const float dirtTiling = max(object.dirtParams.z, 0.01);
    const float2 dirtUv = baseUv * dirtTiling;
    // Screen-space UV footprint computed in uniform control flow for mip-stable bump step size.
    const float dirtUvFootprint = length(fwidth(dirtUv));
    if (dirtAmount > 0.001) {
        const float dirtRoughness = clamp(object.dirtParams.y, 0.02, 1.0);
        const uint dirtTex = asuint(object.dirtParams.w);
        float3 dirtAlbedo = object.dirtColor.rgb;
        float rawMask = 0.0;
        float mudRough = dirtRoughness;
        float2 bumpGrad = 0.0.xx;
        float bumpStrength = 0.0;

        if (dirtTex != NO_TEXTURE) {
            float4 dt = sampleMaterial(dirtTex, dirtUv);
            dirtAlbedo *= dt.rgb;
            // Use alpha if the texture has transparency (e.g. blood/mud decals); otherwise luminance contrast.
            float texMask = dt.a < 0.99 ? dt.a : saturate(1.0 - dot(dt.rgb, float3(0.299, 0.587, 0.114)) + 0.35);
            rawMask = smoothstep(1.0 - dirtAmount * 1.15, 1.0 - dirtAmount * 0.25 + 0.05, texMask) * dirtAmount;
            // Smooth per-pixel finite difference in UV space (replaces blocky 2x2 ddx/ddy).
            float eps = max(dirtUvFootprint * 0.5, 0.002);
            float4 dtU = sampleMaterial(dirtTex, dirtUv + float2(eps, 0.0));
            float4 dtV = sampleMaterial(dirtTex, dirtUv + float2(0.0, eps));
            float h0 = dt.a < 0.99 ? dt.a : dot(dt.rgb, float3(0.299, 0.587, 0.114));
            float hU = dtU.a < 0.99 ? dtU.a : dot(dtU.rgb, float3(0.299, 0.587, 0.114));
            float hV = dtV.a < 0.99 ? dtV.a : dot(dtV.rgb, float3(0.299, 0.587, 0.114));
            bumpGrad = float2(hU - h0, hV - h0) / eps;
            bumpStrength = 0.04;
        } else {
            // Procedural realistic clay/mud splatter: irregular splash blotches & droplets with
            // crisp raised mud edges so the underlying model stays clearly visible between splashes.
            float2 mudCoord = dirtUv * 2.0;
            float4 mud = evaluateMudSample(mudCoord);
            float height = mud.x;
            float wetness = mud.y;
            float cavity = mud.z;
            float splashField = mud.w;

            // Threshold moves from sparse droplets (low dirtAmount) to heavy splatter (high dirtAmount)
            // while keeping crisp organic edges and leaving clean gaps on the model.
            float threshold = lerp(0.84, 0.34, dirtAmount);
            float edgeWidth = 0.055;
            rawMask = smoothstep(threshold - edgeWidth, threshold + edgeWidth, splashField);

            // Multi-tone clay palette derived from dirtColor: dry warm ridges vs dark wet hollows.
            float3 dryRidge = dirtAlbedo * float3(1.42, 1.32, 1.18);
            float3 midClay = dirtAlbedo * float3(0.92, 0.88, 0.84);
            float3 wetHollow = dirtAlbedo * float3(0.32, 0.28, 0.25);
            float3 mudColor = lerp(midClay, dryRidge, smoothstep(0.34, 0.86, height));
            mudColor = lerp(mudColor, wetHollow, wetness * 0.85);
            mudColor *= lerp(0.58, 1.0, cavity);
            dirtAlbedo = mudColor;

            // Dry clumps stay matte; wet puddles drop roughness for realistic specular sheen.
            float dryRough = saturate(dirtRoughness + 0.08);
            float wetRough = min(dirtRoughness, 0.24);
            mudRough = lerp(dryRough, wetRough, wetness);
            dirtAo = lerp(1.0, cavity, saturate(rawMask) * 0.85);

            // Per-pixel combined height (raised mud thickness + internal clay micro-relief), zero 2x2 blocks.
            float eps = clamp(dirtUvFootprint * 1.1, 0.0025, 0.04);
            float4 mudU = evaluateMudSample(mudCoord + float2(eps, 0.0));
            float4 mudV = evaluateMudSample(mudCoord + float2(0.0, eps));
            float maskU = smoothstep(threshold - edgeWidth, threshold + edgeWidth, mudU.w);
            float maskV = smoothstep(threshold - edgeWidth, threshold + edgeWidth, mudV.w);
            float h0 = height * rawMask + rawMask * 0.35;
            float hU = mudU.x * maskU + maskU * 0.35;
            float hV = mudV.x * maskV + maskV * 0.35;
            bumpGrad = float2(hU - h0, hV - h0) / eps;
            bumpStrength = 0.095;
        }

        dirtMask = saturate(rawMask);
        s.albedo = lerp(s.albedo, dirtAlbedo, dirtMask);
        s.metallic = lerp(s.metallic, 0.0, dirtMask);
        s.roughness = lerp(s.roughness, mudRough, dirtMask);

        if (bumpStrength > 0.0 && dirtMask > 0.001) {
            float3 n = s.normal;
            float3 tDir = input.tangent.xyz - n * dot(n, input.tangent.xyz);
            if (dot(tDir, tDir) > 1e-10) {
                tDir = normalize(tDir);
            } else {
                float3 upRef = abs(n.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
                tDir = normalize(cross(upRef, n));
            }
            float3 bDir = cross(n, tDir) * (input.tangent.w != 0.0 ? input.tangent.w * faceSign : 1.0);
            float3 mudNormal = normalize(n - (tDir * bumpGrad.x + bDir * bumpGrad.y) * bumpStrength);
            s.normal = normalize(lerp(n, mudNormal, dirtMask));
        }
    }
    // Derivatives in uniform control flow: the normal-map branch above depends only on the draw.
    s.roughness = antialiasedRoughness(clamp(s.roughness, 0.02, 1.0), ddx(s.normal), ddy(s.normal));
    // Material extensions: index of refraction and specular tint (F0), clear coat, sheen, transmission.
    surfaceDefaults(s);
    float iorRatio = (object.uvTransformU.w - 1.0) / max(object.uvTransformU.w + 1.0, 1e-4);
    s.specularF0 = min(iorRatio * iorRatio * object.specularClearcoat.rgb, 1.0.xxx) * object.uvTransformV.w;
    s.clearcoat = saturate(object.specularClearcoat.w) * (1.0 - dirtMask * 0.9);
    s.clearcoatRoughness = saturate(object.transmission.y);
    s.sheenColor = isTerrain ? 0.0.xxx : max(object.sheen.rgb, 0.0.xxx);
    s.sheenRoughness = saturate(object.sheen.w);
    // Transmission (surface.y bit 2): drawn with the see-through surfaces, over a copy of the scene.
    const bool transmissive = ((uint)object.surface.y & 4u) != 0u;
    s.transmission = transmissive ? saturate(object.transmission.x) * (1.0 - s.metallic) : 0.0;
    if (gFrame.cloudWind.z > 1e-4) {
        applyWetnessAndPuddles(s, gFrame.cloudWind.z, gFrame.cameraPositionTime.w);
    }

    float3 specularWeight;
    bool hasSdfGi = (gPush.flags & 64u) != 0u && gFrame.volumeCount.z != 0u && gFrame.volumeCount.y != NO_TEXTURE;
    float3 sdfIrradianceOverPi = 0.0.xxx;
    if (hasSdfGi) {
        sdfIrradianceOverPi = max(gTextures[gFrame.volumeCount.y].SampleLevel(gSamplers[0], input.position.xy * gFrame.viewportSize.zw, 0.0).rgb, 0.0.xxx) / PI;
    }
    float3 color = evaluateAmbient(s, specularWeight, hasSdfGi, sdfIrradianceOverPi);
    float occlusion = dirtAo;
    if (graphMaterial) {
        occlusion *= saturate(gGraph[GRAPH_OCCLUSION].x);
    } else if (asuint(object.surface.z) != NO_TEXTURE) {
        occlusion *= sampleMaterial(asuint(object.surface.z), occlusionUv).r;  // baked ambient occlusion (glTF: red)
    }
    if ((gPush.flags & 4u) != 0u) {
        // Screen-space ambient occlusion (index2) darkens light from the sky in creases.
        occlusion *= gTextures[gPush.index2].Load(int3(int2(input.position.xy), 0)).r;
    }
    color *= occlusion;
    uint lightCount = min(gFrame.counts.x, (uint)MAX_LIGHTS);
    for (uint i = 0; i < lightCount; ++i) {  // directional lights
        GpuLight light = gFrame.lights[i];
        float3 radiance = light.colorIntensity.rgb * light.colorIntensity.w;
        if (i == gFrame.counts.y) {
            radiance *= sunShadow(s.position, geometricNormal, -light.directionType.xyz, dpdx, dpdy);
            if ((gPush.flags & 8u) != 0u) {
                // Screen-space contact shadows (param3, half-res bilinear): what the shadow map is too coarse for.
                radiance *= gTextures[asuint(gPush.param3)].SampleLevel(gSamplers[0], input.position.xy * gFrame.viewportSize.zw, 0.0).r;
            }
        }
        color += evaluateLight(s, -light.directionType.xyz, radiance);
    }
    if (gFrame.lightGrid.w > 0u && (gPush.flags & 32u) == 0u) {
        // Point lights binned into this pixel's screen tile.
        uint2 tile = min(uint2(input.position.xy) / gFrame.lightGrid.z, gFrame.lightGrid.xy - 1u);
        uint t = tile.y * gFrame.lightGrid.x + tile.x;
        uint first = gLightGrid[t * 2u];
        uint count = gLightGrid[t * 2u + 1u];
        for (uint k = 0; k < count; ++k) {
            GpuLight light = gPointLights[gLightGrid[first + k]];
            float3 toLight = light.positionRange.xyz - s.position;
            float distance = length(toLight);
            float attenuation = pointAttenuation(distance, light.positionRange.w);
            if ((int)light.directionType.w == LIGHT_SPOT) {
                // Cone: full inside the inner angle, fading to nothing at the outer one.
                float cosAngle = dot(-toLight / max(distance, 1e-4), light.directionType.xyz);
                attenuation *= smoothstep(light.spot.x, light.spot.y, cosAngle);
            }
            if (attenuation > 0.0) {
                float3 radiance = light.colorIntensity.rgb * light.colorIntensity.w * attenuation;
                radiance *= localShadow(light, s.position, geometricNormal, distance);
                color += evaluateLight(s, toLight / max(distance, 1e-4), radiance);
            }
        }
    }
    if (transmissive && (gPush.flags & 16u) != 0u) {
        // Light from behind, refracted through the surface (the scene copied before the
        // see-through pass, param3; clamp sampler index2), tinted by the base colour and the volume.
        float NdotV = max(dot(s.normal, s.view), 1e-4);
        float3 F = fresnelSchlickRoughness(NdotV, s.specularF0, s.roughness);
        color += transmittedLight(s, object, object.uvTransformU.w) * s.albedo * (1.0 - F) * s.transmission;
        alpha = 1.0;
    }
    float3 emissive = isTerrain ? 0.0.xxx : (graphMaterial ? max(gGraph[GRAPH_EMISSIVE].rgb, 0.0.xxx) : object.emissiveRoughness.rgb);
    if (!graphMaterial && !isTerrain && object.textures.z != NO_TEXTURE) {
        emissive *= sampleMaterial(object.textures.z, emissiveUv).rgb;
    }
    color += emissive;
    if ((gPush.flags & 2u) != 0u && gFrame.counts.y != 0xFFFFFFFFu) {
        // Debug view: red, green, blue, yellow = cascade 0..3, darker towards the blend band.
        static const float3 kCascadeTint[SHADOW_CASCADES] = {float3(1.0, 0.25, 0.25), float3(0.25, 1.0, 0.25),
                                                             float3(0.3, 0.45, 1.0), float3(1.0, 1.0, 0.25)};
        float edge;
        uint cascade;
        if (gFrame.shadowParams.x > 1.5) {  // (not ?: : both sides would run)
            cascade = vsmFirstLevel(s.position) % SHADOW_CASCADES;
            edge = 0.0;
        } else {
            cascade = selectCascade(s.position, edge);
        }
        if (cascade < SHADOW_CASCADES) {
            color *= kCascadeTint[cascade] * (edge > 0.8 ? 0.6 : 1.0);
        }
    }
    color = applyFog(color, s.position);

    if (object.flags.x > 0.5) {
        // Selection highlight: warm rim plus a faint tint.
        float rim = pow(1.0 - saturate(dot(s.normal, s.view)), 3.0);
        color = lerp(color, color * 0.85 + float3(1.0, 0.55, 0.1) * 0.15, 0.5) + float3(1.0, 0.45, 0.05) * rim * 2.0;
    }
    if (lodHidden) {
        discard;
    }
#if defined(LUMORA_REFLECTIONS)
    PSOutput o;
    o.color = float4(color, 1.0);
    o.normalRoughness = float4(s.normal, s.roughness);
    o.specular = float4(specularWeight * occlusion, 1.0);
#if defined(LUMORA_RESTIR)
    o.albedoMetallic = float4(s.albedo * (1.0 - s.transmission), s.metallic);
#endif
    return o;
#else
    return float4(color, saturate(alpha));
#endif
}
#endif
