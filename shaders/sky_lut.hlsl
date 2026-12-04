// Physical Sky & Aerial Perspective LUT (Sebastien Hillaire 2020, EGSR).
//   CSSkyView:           256x128 sky-view LUT (azimuth x elevation) with Rayleigh, Mie, and ozone absorption.
//   CSAerialPerspective: 32x32x32 camera-frustum aerial perspective volume (rgb = in-scatter, a = transmittance).
// Output (set 1, u0): RGBA16_FLOAT (2D for CSSkyView, 3D for CSAerialPerspective).
#define LUMORA_COMPUTE 1
#include "common.hlsli"

#if defined(LUMORA_AERIAL_PERSPECTIVE)
[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture3D<float4> gAerialOut DX_REGISTER_SPACE(u0, space1);
#else
[[vk::binding(0, 1)]] [[spv::format_rgba16f]] RWTexture2D<float4> gSkyLutOut DX_REGISTER_SPACE(u0, space1);
#endif

// Earth atmosphere constants (kilometres).
static const float kPlanetRadiusKm = 6360.0;
static const float kAtmosphereRadiusKm = 6460.0;
static const float3 kRayleighScattering = float3(0.005802, 0.013558, 0.033100);
static const float kMieScattering = 0.003996;
static const float kMieExtinction = 0.004440;
static const float3 kOzoneAbsorption = float3(0.000650, 0.001881, 0.000085);

float2 raySphereIntersect(float3 origin, float3 dir, float radius) {
    float b = dot(origin, dir);
    float c = dot(origin, origin) - radius * radius;
    float d = b * b - c;
    if (d < 0.0) {
        return float2(-1.0, -1.0);
    }
    float sq = sqrt(d);
    return float2(-b - sq, -b + sq);
}

void sampleAtmosphereMedia(float altitudeKm, out float3 rayleighS, out float mieS, out float3 extinction) {
    float h = max(altitudeKm, 0.0);
    float rayleighDensity = exp(-h / 8.0);
    float mieDensity = exp(-h / 1.2);
    float ozoneDensity = max(0.0, 1.0 - abs(h - 25.0) / 15.0);
    rayleighS = kRayleighScattering * rayleighDensity;
    mieS = kMieScattering * mieDensity;
    extinction = rayleighS + kMieExtinction * mieDensity + kOzoneAbsorption * ozoneDensity;
}

float rayleighPhase(float cosTheta) {
    return (3.0 / (16.0 * PI)) * (1.0 + cosTheta * cosTheta);
}

float miePhase(float cosTheta, float g) {
    float g2 = g * g;
    float num = (1.0 - g2) * (1.0 + cosTheta * cosTheta);
    float den = (2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5);
    return (3.0 / (8.0 * PI)) * (num / den);
}

float3 transmittanceToSun(float3 posKm, float3 sunDir) {
    float2 hit = raySphereIntersect(posKm, sunDir, kAtmosphereRadiusKm);
    if (hit.y <= 0.0) {
        return 1.0.xxx;
    }
    const int kSunSteps = 6;
    float dt = hit.y / float(kSunSteps);
    float3 opticalDepth = 0.0.xxx;
    [unroll] for (int i = 0; i < kSunSteps; ++i) {
        float3 p = posKm + sunDir * ((float(i) + 0.5) * dt);
        float alt = length(p) - kPlanetRadiusKm;
        float3 rS, ext;
        float mS;
        sampleAtmosphereMedia(alt, rS, mS, ext);
        opticalDepth += ext * dt;
    }
    return exp(-opticalDepth);
}

void integrateAtmosphere(float3 originKm, float3 dir, float maxDistKm, int steps,
                         out float3 luminance, out float3 transmittance) {
    luminance = 0.0.xxx;
    transmittance = 1.0.xxx;

    float2 atmo = raySphereIntersect(originKm, dir, kAtmosphereRadiusKm);
    if (atmo.y <= 0.0) {
        return;
    }
    float tMin = max(0.0, atmo.x);
    float tMax = min(atmo.y, maxDistKm);
    float2 ground = raySphereIntersect(originKm, dir, kPlanetRadiusKm);
    if (ground.x > 0.0) {
        tMax = min(tMax, ground.x);
    }
    if (tMax <= tMin) {
        return;
    }

    float3 sunDir = normalize(gFrame.sunDirection.xyz);
    float3 sunRadiance = gFrame.sunDirection.w > 0.0 ? gFrame.sunColor.rgb : float3(1.0, 0.95, 0.88);
    float cosTheta = dot(dir, sunDir);
    float pR = rayleighPhase(cosTheta);
    float pM = miePhase(cosTheta, 0.8);

    float dt = (tMax - tMin) / float(steps);
    [loop] for (int i = 0; i < steps; ++i) {
        float t = tMin + (float(i) + 0.5) * dt;
        float3 p = originKm + dir * t;
        float alt = length(p) - kPlanetRadiusKm;
        float3 rS, ext;
        float mS;
        sampleAtmosphereMedia(alt, rS, mS, ext);

        float3 sunT = transmittanceToSun(p, sunDir);
        // Approximate isotropic multi-scattering floor so twilight and horizon stay rich.
        float3 multiScatter = (rS + mS.xxx) * 0.12 * (gFrame.skyHorizon.rgb + 0.15);
        float3 scatter = sunRadiance * sunT * (rS * pR + mS.xxx * pM) + multiScatter;

        float3 sliceT = exp(-ext * dt);
        float3 integ = (scatter - scatter * sliceT) / max(ext, 1e-6.xxx);
        luminance += transmittance * integ;
        transmittance *= sliceT;
    }
}

#if !defined(LUMORA_AERIAL_PERSPECTIVE)
[numthreads(8, 8, 1)]
void CSSkyView(uint3 id : SV_DispatchThreadID) {
    uint2 size;
    gSkyLutOut.GetDimensions(size.x, size.y);
    if (any(id.xy >= size)) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(size);
    float azimuth = uv.x * 2.0 * PI;
    // Non-linear elevation mapping concentrates precision near the horizon (Hillaire 2020).
    float v = uv.y * 2.0 - 1.0;
    float elevation = sign(v) * v * v * (0.5 * PI);
    float cosEl = cos(elevation);
    float3 dir = float3(cosEl * cos(azimuth), sin(elevation), cosEl * sin(azimuth));

    float camAltKm = max(gFrame.cameraPositionTime.y * 0.001, 0.01);
    float3 originKm = float3(0.0, kPlanetRadiusKm + camAltKm, 0.0);

    float3 lum, trans;
    integrateAtmosphere(originKm, dir, 500.0, 24, lum, trans);
    gSkyLutOut[int2(id.xy)] = float4(max(lum, 0.0.xxx), dot(trans, float3(0.3333, 0.3333, 0.3334)));
}
#else
[numthreads(4, 4, 4)]
void CSAerialPerspective(uint3 id : SV_DispatchThreadID) {
    uint3 size;
    gAerialOut.GetDimensions(size.x, size.y, size.z);
    if (any(id >= size)) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(size.xy);
    float slice = (float(id.z) + 0.5) / float(size.z);
    float maxRangeKm = max(gPush.param0, 32.0) * 0.001;
    float distKm = slice * slice * maxRangeKm;

    float3 dir = viewRay(uv);
    float camAltKm = max(gFrame.cameraPositionTime.y * 0.001, 0.01);
    float3 originKm = float3(0.0, kPlanetRadiusKm + camAltKm, 0.0);

    float3 lum, trans;
    integrateAtmosphere(originKm, dir, distKm, 12, lum, trans);
    float avgTrans = dot(trans, float3(0.3333, 0.3333, 0.3334));
    gAerialOut[int3(id)] = float4(max(lum, 0.0.xxx), saturate(avgTrans));
}
#endif
