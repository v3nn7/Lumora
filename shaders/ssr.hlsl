// Screen-space reflections (compute). For each opaque pixel the reflected ray is marched
// through the depth buffer in screen space (perspective-correct, so the steps are even in
// pixels); where it finds the scene, the lit colour there replaces the environment's specular
// that the opaque pass added. Misses, rough surfaces and rays leaving the screen fade back to
// the environment, so nothing pops.
//
//  - With temporal anti-aliasing (flags bit0) each frame reflects a different GGX direction of
//    the lobe and starts the march at a different offset; TAA turns that into glossy, smooth
//    reflections. Without it the ray is the mirror direction.
//  - The march takes 40 even steps between the surface and the screen edge (or `maxDistance`)
//    and tests the end,
//    then 6 bisection steps around the first crossing. A crossing counts when the ray is behind
//    the depth buffer by less than a thickness that grows with distance.
//
//  - Two passes. CSTrace marches one ray per pixel and stores what it saw and how much to trust
//    it. CSResolve then shares rays between neighbouring pixels of the same surface (more for
//    rougher ones, weighted against bright outliers) and puts the result into the colour.
//
// gPush: index0 = lit HDR colour, index1 = depth, index2 = normal + roughness (bindless),
//        param1 = maximum distance (m) (CSResolve: asfloat(specular weight index)),
//        param0 = CSResolve: asfloat(traced rays index), param2 = roughness where reflections
//        have faded out, param3 = frame number, flags bit0 = jitter (temporal).
// Output (set 1, u0): CSTrace: reflected radiance + confidence; CSResolve: the HDR colour with
// reflections.
#define LUMORA_COMPUTE 1
#include "lighting.hlsli"

[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture2D<float4> gOut DX_REGISTER_SPACE(u0, space1);

static const int kSteps = 64;
static const int kRefine = 8;

float interleavedGradientNoise(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }

/// Heitz (2018) GGX Visible Normal Distribution Function (VNDF) importance sampling.
/// Produces physically accurate, low-variance glossy reflections without grazing-angle dark halos.
float3 sampleGGXVNDF(float3 Ve, float alpha, float2 u) {
    float3 Vh = normalize(float3(alpha * Ve.x, alpha * Ve.y, max(Ve.z, 1e-4)));
    float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
    float3 T1 = lensq > 0.0 ? float3(-Vh.y, Vh.x, 0.0) * rsqrt(lensq) : float3(1.0, 0.0, 0.0);
    float3 T2 = cross(Vh, T1);
    float r = sqrt(saturate(u.x));
    float phi = 2.0 * PI * u.y;
    float t1 = r * cos(phi);
    float t2 = r * sin(phi);
    float s = 0.5 * (1.0 + Vh.z);
    t2 = (1.0 - s) * sqrt(saturate(1.0 - t1 * t1)) + s * t2;
    float3 Nh = t1 * T1 + t2 * T2 + sqrt(saturate(1.0 - t1 * t1 - t2 * t2)) * Vh;
    return normalize(float3(alpha * Nh.x, alpha * Nh.y, max(0.0, Nh.z)));
}

/// Reverse-Z infinite projection: depth = near / view depth.
float viewDepth(float depth, float near) { return depth > 0.0 ? near / depth : 1e9; }

[numthreads(8, 8, 1)]
void CSTrace(uint3 id : SV_DispatchThreadID) {
    uint2 traceSize;
    gOut.GetDimensions(traceSize.x, traceSize.y);
    const int2 p = int2(id.xy);
    if (any(p >= int2(traceSize))) {
        return;
    }
    const int2 size = int2(gFrame.viewportSize.xy);
    const float2 uv = (float2(p) + 0.5) / float2(traceSize);
    const int2 fullP = clamp(int2(uv * gFrame.viewportSize.xy), int2(0, 0), size - 1);
    Texture2D colorTex = gTextures[gPush.index0];
    Texture2D depthTex = gTextures[gPush.index1];
    Texture2D normalTex = gTextures[gPush.index2];
    const float depth = depthTex.Load(int3(fullP, 0)).r;
    const float4 normalRoughness = normalTex.Load(int3(fullP, 0));
    const float roughness = normalRoughness.w;
    const float fadeRoughness = gPush.param2;
    if (depth <= 0.0 || roughness >= fadeRoughness || dot(normalRoughness.xyz, normalRoughness.xyz) < 0.25) {
        gOut[p] = 0.0;  // sky, rough, or not an opaque surface
        return;
    }
    const float2 fullUv = (float2(fullP) + 0.5) * gFrame.viewportSize.zw;
    const float3 N = normalize(normalRoughness.xyz);
    const float2 ndc = fullUv * 2.0 - 1.0;  // match exact full-res texel centre of depth & normal
    float4 w = mul(gFrame.inverseViewProjection, float4(ndc, depth, 1.0));
    const float3 position = w.xyz / w.w;
    const float3 camera = gFrame.cameraPositionTime.xyz;
    const float3 V = normalize(camera - position);

    // Direction: the mirror, or (temporal) a GGX sample of the lobe, its long tail trimmed.
    const bool jitter = (gPush.flags & 1u) != 0u;
    const float frame = gPush.param3;
    float3 R = reflect(-V, N);
    // Dead-on camera-facing reflections have cameraFade == 0 anyway; skip the 64-step march.
    if (!jitter && dot(R, V) >= 0.995) {
        gOut[p] = 0.0;
        return;
    }
    float startOffset = 0.5;
    if (jitter && roughness > 0.04) {
        float2 xi = float2(interleavedGradientNoise(float2(p) + frame * 5.588238),
                           interleavedGradientNoise(float2(p.yx) + frame * 7.137921 + 13.0));
        // Trim the high-variance GGX tail so stochastic rays stay coherent (eliminates salt-and-pepper grain).
        xi.x *= 0.45;
        float traceRoughness = min(roughness, 0.42);
        float alpha = traceRoughness * traceRoughness;
        float3 up = abs(N.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
        float3 t = normalize(cross(up, N));
        float3 b = cross(N, t);
        float3 Ve = float3(dot(V, t), dot(V, b), max(dot(V, N), 1e-4));
        float3 Hlocal = sampleGGXVNDF(Ve, alpha, xi);
        float3 H = normalize(t * Hlocal.x + b * Hlocal.y + N * Hlocal.z);
        float3 sampled = reflect(-V, H);
        if (dot(sampled, N) > 0.0) {
            R = sampled;
        }
        startOffset = interleavedGradientNoise(float2(p) * 1.37 + frame * 3.1);
    } else if (jitter) {
        startOffset = interleavedGradientNoise(float2(p) * 1.37 + frame * 3.1);
    }

    // The ray in clip space, from just off the surface to `maxDistance` (clipped at the near plane).
    // Scale bias with camera distance so close-ups do not jump dozens of pixels off contact seams.
    const float camDist = distance(camera, position);
    const float3 origin = position + N * (0.003 + 0.0035 * camDist);
    const float near = max(gFrame.depthOfField.w, 1e-4);
    float4 c0 = mul(gFrame.viewProjection, float4(origin, 1.0));
    float4 c1 = mul(gFrame.viewProjection, float4(origin + R * gPush.param1, 1.0));
    if (c0.w <= near) {
        gOut[p] = 0.0;
        return;
    }
    if (c1.w < near * 1.01) {
        float tClip = (c0.w - near * 1.01) / max(c0.w - c1.w, 1e-6);
        c1 = lerp(c0, c1, saturate(tClip));
    }
    const float2 s0 = c0.xy / c0.w;
    float2 s1 = c1.xy / c1.w;
    const float k0 = 1.0 / c0.w;
    float k1 = 1.0 / c1.w;
    // Stop at the screen edge: shorten the segment so its end lies inside.
    float clipScale = 1.0;
    {
        float2 delta = s1 - s0;
        if (s1.x > 1.0 && delta.x > 1e-6) clipScale = min(clipScale, (1.0 - s0.x) / delta.x);
        if (s1.x < -1.0 && delta.x < -1e-6) clipScale = min(clipScale, (-1.0 - s0.x) / delta.x);
        if (s1.y > 1.0 && delta.y > 1e-6) clipScale = min(clipScale, (1.0 - s0.y) / delta.y);
        if (s1.y < -1.0 && delta.y < -1e-6) clipScale = min(clipScale, (-1.0 - s0.y) / delta.y);
        clipScale = saturate(clipScale);
        s1 = s0 + delta * clipScale;
        k1 = lerp(k0, k1, clipScale);
    }

    const float2 p0Px = (s0 * 0.5 + 0.5) * gFrame.viewportSize.xy;
    const float2 p1Px = (s1 * 0.5 + 0.5) * gFrame.viewportSize.xy;
    const float rayPixels = length(p1Px - p0Px);
    if (rayPixels < 1.5) {
        gOut[p] = 0.0;
        return;
    }
    // Leave the originating pixel before testing depth so close-up surfaces never self-intersect.
    const float minT = min(1.5 / rayPixels, 0.25);

    float hitT = -1.0;
    float previousT = minT;
    float prevRayDepth = 1.0 / lerp(k0, k1, minT);
    bool prevInFront = true;
    [loop] for (int i = 0; i <= kSteps; ++i) {
        float t = lerp(minT, 1.0, min((float(i) + startOffset) / float(kSteps), 1.0));
        float2 s = lerp(s0, s1, t);
        float rayDepth = 1.0 / lerp(k0, k1, t);
        int2 q = clamp(int2((s * 0.5 + 0.5) * gFrame.viewportSize.xy), int2(0, 0), size - 1);
        float rawDepth = depthTex.Load(int3(q, 0)).r;
        float sceneDepth = viewDepth(rawDepth, near);
        float stepDepth = abs(rayDepth - prevRayDepth);
        // Balanced world-space thickness + foreground occluder rejection: a ray moving deeper than
        // its origin (rayDepth > c0.w) cannot legally hit an object closer than c0.w, preventing
        // foreground silhouettes from stretching into giant cones across background reflections.
        float thickness = 0.28 + 0.03 * sceneDepth + min(stepDepth * 1.5, 0.35 + 0.05 * sceneDepth);
        float depthDiff = rayDepth - sceneDepth;
        bool awayFromOrigin = dot(float2(q - fullP), float2(q - fullP)) >= 2.25;
        bool notForegroundOccluder = !(rayDepth > c0.w && sceneDepth < c0.w - 0.06);
        if (rawDepth > 0.0 && awayFromOrigin && prevInFront && notForegroundOccluder && depthDiff > 0.0 && depthDiff < thickness) {
            hitT = t;
            break;
        }
        // Only allow a crossing from in front of the depth buffer (prevents false hits while
        // emerging from behind a closer foreground object).
        prevInFront = (rawDepth <= 0.0) || (rayDepth <= sceneDepth);
        previousT = t;
        prevRayDepth = rayDepth;
    }
    float4 result = 0.0;
    if (hitT >= 0.0) {
        // Bisection between the last step in front and the first behind.
        float lo = previousT, hi = hitT;
        [unroll] for (int j = 0; j < kRefine; ++j) {
            float mid = 0.5 * (lo + hi);
            float2 s = lerp(s0, s1, mid);
            int2 q = clamp(int2((s * 0.5 + 0.5) * gFrame.viewportSize.xy), int2(0, 0), size - 1);
            float rayDepth = 1.0 / lerp(k0, k1, mid);
            if (rayDepth > viewDepth(depthTex.Load(int3(q, 0)).r, near)) {
                hi = mid;
            } else {
                lo = mid;
            }
        }
        float2 hitUv = lerp(s0, s1, hi) * 0.5 + 0.5;
        int2 hitPixel = clamp(int2(hitUv * gFrame.viewportSize.xy), int2(0, 0), size - 1);
        float hitRawDepth = depthTex.Load(int3(hitPixel, 0)).r;
        float hitSceneDepth = viewDepth(hitRawDepth, near);
        float hitRayDepth = 1.0 / lerp(k0, k1, hi);
        float2 loUv = lerp(s0, s1, lo) * 0.5 + 0.5;
        int2 loPixel = clamp(int2(loUv * gFrame.viewportSize.xy), int2(0, 0), size - 1);
        float loRawDepth = depthTex.Load(int3(loPixel, 0)).r;
        float finalStepDepth = abs(hitRayDepth - 1.0 / lerp(k0, k1, lo));
        // Tight tolerance at sky silhouettes (prevents stretched foreground cones on curved mirrors)
        // while keeping solid world-space thickness on grounded objects (spheres/cylinders on floors).
        float baseThickness = loRawDepth <= 0.0 ? 0.06 : 0.35;
        float finalThickness = baseThickness + 0.03 * hitSceneDepth + min(finalStepDepth * 1.5, 0.30 + 0.04 * hitSceneDepth);
        float3 hitNormal = normalTex.Load(int3(hitPixel, 0)).xyz;
        float hitNormalLen2 = dot(hitNormal, hitNormal);
        bool awayFromOrigin = dot(float2(hitPixel - fullP), float2(hitPixel - fullP)) >= 2.25;
        bool notForegroundOccluder = !(hitRayDepth > c0.w && hitSceneDepth < c0.w - 0.06);
        // Validate after bisection: reject true back-faces, coplanar self-hits, sky pixels,
        // and foreground silhouette snaps.
        bool validDepth = hitRawDepth > 0.0 && notForegroundOccluder && abs(hitRayDepth - hitSceneDepth) < finalThickness;
        bool frontFacing = hitNormalLen2 >= 0.25 && dot(hitNormal * rsqrt(hitNormalLen2), R) < 0.10;
        if (awayFromOrigin && validDepth && frontFacing) {
            float3 reflected = colorTex.SampleLevel(gSamplers[0], hitUv, 0.0).rgb;
            float2 edge = smoothstep(0.0, 0.025, min(hitUv, 1.0 - hitUv));
            float cameraFade = 1.0 - smoothstep(0.90, 0.995, dot(R, V));
            // Fade at maxDistance (hi * clipScale -> 1) without double-dimming screen-edge hits.
            float distFade = 1.0 - smoothstep(0.88, 1.0, hi * clipScale);
            float confidence = edge.x * edge.y * distFade * cameraFade;
            result = float4(min(reflected, 256.0), confidence);
        }
    }
    gOut[p] = result;
}

float luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

[numthreads(8, 8, 1)]
void CSResolve(uint3 id : SV_DispatchThreadID) {
    const int2 size = int2(gFrame.viewportSize.xy);
    const int2 p = int2(id.xy);
    if (any(p >= size)) {
        return;
    }
    Texture2D colorTex = gTextures[gPush.index0];
    Texture2D depthTex = gTextures[gPush.index1];
    Texture2D normalTex = gTextures[gPush.index2];
    Texture2D rays = gTextures[asuint(gPush.param0)];
    const float4 color = colorTex.Load(int3(p, 0));
    const float depth = depthTex.Load(int3(p, 0)).r;
    const float4 normalRoughness = normalTex.Load(int3(p, 0));
    const float roughness = normalRoughness.w;
    const float fadeRoughness = gPush.param2;
    if (depth <= 0.0 || roughness >= fadeRoughness || dot(normalRoughness.xyz, normalRoughness.xyz) < 0.25) {
        gOut[p] = color;
        return;
    }
    const float3 N = normalize(normalRoughness.xyz);
    const float near = max(gFrame.depthOfField.w, 1e-4);
    const float centreDepth = viewDepth(depth, near);

    const float2 uv = (float2(p) + 0.5) * gFrame.viewportSize.zw;
    float4 worldPosH = mul(gFrame.inverseViewProjection, float4(uv * 2.0 - 1.0, depth, 1.0));
    const float3 position = worldPosH.xyz / worldPosH.w;
    const float3 V = normalize(gFrame.cameraPositionTime.xyz - position);
    const float3 environment = environmentSpecular(position, N, V, roughness) * gFrame.skyZenith.w;

    // 17-tap Gaussian-weighted bilateral resolve (centre + 2 rotated rings) with lossless 1-tap
    // fast path for mirror-smooth surfaces (roughness < 0.025).
    // Misses are blended with `environment` BEFORE averaging so isolated hits never
    // explode into bright salt-and-pepper pixel sparkles on glossy/dirty surfaces.
    const float radius = lerp(1.25, 7.5, saturate(roughness / 0.5));
    const float angle = (gPush.flags & 1u) != 0u ? interleavedGradientNoise(float2(p) + gPush.param3 * 2.3) * 2.0 * PI : 0.0;
    uint2 raysSize;
    rays.GetDimensions(raysSize.x, raysSize.y);
    float3 radiance = 0.0;
    float totalWeight = 0.0;
    float confidence = 0.0;
    float hitTotal = 0.0;
    const int taps = roughness < 0.025 ? 1 : 17;
    [loop] for (int i = 0; i < taps; ++i) {
        int2 q = p;
        float spatialW = 1.0;
        if (i > 0) {
            const bool outer = i > 8;
            const int idx = outer ? (i - 9) : (i - 1);
            const float a = angle + float(idx) * (2.0 * PI / 8.0) + (outer ? (PI / 8.0) : 0.0);
            const float rNorm = outer ? 1.0 : 0.45;
            q = clamp(p + int2(round(float2(cos(a), sin(a)) * (radius * rNorm))), int2(0, 0), size - 1);
            spatialW = exp(-rNorm * rNorm * 1.6);
        }
        float4 nr = normalTex.Load(int3(q, 0));
        float d = viewDepth(depthTex.Load(int3(q, 0)).r, near);
        float roughWeight = exp(-abs(nr.w - roughness) * 8.0);
        float w = spatialW * pow(saturate(dot(N, nr.xyz)), 12.0) *
                  saturate(1.0 - abs(d - centreDepth) / (0.04 * centreDepth + 0.04)) * roughWeight;
        if (i == 0) {
            w = 1.0;
        }
        const int2 qRays = clamp(int2((float2(q) + 0.5) * gFrame.viewportSize.zw * float2(raysSize)), int2(0, 0), int2(raysSize) - 1);
        float4 ray = rays.Load(int3(qRays, 0));
        float3 sampleColor = lerp(environment, ray.rgb, ray.a);
        // Karis-style luminance compression prevents single bright fireflies from dominating.
        float lw = w / (1.0 + luma(sampleColor) * 0.5);
        radiance += sampleColor * lw;
        totalWeight += lw;
        confidence += ray.a * w;
        hitTotal += w;
    }
    float3 result = color.rgb;
    if (totalWeight > 1e-5) {
        float3 reflected = radiance / totalWeight;
        // `sampleColor` already blends misses to `environment` via `ray.a`, so avoid squaring
        // confidence here (which previously dimmed and clipped valid reflections near edges).
        float trust = 1.0 - smoothstep(fadeRoughness * 0.55, fadeRoughness, roughness);
        float3 weight = gTextures[asuint(gPush.param1)].Load(int3(p, 0)).rgb;
        result = max(color.rgb + weight * (reflected - environment) * trust, 0.0);
    }
    gOut[p] = float4(result, color.a);
}
