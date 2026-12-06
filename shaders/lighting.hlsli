// Physically based shading: GGX specular with height-correlated Smith visibility and
// multiple-scattering energy compensation, renormalised Burley diffuse, and an environment
// term integrated from the procedural sky.
#ifndef LUMORA_LIGHTING_HLSLI
#define LUMORA_LIGHTING_HLSLI

#include "common.hlsli"

struct Surface {
    float3 position;
    float3 normal;           // shading normal (normal map applied)
    float3 geometricNormal;  // interpolated vertex normal, facing the viewer
    float3 view;             // towards the camera
    float3 albedo;
    float metallic;
    float roughness;         // perceptual roughness (alpha = roughness^2)
    // Material extensions (glTF KHR_materials_*); surfaceDefaults() sets the plain material.
    float3 specularF0;       // dielectric reflectance at normal incidence (ior, specular colour), times the specular factor
    float clearcoat;         // strength of a clear varnish layer over the base
    float clearcoatRoughness;
    float3 clearcoatNormal;
    float3 sheenColor;       // velvet / cloth retro-reflection
    float sheenRoughness;
    float transmission;      // share of the dielectric diffuse light that passes through instead (glass)
    float anisotropy;        // [-1..1] brushed metal / silk / hair anisotropic GGX strength (0 = isotropic)
    float3 tangent;          // world-space tangent for anisotropic specular
    float3 bitangent;        // world-space bitangent for anisotropic specular
};

void surfaceDefaults(inout Surface s) {
    s.specularF0 = 0.04.xxx;
    s.clearcoat = 0.0;
    s.clearcoatRoughness = 0.0;
    s.clearcoatNormal = s.geometricNormal;
    s.sheenColor = 0.0.xxx;
    s.sheenRoughness = 0.0;
    s.transmission = 0.0;
    s.anisotropy = 0.0;
    float3 up = abs(s.normal.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    s.tangent = normalize(cross(up, s.normal));
    s.bitangent = cross(s.normal, s.tangent);
}

/// Anisotropic GGX NDF (Burley / Disney 2012, Filament).
float distributionGGXAnisotropic(float NdotH, float TdotH, float BdotH, float at, float ab) {
    float a2 = at * ab;
    float3 f = float3(ab * TdotH, at * BdotH, a2 * NdotH);
    float w2 = a2 / max(dot(f, f), 1e-7);
    return a2 * w2 * w2 / PI;
}

/// Anisotropic height-correlated Smith visibility (Heitz 2014).
float visibilitySmithGGXAnisotropic(float NdotV, float NdotL, float TdotV, float BdotV,
                                    float TdotL, float BdotL, float at, float ab) {
    float lambdaV = NdotL * length(float3(at * TdotV, ab * BdotV, NdotV));
    float lambdaL = NdotV * length(float3(at * TdotL, ab * BdotL, NdotL));
    return 0.5 / max(lambdaV + lambdaL, 1e-5);
}

#if defined(LUMORA_STAGE_FRAG) || defined(LUMORA_COMPUTE)
/// Parallax Occlusion Mapping (POM) with binary refinement: computes displaced UV for a height map
/// (white = raised, black = recessed) without extra geometry.
float2 parallaxOcclusionUv(uint heightTexIdx, uint samplerIdx, float2 uv, float3 viewDirTS, float heightScale) {
    if (heightScale <= 1e-4 || viewDirTS.z <= 0.05) {
        return uv;
    }
    const float minLayers = 8.0;
    const float maxLayers = 24.0;
    float numLayers = lerp(maxLayers, minLayers, abs(viewDirTS.z));
    float layerDepth = 1.0 / numLayers;
    float2 deltaUv = (viewDirTS.xy / max(viewDirTS.z, 0.15)) * (heightScale / numLayers);

    float2 currUv = uv;
    float currLayer = 0.0;
    float currHeight = 1.0 - gTextures[heightTexIdx].SampleLevel(gSamplers[samplerIdx], currUv, 0.0).r;

    [loop] for (int i = 0; i < 24 && currLayer < currHeight; ++i) {
        currUv -= deltaUv;
        currHeight = 1.0 - gTextures[heightTexIdx].SampleLevel(gSamplers[samplerIdx], currUv, 0.0).r;
        currLayer += layerDepth;
    }

    float2 prevUv = currUv + deltaUv;
    float afterDepth = currHeight - currLayer;
    float beforeDepth = (1.0 - gTextures[heightTexIdx].SampleLevel(gSamplers[samplerIdx], prevUv, 0.0).r) - (currLayer - layerDepth);
    float weight = saturate(afterDepth / max(afterDepth - beforeDepth, 1e-5));
    return lerp(currUv, prevUv, weight);
}
#endif

/// Dynamic Rain / Wetness & Puddles: darkens porous surfaces, forms smooth reflective puddles on
/// upward-facing geometry, and adds expanding raindrop ripple normals.
void applyWetnessAndPuddles(inout Surface s, float wetness, float time) {
    if (wetness <= 1e-4) {
        return;
    }
    float upMask = saturate((s.geometricNormal.y - 0.65) / 0.25);
    // Low-frequency world-space puddle mask.
    float2 p = s.position.xz * 0.35;
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n00 = frac(sin(dot(i, float2(127.1, 311.7))) * 43758.5453);
    float n10 = frac(sin(dot(i + float2(1, 0), float2(127.1, 311.7))) * 43758.5453);
    float n01 = frac(sin(dot(i + float2(0, 1), float2(127.1, 311.7))) * 43758.5453);
    float n11 = frac(sin(dot(i + float2(1, 1), float2(127.1, 311.7))) * 43758.5453);
    float puddleNoise = lerp(lerp(n00, n10, f.x), lerp(n01, n11, f.x), f.y);
    float puddle = saturate((puddleNoise - (1.0 - wetness * 0.75)) * 4.0) * upMask;

    // Porous darkening on wet non-metals.
    float porosity = (1.0 - s.metallic) * saturate(s.roughness * 1.4 - 0.15);
    s.albedo = lerp(s.albedo, s.albedo * s.albedo * 0.68, porosity * wetness);
    s.roughness = lerp(s.roughness, min(s.roughness, 0.22), wetness * 0.7);

    if (puddle > 0.01) {
        // Animated raindrop ripple rings inside puddles.
        float2 cell = floor(s.position.xz * 3.5);
        float2 local = frac(s.position.xz * 3.5) - 0.5;
        float seed = frac(sin(dot(cell, float2(12.9898, 78.233))) * 43758.5453);
        float t = frac(time * 0.9 + seed);
        float dist = length(local);
        float ring = sin((dist - t * 0.45) * 42.0) * exp(-dist * 7.0) * (1.0 - t) * step(dist, t * 0.48 + 0.05);
        float2 rippleGrad = dist > 1e-4 ? (local / dist) * ring * 0.18 : 0.0.xx;
        float3 puddleNormal = normalize(float3(rippleGrad.x, 1.0, rippleGrad.y));
        s.normal = normalize(lerp(s.normal, puddleNormal, puddle));
        s.roughness = lerp(s.roughness, 0.035, puddle);
        s.clearcoat = max(s.clearcoat, puddle * 0.85);
        s.clearcoatRoughness = lerp(s.clearcoatRoughness, 0.03, puddle);
    }
}

float maxComponent(float3 v) {
    return max(v.x, max(v.y, v.z));
}

/// Charlie sheen distribution (Estevez and Kulla 2017).
float distributionCharlie(float NdotH, float alpha) {
    float invAlpha = 1.0 / alpha;
    float sin2h = max(1.0 - NdotH * NdotH, 0.0078125);
    return (2.0 + invAlpha) * pow(sin2h, invAlpha * 0.5) / (2.0 * PI);
}

/// Share of light the sheen layer reflects at this angle (directional albedo), a rough fit: the
/// base below gets the rest.
float sheenAlbedo(float NdotV, float roughness) {
    return lerp(0.12, 0.3, roughness) * lerp(1.0, 0.6, NdotV);
}

float distributionGGX(float NdotH, float alpha) {
    float a2 = alpha * alpha;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-7);
}

/// Height-correlated Smith masking-shadowing (Heitz 2014), already divided by 4 NdotL NdotV.
float visibilitySmithGGXCorrelated(float NdotV, float NdotL, float alpha) {
    float a2 = alpha * alpha;
    float lambdaV = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
    float lambdaL = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
    return 0.5 / max(lambdaV + lambdaL, 1e-5);
}

float3 fresnelSchlick(float cosTheta, float3 F0) {
    return F0 + (1.0 - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}

float3 fresnelSchlickRoughness(float cosTheta, float3 F0, float roughness) {
    return F0 + (max((1.0 - roughness).xxx, F0) - F0) * pow(saturate(1.0 - cosTheta), 5.0);
}

/// Split-sum environment BRDF (Karis' analytic fit of the DFG integral): F0 * x + y.
float2 environmentBrdf(float NdotV, float roughness) {
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + r.zw;
}

/// Single-scattering GGX loses energy on rough surfaces (light that would bounce between
/// microfacets). Scaling specular by 1 + F0 (1 / Ess - 1) restores it (Fdez-Aguera 2019), so
/// rough metals keep their brightness instead of turning dark and dull.
float3 energyCompensation(float2 envBrdf, float3 F0) {
    float singleScatter = max(envBrdf.x + envBrdf.y, 1e-3);
    return 1.0 + F0 * (1.0 / singleScatter - 1.0);
}

/// Burley diffuse renormalised for energy conservation (Frostbite): rough surfaces get the
/// slight brightening at grazing angles, smooth ones darken a little there.
float diffuseBurley(float NdotV, float NdotL, float LdotH, float roughness) {
    float energyBias = lerp(0.0, 0.5, roughness);
    float energyFactor = lerp(1.0, 1.0 / 1.51, roughness);
    float f90 = energyBias + 2.0 * LdotH * LdotH * roughness;
    float lightScatter = 1.0 + (f90 - 1.0) * pow(1.0 - NdotL, 5.0);
    float viewScatter = 1.0 + (f90 - 1.0) * pow(1.0 - NdotV, 5.0);
    return lightScatter * viewScatter * energyFactor / PI;
}

/// Specular anti-aliasing (Kaplanyan / Tokuyoshi 2019): widens the GGX lobe by how much the
/// normal changes across the pixel, so highlights on curved or normal-mapped surfaces stop
/// sparkling and crawling. Needs the screen-space derivatives of the final normal.
float antialiasedRoughness(float roughness, float3 normalDx, float3 normalDy) {
    float variance = 0.25 * (dot(normalDx, normalDx) + dot(normalDy, normalDy));
    float kernel = min(2.0 * variance, 0.18);
    float alpha = roughness * roughness;
    return sqrt(sqrt(saturate(alpha * alpha + kernel)));
}

/// A normal map can tilt the shading normal so that the mirror direction points into the
/// surface; that reflection is occluded by the surface itself (Jimenez 2016).
float horizonOcclusion(float3 R, float3 geometricNormal) {
    float horizon = saturate(1.0 + dot(R, geometricNormal));
    return horizon * horizon;
}

float3 evaluateLight(Surface s, float3 L, float3 radiance) {
    float NdotL = saturate(dot(s.normal, L));
    if (NdotL <= 0.0) {
        return 0.0.xxx;
    }
    float3 H = normalize(s.view + L);
    float NdotV = max(dot(s.normal, s.view), 1e-4);
    float NdotH = saturate(dot(s.normal, H));
    float LdotH = saturate(dot(L, H));
    float alpha = s.roughness * s.roughness;
    float3 F0 = lerp(s.specularF0, s.albedo, s.metallic);
    float3 F = fresnelSchlick(LdotH, F0);
    float3 specular;
    if (abs(s.anisotropy) > 1e-3) {
        float at = max(alpha * (1.0 + s.anisotropy), 0.002);
        float ab = max(alpha * (1.0 - s.anisotropy), 0.002);
        float TdotH = dot(s.tangent, H);
        float BdotH = dot(s.bitangent, H);
        float TdotV = dot(s.tangent, s.view);
        float BdotV = dot(s.bitangent, s.view);
        float TdotL = dot(s.tangent, L);
        float BdotL = dot(s.bitangent, L);
        specular = distributionGGXAnisotropic(NdotH, TdotH, BdotH, at, ab) *
                   visibilitySmithGGXAnisotropic(NdotV, NdotL, TdotV, BdotV, TdotL, BdotL, at, ab) * F;
    } else {
        specular = distributionGGX(NdotH, alpha) * visibilitySmithGGXCorrelated(NdotV, NdotL, alpha) * F;
    }
    specular *= energyCompensation(environmentBrdf(NdotV, s.roughness), F0);
    float3 diffuse = (1.0 - F) * (1.0 - s.metallic) * (1.0 - s.transmission) * s.albedo *
                     diffuseBurley(NdotV, NdotL, LdotH, s.roughness);
    float3 result = (diffuse + specular) * radiance * NdotL;
    if (maxComponent(s.sheenColor) > 0.0) {
        // Sheen on top: Charlie distribution with Neubelt's visibility.
        float sheenAlpha = max(s.sheenRoughness * s.sheenRoughness, 0.0049);
        float visibility = 1.0 / (4.0 * (NdotL + NdotV - NdotL * NdotV));
        float3 sheen = s.sheenColor * distributionCharlie(NdotH, sheenAlpha) * visibility;
        result = result * (1.0 - maxComponent(s.sheenColor) * sheenAlbedo(NdotV, s.sheenRoughness)) + sheen * radiance * NdotL;
    }
    if (s.clearcoat > 0.0) {
        // A clear coat over everything: one more GGX lobe (F0 0.04) on the coat's own normal.
        float NdotLc = saturate(dot(s.clearcoatNormal, L));
        float NdotVc = max(dot(s.clearcoatNormal, s.view), 1e-4);
        float NdotHc = saturate(dot(s.clearcoatNormal, H));
        float alphaC = max(s.clearcoatRoughness * s.clearcoatRoughness, 0.0004);
        float Fc = fresnelSchlick(LdotH, 0.04.xxx).x * s.clearcoat;
        float coat = distributionGGX(NdotHc, alphaC) * visibilitySmithGGXCorrelated(NdotVc, NdotLc, alphaC) * Fc;
        result = result * (1.0 - Fc) + coat * radiance * NdotLc;
    }
    return result;
}

/// Smooth inverse-square falloff that reaches zero at `range`.
float pointAttenuation(float distance, float range) {
    float ratio = distance / max(range, 1e-4);
    float window = saturate(1.0 - ratio * ratio * ratio * ratio);
    return window * window / (distance * distance + 1.0);
}

/// The sky averaged over a cone around `dir`: the centre plus four directions tilted by
/// `spread` (sine of the tilt). Directions below the horizon see the ground, so this also
/// carries ground bounce light.
float3 skyAverage(float3 dir, float spread) {
    float3 up = abs(dir.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 t = normalize(cross(up, dir));
    float3 b = cross(dir, t);
    float c = sqrt(saturate(1.0 - spread * spread));
    float3 sum = skyGradient(dir) * 2.0;
    sum += skyGradient(dir * c + t * spread);
    sum += skyGradient(dir * c - t * spread);
    sum += skyGradient(dir * c + b * spread);
    sum += skyGradient(dir * c - b * spread);
    return sum / 6.0;
}

/// Direction the reflection lobe mostly gathers from: rough lobes lean towards the normal
/// (Frostbite's dominant direction).
float3 dominantReflection(float3 normal, float3 view, float roughness) {
    float alpha = roughness * roughness;
    float3 R = reflect(-view, normal);
    float lean = (1.0 - alpha) * (sqrt(1.0 - alpha) + alpha);
    return normalize(lerp(normal, R, lean));
}

/// Radiance the environment (HDR map or procedural sky) reflects into a lobe of this roughness,
/// before the ambient intensity.
float3 skySpecular(float3 normal, float3 dominant, float roughness) {
#if defined(LUMORA_STAGE_FRAG) || defined(LUMORA_STAGE_COMP)
    if (environmentEnabled()) {
        return environmentRadiance(dominant, roughness * gFrame.environmentParams.w);
    }
#endif
    // Sharp lobes see the sky in one direction; wide ones approach the average around the normal.
    float alpha = roughness * roughness;
    return lerp(skyGradient(dominant), skyAverage(normal, 0.8), saturate(alpha * 1.6));
}

/// Specular radiance from the surroundings: reflection probes whose boxes hold the point
/// (smaller boxes first, each fading out over its blend distance beyond the box), the sky for
/// the rest.
/// Screen-space reflections replace it where they find the scene.
float3 environmentSpecular(float3 position, float3 normal, float3 view, float roughness) {
    float3 dominant = dominantReflection(normal, view, roughness);
    float3 sky = skySpecular(normal, dominant, roughness);
#if defined(LUMORA_STAGE_FRAG) || defined(LUMORA_STAGE_COMP)
    float3 probes = 0.0;
    float covered = 0.0;
    uint count = min(gFrame.probeCount.x, (uint)MAX_REFLECTION_PROBES);
    for (uint i = 0; i < count && covered < 0.999; ++i) {
        GpuReflectionProbe probe = gFrame.probes[i];
        // Full inside the box (surfaces on its walls too), fading out over the blend distance.
        float blend = probe.boxMin.w;
        float3 inside = min(position - probe.boxMin.xyz, probe.boxMax.xyz - position) + blend;
        float edge = min(inside.x, min(inside.y, inside.z));
        if (edge <= 0.0) {
            continue;
        }
        float weight = blend > 0.0 ? saturate(edge / blend) : 1.0;
        float3 dir = dominant;
        if (probe.position.w > 0.5) {
            // Box projection: where the reflected ray leaves the box, seen from the capture point.
            float3 safeDir = float3(abs(dominant.x) < 1e-5 ? (dominant.x >= 0.0 ? 1e-5 : -1e-5) : dominant.x,
                                    abs(dominant.y) < 1e-5 ? (dominant.y >= 0.0 ? 1e-5 : -1e-5) : dominant.y,
                                    abs(dominant.z) < 1e-5 ? (dominant.z >= 0.0 ? 1e-5 : -1e-5) : dominant.z);
            float3 far = max((probe.boxMax.xyz - position) / safeDir, (probe.boxMin.xyz - position) / safeDir);
            float t = max(min(far.x, min(far.y, far.z)), 0.0);
            dir = position + dominant * t - probe.position.xyz;
        }
        float lod = roughness * float(probe.textures.y);
        float3 radiance = gTextures[probe.textures.x].SampleLevel(gSamplers[gFrame.counts.z], equirectUv(normalize(dir)), lod).rgb;
        float take = weight * (1.0 - covered);
        // Baked radiance is final: undo the ambient intensity evaluateAmbient applies.
        probes += radiance * probe.boxMax.w / max(gFrame.skyZenith.w, 1e-3) * take;
        covered += take;
    }
    return probes + sky * (1.0 - covered);
#else
    return sky;
#endif
}

/// Ambient light from the environment: irradiance around the normal, specular from the
/// reflection's dominant direction. `specularWeight` is what multiplies the environment's
/// specular radiance (Fresnel, the split-sum BRDF, energy compensation, horizon occlusion).
/// When `hasSdfGi` is true, `sdfDiffuseIrradianceOverPi` replaces the sky diffuse irradiance
/// in final radiance units (not scaled again by ambient intensity).
float3 evaluateAmbient(Surface s, out float3 specularWeight, bool hasSdfGi, float3 sdfDiffuseIrradianceOverPi) {
    float NdotV = max(dot(s.normal, s.view), 1e-4);
    float3 F0 = lerp(s.specularF0, s.albedo, s.metallic);
    float3 F = fresnelSchlickRoughness(NdotV, F0, s.roughness);
    float2 envBrdf = environmentBrdf(NdotV, s.roughness);
    float3 R = reflect(-s.view, s.normal);

    float3 diffuseLight;
#if defined(LUMORA_STAGE_FRAG) || defined(LUMORA_STAGE_COMP)
    if (environmentEnabled()) {
        diffuseLight = environmentIrradiance(s.normal);  // SH9
    } else
#endif
    {
        // Procedural sky. The 0.5 stands in for ambient occlusion: nothing else darkens ambient
        // light yet, and full sky light would flatten every shadow.
        diffuseLight = skyAverage(s.normal, 0.8) * 0.5;
    }
#if defined(LUMORA_STAGE_FRAG)
    // Baked indirect light inside light probe volumes (final radiance: undo the ambient intensity).
    float4 baked = probeVolumeIrradiance(s.position, s.normal);
    if (hasSdfGi) {
        diffuseLight = lerp(sdfDiffuseIrradianceOverPi, baked.rgb, baked.a);
    } else {
        diffuseLight = lerp(diffuseLight, baked.rgb / max(gFrame.skyZenith.w, 1e-3), baked.a);
    }
#endif
    float3 envSpecular = environmentSpecular(s.position, s.normal, s.view, s.roughness);
    float3 diffuse = (1.0 - F) * (1.0 - s.metallic) * (1.0 - s.transmission) * s.albedo * diffuseLight;
    if (!hasSdfGi) {
        diffuse *= gFrame.skyZenith.w;
    }
    specularWeight = (F0 * envBrdf.x + envBrdf.y) * energyCompensation(envBrdf, F0) * horizonOcclusion(R, s.geometricNormal);
    float3 result = diffuse + envSpecular * specularWeight * gFrame.skyZenith.w;
    if (maxComponent(s.sheenColor) > 0.0) {
        float E = sheenAlbedo(NdotV, s.sheenRoughness);
        float keep = 1.0 - maxComponent(s.sheenColor) * E;
        float3 sheenDiffuse = hasSdfGi ? diffuseLight : (diffuseLight * gFrame.skyZenith.w);
        result = result * keep + s.sheenColor * sheenDiffuse * E;
        specularWeight *= keep;
    }
    if (s.clearcoat > 0.0) {
        float NdotVc = max(dot(s.clearcoatNormal, s.view), 1e-4);
        float roughnessC = max(s.clearcoatRoughness, 0.02);
        float Fc = fresnelSchlickRoughness(NdotVc, 0.04.xxx, roughnessC).x * s.clearcoat;
        float2 brdfC = environmentBrdf(NdotVc, roughnessC);
        float3 coat = environmentSpecular(s.position, s.clearcoatNormal, s.view, roughnessC) *
                      (0.04 * brdfC.x + brdfC.y) * s.clearcoat * gFrame.skyZenith.w;
        result = result * (1.0 - Fc) + coat;
        specularWeight *= 1.0 - Fc;  // what screen-space reflections replace: the base's lobe
    }
    return result;
}

float3 evaluateAmbient(Surface s, out float3 specularWeight) {
    return evaluateAmbient(s, specularWeight, false, 0.0.xxx);
}

float3 evaluateAmbient(Surface s) {
    float3 specularWeight;
    return evaluateAmbient(s, specularWeight, false, 0.0.xxx);
}

#endif
