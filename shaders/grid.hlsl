#include "common.hlsli"
#include "fullscreen.hlsli"

struct GridOutput {
    float4 color : SV_Target0;
    float depth : SV_Depth;
};

FullscreenOut VSMain(uint id : SV_VertexID) {
    return fullscreenTriangle(id);
}

float gridLines(float2 coord) {
    float2 derivative = max(fwidth(coord), 1e-5.xx);
    float2 g = abs(frac(coord - 0.5) - 0.5) / derivative;
    return 1.0 - min(min(g.x, g.y), 1.0);
}

GridOutput PSMain(FullscreenOut input) {
    // 2D mode (gridParams.w > 0.5): XY plane at Z = 0, works with both orthographic and perspective cameras.
    if (gFrame.gridParams.w > 0.5) {
        float2 ndc = input.uv * 2.0 - 1.0;
        float4 pNear = mul(gFrame.inverseViewProjection, float4(ndc, 1.0, 1.0));
        float4 pFar = mul(gFrame.inverseViewProjection, float4(ndc, 0.01, 1.0));
        float3 r0 = pNear.xyz / pNear.w;
        float3 r1 = pFar.xyz / pFar.w;
        float3 rdir = r1 - r0;
        if (abs(rdir.z) < 1e-6) {
            discard;
        }
        float t2d = -r0.z / rdir.z;
        if (t2d < 0.0) {
            discard;
        }
        float3 p2d = r0 + rdir * t2d;
        float cell = max(gFrame.gridParams.y, 1e-3);
        float minor = gridLines(p2d.xy / cell);
        float major = gridLines(p2d.xy / (cell * 10.0));
        float3 color = lerp(0.32.xxx, 0.52.xxx, major);
        float alpha = max(minor * 0.25, major * 0.48);
        float2 axisDeriv = max(fwidth(p2d.xy), 1e-5.xx);
        float xAxis = 1.0 - min(abs(p2d.y) / axisDeriv.y, 1.0);
        float yAxis = 1.0 - min(abs(p2d.x) / axisDeriv.x, 1.0);
        color = lerp(color, float3(0.85, 0.22, 0.22), xAxis);
        color = lerp(color, float3(0.22, 0.80, 0.32), yAxis);
        alpha = max(alpha, max(xAxis, yAxis) * 0.85);
        if (alpha < 0.002) {
            discard;
        }
        float4 clip2d = mul(gFrame.viewProjection, float4(p2d.xy, -0.002, 1.0));
        GridOutput o2d;
        o2d.color = float4(color * 0.65, alpha);
        o2d.depth = clip2d.z / clip2d.w;
        return o2d;
    }

    float3 origin = gFrame.cameraPositionTime.xyz;
    float3 dir = viewRay(input.uv);
    if (abs(dir.y) < 1e-6) {
        discard;
    }
    float t = -origin.y / dir.y;
    if (t <= 0.0) {
        discard;
    }
    float3 p = origin + dir * t;
    float cell = max(gFrame.gridParams.y, 1e-3);
    float minor = gridLines(p.xz / cell);
    float major = gridLines(p.xz / (cell * 10.0));

    float3 color = lerp(0.35.xxx, 0.55.xxx, major);
    float alpha = max(minor * 0.25, major * 0.5);

    // Highlight world axes: X axis (z = 0) red, Z axis (x = 0) blue.
    float2 axisDerivative = max(fwidth(p.xz), 1e-5.xx);
    float xAxis = 1.0 - min(abs(p.z) / axisDerivative.y, 1.0);
    float zAxis = 1.0 - min(abs(p.x) / axisDerivative.x, 1.0);
    color = lerp(color, float3(0.85, 0.2, 0.2), xAxis);
    color = lerp(color, float3(0.2, 0.4, 0.9), zAxis);
    alpha = max(alpha, max(xAxis, zAxis) * 0.8);

    // Fade with distance and at grazing angles to hide aliasing.
    float fade = 1.0 - saturate(t / max(gFrame.gridParams.z, 1.0));
    fade *= saturate(abs(dir.y) * 6.0);
    alpha *= fade * fade;
    // Lines vanish into the same aerial perspective as the scene.
    alpha *= 1.0 - fogAmount(p);
    if (alpha < 0.002) {
        discard;
    }

    // Pull the depth slightly towards the camera so the grid wins against coplanar ground.
    float3 biased = p - dir * (0.002 * t + 0.001);
    float4 clip = mul(gFrame.viewProjection, float4(biased, 1.0));
    GridOutput o;
    o.color = float4(color * 0.6, alpha);
    o.depth = clip.z / clip.w;
    return o;
}
