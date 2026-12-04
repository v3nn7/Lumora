// Lumora WebGPU procedural sky shader (WGSL).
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

@group(0) @binding(0) var<uniform> uFrame: FrameUniforms;

struct VsOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn vs_main(@builtin(vertex_index) idx: u32) -> VsOut {
    var positions = array<vec2<f32>, 3>(
        vec2<f32>(-1.0, -1.0),
        vec2<f32>(3.0, -1.0),
        vec2<f32>(-1.0, 3.0)
    );
    var out: VsOut;
    let p = positions[idx];
    out.pos = vec4<f32>(p, 0.0, 1.0);
    out.uv = p * 0.5 + vec2<f32>(0.5, 0.5);
    return out;
}

@fragment
fn fs_main(in: VsOut) -> @location(0) vec4<f32> {
    let ndc = vec4<f32>(in.uv * 2.0 - vec2<f32>(1.0, 1.0), 0.0, 1.0);
    let worldFar = uFrame.invViewProjection * ndc;
    let rayDir = normalize(worldFar.xyz / max(abs(worldFar.w), 1e-5) - uFrame.cameraPosAndExposure.xyz);
    let t = clamp(rayDir.y, 0.0, 1.0);
    var col = mix(uFrame.skyHorizon.rgb, uFrame.skyZenith.rgb, pow(t, 0.65));
    let sunDot = max(dot(rayDir, -normalize(uFrame.sunDirAndIntensity.xyz)), 0.0);
    col += uFrame.sunColorAndAmbient.rgb * pow(sunDot, 256.0) * uFrame.sunDirAndIntensity.w;
    return vec4<f32>(col, 1.0);
}
