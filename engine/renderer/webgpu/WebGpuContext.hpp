#pragma once

#include "core/Error.hpp"
#include "scene/Camera.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lumora {
class Scene;
}

namespace lumora::render::webgpu {

/// Whether this build has the native WebGPU back end (Dawn or Emscripten emdawnwebgpu).
[[nodiscard]] bool compiledIn() noexcept;

struct Options {
    bool validation = false;
    bool highPerformance = true;
    std::string canvasSelector = "#canvas";  // Emscripten HTML5 target canvas
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
};

struct Capabilities {
    std::string adapterName = "WebGPU";
    std::uint32_t maxTextureDimension2D = 8192;
    std::uint32_t maxTextureArrayLayers = 256;
    std::uint32_t maxUniformBufferBindingSize = 65536;
    std::uint32_t maxBindGroups = 4;
    bool supportsTimestampQuery = false;
    bool supportsFloat32Filterable = false;
    /// WebGPU subset uses 4-cascade shadow maps (no VSM) and texture arrays (no bindless).
    bool useCascadedShadows = true;
    bool useTextureArrays = true;
};

/// WGSL-aligned frame uniform buffer (std140 / WebGPU uniform buffer layout).
struct alignas(16) FrameUniforms {
    glm::mat4 viewProjection{1.0f};
    glm::mat4 invViewProjection{1.0f};
    glm::vec4 cameraPosAndExposure{0.0f, 0.0f, 0.0f, 1.0f};
    glm::vec4 sunDirAndIntensity{0.0f, -1.0f, 0.0f, 3.0f};
    glm::vec4 sunColorAndAmbient{1.0f, 0.98f, 0.94f, 0.35f};
    glm::vec4 skyZenith{0.07f, 0.20f, 0.56f, 1.0f};
    glm::vec4 skyHorizon{0.56f, 0.67f, 0.82f, 1.0f};
    glm::vec4 viewportAndTime{1280.0f, 720.0f, 0.0f, 0.0f};
};
static_assert(sizeof(FrameUniforms) % 16 == 0, "WebGPU FrameUniforms must be 16-byte aligned");

/// WGSL-aligned per-object draw uniform block.
struct alignas(16) ObjectUniforms {
    glm::mat4 world{1.0f};
    glm::mat4 normalMatrix{1.0f};
    glm::vec4 baseColor{1.0f};
    glm::vec4 pbrParams{0.0f, 0.5f, 1.0f, 0.0f};  // metallic, roughness, ao, textureLayer
    glm::vec4 emissive{0.0f};
};
static_assert(sizeof(ObjectUniforms) % 16 == 0, "WebGPU ObjectUniforms must be 16-byte aligned");

/// Draw list built from a Scene + CameraView for the WebGPU forward pass (cascaded shadows + PBR + sky + tonemap).
struct RenderPlan {
    FrameUniforms frame;
    std::vector<ObjectUniforms> opaqueObjects;
    std::vector<ObjectUniforms> transparentObjects;
};

/// Thin WebGPU graphics context (Dawn on desktop, emdawnwebgpu on Emscripten).
/// Provides WGSL shader validation and scene render-plan preparation on all platforms.
class Context {
public:
    explicit Context(const Options& options);
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    [[nodiscard]] bool isDeviceReady() const noexcept;
    [[nodiscard]] const Capabilities& capabilities() const noexcept { return caps_; }
    void resize(std::uint32_t width, std::uint32_t height);

    /// Builds the WebGPU-compatible forward draw plan (opaque + back-to-front transparent).
    [[nodiscard]] static RenderPlan buildRenderPlan(const Scene& scene, const CameraView& camera,
                                                    std::uint32_t width, std::uint32_t height,
                                                    double timeSeconds);

    /// Basic structural validation for WGSL shader source (entry points, balanced braces).
    [[nodiscard]] static Result<> validateWgslSource(std::string_view wgsl);

    /// Submits a prepared render plan to the WebGPU queue (no-op if device not initialized).
    [[nodiscard]] Result<> submitFrame(const RenderPlan& plan);

private:
    struct Impl;
    Options options_;
    Capabilities caps_;
    std::unique_ptr<Impl> impl_;
};

} // namespace lumora::render::webgpu
