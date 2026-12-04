// Lumora WebGPU forward PBR shader (GGX / Smith / Schlick, texture array friendly).
struct FrameUniforms {
    viewProjection: mat4x4<f32>,
    invViewProjection: mat4x4<f32>,
    cameraPosAndExposure: vec4<f32>,
    sunDirAndIntensity: vec4<f32>,
    sunColorAndAmbient: vec4<f32>,
    skyZenith: vec4<f32>,
    skyHorizon: vec4<f32>,
    viewportAndTime: vec4<f32>,
};

struct ObjectUniforms {
    world: mat4x4<f32>,
    normalMatrix: mat4x4<f32>,
    baseColor: vec4<f32>,
    pbrParams: vec4<f32>,
    emissive: vec4<f32>,
};

@group(0) @binding(0) var<uniform> uFrame: FrameUniforms;
@group(1) @binding(0) var<uniform> uObj: ObjectUniforms;

struct VsIn {
    @location(0) position: vec3<f32>,
    @location(1) normal: vec3<f32>,
    @location(2) uv: vec2<f32>,
};

struct VsOut {
    @builtin(position) clipPos: vec4<f32>,
    @location(0) worldPos: vec3<f32>,
    @location(1) worldNormal: vec3<f32>,
    @location(2) uv: vec2<f32>,
};

const PI: f32 = 3.14159265359;

@vertex
fn vs_main(in: VsIn) -> VsOut {
    var out: VsOut;
    let wp = uObj.world * vec4<f32>(in.position, 1.0);
    out.worldPos = wp.xyz;
    out.worldNormal = normalize((uObj.normalMatrix * vec4<f32>(in.normal, 0.0)).xyz);
    out.uv = in.uv;
    out.clipPos = uFrame.viewProjection * wp;
    return out;
}

fn distributionGGX(NdotH: f32, roughness: f32) -> f32 {
    let a = roughness * roughness;
    let a2 = a * a;
    let denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / max(PI * denom * denom, 1e-6);
}

fn geometrySchlickGGX(NdotV: f32, roughness: f32) -> f32 {
    let r = roughness + 1.0;
    let k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-6);
}

fn fresnelSchlick(cosTheta: f32, F0: vec3<f32>) -> vec3<f32> {
    return F0 + (vec3<f32>(1.0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let N = normalize(in.worldNormal);
    let V = normalize(uFrame.cameraPosAndExposure.xyz - in.worldPos);
    let L = normalize(-uFrame.sunDirAndIntensity.xyz);
    let H = normalize(V + L);

    let albedo = uObj.baseColor.rgb;
    let metallic = clamp(uObj.pbrParams.x, 0.0, 1.0);
    let roughness = clamp(uObj.pbrParams.y, 0.04, 1.0);
    let ao = uObj.pbrParams.z;

    let NdotL = max(dot(N, L), 0.0);
    let NdotV = max(dot(N, V), 1e-4);
    let NdotH = max(dot(N, H), 0.0);
    let HdotV = max(dot(H, V), 0.0);

    let F0 = mix(vec3<f32>(0.04), albedo, metallic);
    let D = distributionGGX(NdotH, roughness);
    let G = geometrySchlickGGX(NdotV, roughness) * geometrySchlickGGX(NdotL, roughness);
    let F = fresnelSchlick(HdotV, F0);

    let specular = (D * G * F) / max(4.0 * NdotV * NdotL, 1e-4);
    let kD = (vec3<f32>(1.0) - F) * (1.0 - metallic);
    let radiance = uFrame.sunColorAndAmbient.rgb * uFrame.sunDirAndIntensity.w;
    let direct = (kD * albedo / PI + specular) * radiance * NdotL;

    let hemi = mix(uFrame.skyHorizon.rgb * 0.4, uFrame.skyZenith.rgb, N.y * 0.5 + 0.5);
    let ambient = hemi * albedo * uFrame.sunColorAndAmbient.w * ao;

    return vec4<f32>(ambient + direct + uObj.emissive.rgb, uObj.baseColor.a);
}
