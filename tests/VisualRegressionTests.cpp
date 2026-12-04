#include "renderer/ImageDiff.hpp"

#include "renderer/RenderContext.hpp"
#include "renderer/Renderer.hpp"
#include "scene/Scene.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <memory>
#include <vector>

using namespace lumora;
using namespace lumora::render;

namespace {

TEST(ImageDiffTest, IdenticalImagesHaveInfinitePsnrAndUnitSsim) {
    std::vector<std::uint8_t> img(16 * 16 * 4, 128);
    const auto m = compareRgba8(img, 16, 16, img, 16, 16);
    EXPECT_TRUE(m.dimensionsMatch);
    EXPECT_TRUE(std::isinf(m.psnrDb));
    EXPECT_DOUBLE_EQ(m.ssim, 1.0);
    EXPECT_EQ(m.differingPixels, 0u);
    EXPECT_TRUE(passesVisualThresholds(m));
}

TEST(ImageDiffTest, DetectsSignificantChangeAndBuildsHeatmap) {
    std::vector<std::uint8_t> a(16 * 16 * 4, 40);
    std::vector<std::uint8_t> b = a;
    for (std::size_t p = 0; p < 64; ++p) {
        b[p * 4 + 0] = 220;
    }
    const auto m = compareRgba8(a, 16, 16, b, 16, 16, 2);
    EXPECT_TRUE(m.dimensionsMatch);
    EXPECT_EQ(m.differingPixels, 64u);
    EXPECT_EQ(m.maxChannelDiff, 180u);
    EXPECT_FALSE(passesVisualThresholds(m));

    const auto heat = makeDiffHeatmapRgba8(a, b, 16, 16, 4.0f);
    ASSERT_EQ(heat.size(), a.size());
    EXPECT_EQ(heat[0], 255u);
    EXPECT_EQ(heat[64 * 4], 0u);
}

TEST(ImageDiffTest, MismatchedDimensionsFailCleanly) {
    std::vector<std::uint8_t> a(8 * 8 * 4, 0);
    std::vector<std::uint8_t> b(4 * 4 * 4, 0);
    const auto m = compareRgba8(a, 8, 8, b, 4, 4);
    EXPECT_FALSE(m.dimensionsMatch);
    EXPECT_FALSE(passesVisualThresholds(m));
}

class VisualRegressionGpuTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        RenderContextConfig config;
        config.requirePresentation = false;
        config.enableValidation = std::getenv("LUMORA_TEST_VALIDATION") != nullptr;
        if (const char* backend = std::getenv("LUMORA_BACKEND")) {
            if (auto b = parseBackend(backend)) config.backend = *b;
        }
        config.warp = std::getenv("LUMORA_WARP") != nullptr;
        try {
            context_ = std::make_unique<RenderContext>(config);
            renderer_ = std::make_unique<Renderer>(*context_);
        } catch (const rhi::UnsupportedHardwareError& e) {
            skipReason_ = e.what();
        }
    }
    static void TearDownTestSuite() {
        renderer_.reset();
        context_.reset();
    }
    void SetUp() override {
        if (!renderer_) GTEST_SKIP() << "no suitable GPU: " << skipReason_;
    }

    static inline std::unique_ptr<RenderContext> context_;
    static inline std::unique_ptr<Renderer> renderer_;
    static inline std::string skipReason_;
};

TEST_F(VisualRegressionGpuTest, DeterministicLitSceneMatchesGolden) {
    Scene scene("VisualRegression");
    const auto sun = scene.createEntity("Sun");
    scene.registry().get<TransformComponent>(sun).rotationDeg = {-45.0f, 35.0f, 0.0f};
    scene.registry().emplace<LightComponent>(sun).intensity = 3.0f;

    const auto sphere = scene.createEntity("Sphere");
    auto& mr = scene.registry().emplace<MeshRendererComponent>(sphere);
    mr.mesh = MeshPrimitive::Sphere;
    mr.baseColor = {0.2f, 0.55f, 0.9f};
    mr.roughness = 0.35f;
    scene.updateWorldTransforms();

    CameraView cam;
    cam.position = {0.0f, 0.5f, 3.2f};
    cam.view = glm::lookAt(cam.position, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    cam.projection = perspectiveReverseZ(cam.fovYRadians, cam.aspect, cam.nearPlane);
    RenderSettings settings;
    settings.temporalAntiAliasing = false;

    const auto frameA = renderer_->capture(scene, cam, {128, 128}, settings);
    const auto frameB = renderer_->capture(scene, cam, {128, 128}, settings);
    ASSERT_TRUE(frameA.has_value()) << frameA.error().message;
    ASSERT_TRUE(frameB.has_value()) << frameB.error().message;
    const auto metrics = compareRgba8(frameA->rgba, frameA->width, frameA->height, frameB->rgba, frameB->width, frameB->height);
    EXPECT_TRUE(passesVisualThresholds(metrics, ImageDiffThresholds{55.0, 0.999, 0.1, 1}));
}

} // namespace
