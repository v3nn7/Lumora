#include "renderer/RenderContext.hpp"
#include "renderer/webgpu/WebGpuContext.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"

#include <gtest/gtest.h>

using namespace lumora;
using namespace lumora::render;

namespace {

TEST(WebGpuTest, ParsesWebGpuBackendName) {
    EXPECT_EQ(parseBackend("webgpu"), GraphicsBackend::WebGPU);
    EXPECT_EQ(parseBackend("wgpu"), GraphicsBackend::WebGPU);
    EXPECT_STREQ(backendName(GraphicsBackend::WebGPU), "WebGPU");
}

TEST(WebGpuTest, BuildsSortedForwardRenderPlan) {
    Scene scene("WebGpuScene");
    const auto sun = scene.createEntity("Sun");
    scene.registry().emplace<LightComponent>(sun).intensity = 4.0f;

    const auto opaque = scene.createEntity("OpaqueBox");
    scene.registry().emplace<MeshRendererComponent>(opaque).opacity = 1.0f;

    const auto glassNear = scene.createEntity("GlassNear");
    scene.registry().get<TransformComponent>(glassNear).position = {0.0f, 0.0f, 2.0f};
    scene.registry().emplace<MeshRendererComponent>(glassNear).opacity = 0.5f;

    const auto glassFar = scene.createEntity("GlassFar");
    scene.registry().get<TransformComponent>(glassFar).position = {0.0f, 0.0f, -4.0f};
    scene.registry().emplace<MeshRendererComponent>(glassFar).opacity = 0.3f;

    scene.updateWorldTransforms();

    CameraView cam;
    cam.position = {0.0f, 0.0f, 5.0f};
    const auto plan = webgpu::Context::buildRenderPlan(scene, cam, 1280, 720, 1.5);

    ASSERT_EQ(plan.opaqueObjects.size(), 1u);
    ASSERT_EQ(plan.transparentObjects.size(), 2u);
    // Transparent objects must be sorted back-to-front (GlassFar before GlassNear).
    EXPECT_FLOAT_EQ(plan.transparentObjects[0].baseColor.a, 0.3f);
    EXPECT_FLOAT_EQ(plan.transparentObjects[1].baseColor.a, 0.5f);
    EXPECT_FLOAT_EQ(plan.frame.sunDirAndIntensity.w, 4.0f);
}

TEST(WebGpuTest, ValidatesWgslSource) {
    EXPECT_TRUE(webgpu::Context::validateWgslSource("@vertex fn vs() -> @builtin(position) vec4<f32> { return vec4<f32>(0.0); }").has_value());
    EXPECT_FALSE(webgpu::Context::validateWgslSource("").has_value());
    EXPECT_FALSE(webgpu::Context::validateWgslSource("fn no_stage() {}").has_value());
    EXPECT_FALSE(webgpu::Context::validateWgslSource("@fragment fn bad() {").has_value());
}

} // namespace
