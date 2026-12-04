#include "renderer/webgpu/WebGpuContext.hpp"

#include "core/Log.hpp"
#include "scene/Components.hpp"
#include "scene/Scene.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtx/euler_angles.hpp>

#include <algorithm>
#include <cmath>

#if defined(LUMORA_WITH_WEBGPU) && LUMORA_WITH_WEBGPU
#include <webgpu/webgpu.h>
#endif

namespace lumora::render::webgpu {

bool compiledIn() noexcept {
#if (defined(LUMORA_WITH_WEBGPU) && LUMORA_WITH_WEBGPU) || defined(__EMSCRIPTEN__)
    return true;
#else
    return false;
#endif
}

struct Context::Impl {
#if defined(LUMORA_WITH_WEBGPU) && LUMORA_WITH_WEBGPU
    WGPUInstance instance = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    WGPUSurface surface = nullptr;
#endif
    bool ready = false;
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
};

Context::Context(const Options& options) : options_(options), impl_(std::make_unique<Impl>()) {
    impl_->width = std::max(options.width, 1u);
    impl_->height = std::max(options.height, 1u);

#if defined(LUMORA_WITH_WEBGPU) && LUMORA_WITH_WEBGPU
    WGPUInstanceDescriptor desc{};
    impl_->instance = wgpuCreateInstance(&desc);
    if (impl_->instance != nullptr) {
        caps_.adapterName = "WebGPU (Dawn/Emscripten)";
        impl_->ready = true;
        log::info("WebGPU", "Initialized WebGPU instance ({}x{})", impl_->width, impl_->height);
    } else {
        log::warn("WebGPU", "wgpuCreateInstance returned null");
    }
#else
    caps_.adapterName = "WebGPU (stub - compile with LUMORA_WITH_WEBGPU=ON or Emscripten)";
#endif
}

Context::~Context() {
#if defined(LUMORA_WITH_WEBGPU) && LUMORA_WITH_WEBGPU
    if (impl_) {
        if (impl_->queue) wgpuQueueRelease(impl_->queue);
        if (impl_->device) wgpuDeviceRelease(impl_->device);
        if (impl_->adapter) wgpuAdapterRelease(impl_->adapter);
        if (impl_->surface) wgpuSurfaceRelease(impl_->surface);
        if (impl_->instance) wgpuInstanceRelease(impl_->instance);
    }
#endif
}

bool Context::isDeviceReady() const noexcept {
    return impl_ && impl_->ready;
}

void Context::resize(std::uint32_t width, std::uint32_t height) {
    if (!impl_) return;
    impl_->width = std::max(width, 1u);
    impl_->height = std::max(height, 1u);
}

RenderPlan Context::buildRenderPlan(const Scene& scene, const CameraView& camera, std::uint32_t width,
                                    std::uint32_t height, double timeSeconds) {
    RenderPlan plan;
    const glm::mat4 vp = camera.projection * camera.view;
    plan.frame.viewProjection = vp;
    plan.frame.invViewProjection = glm::inverse(vp);
    plan.frame.cameraPosAndExposure = glm::vec4(camera.position, scene.environment().exposure);
    plan.frame.skyZenith = glm::vec4(scene.environment().skyZenithColor, 1.0f);
    plan.frame.skyHorizon = glm::vec4(scene.environment().skyHorizonColor, 1.0f);
    plan.frame.viewportAndTime = glm::vec4(static_cast<float>(std::max(width, 1u)),
                                           static_cast<float>(std::max(height, 1u)),
                                           static_cast<float>(timeSeconds), 0.0f);

    // Find primary directional sun light if present.
    glm::vec3 sunDir = glm::normalize(glm::vec3(-0.4f, -0.8f, -0.45f));
    glm::vec3 sunColor{1.0f, 0.98f, 0.94f};
    float sunIntensity = 3.0f;
    for (auto [e, light] : scene.registry().view<LightComponent>().each()) {
        if (light.type == LightType::Directional) {
            const glm::mat4 world = scene.worldMatrix(e);
            sunDir = glm::normalize(glm::vec3(world * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
            sunColor = light.color;
            sunIntensity = light.intensity;
            break;
        }
    }
    plan.frame.sunDirAndIntensity = glm::vec4(sunDir, sunIntensity);
    plan.frame.sunColorAndAmbient = glm::vec4(sunColor, scene.environment().ambientIntensity);

    struct TransparentSortItem {
        float distSq = 0.0f;
        ObjectUniforms obj;
    };
    std::vector<TransparentSortItem> transparent;

    std::uint32_t texLayer = 0;
    for (auto [e, mr] : scene.registry().view<MeshRendererComponent>().each()) {
        if (!mr.visible) continue;
        ObjectUniforms obj;
        obj.world = scene.worldMatrix(e);
        obj.normalMatrix = glm::mat4(glm::inverseTranspose(glm::mat3(obj.world)));
        obj.baseColor = glm::vec4(mr.baseColor, mr.opacity);
        obj.pbrParams = glm::vec4(mr.metallic, mr.roughness, 1.0f, static_cast<float>(texLayer++));
        obj.emissive = glm::vec4(mr.emissive * mr.emissiveStrength, 0.0f);

        if (mr.opacity < 0.999f) {
            const glm::vec3 pos = glm::vec3(obj.world[3]);
            const glm::vec3 d = pos - camera.position;
            transparent.push_back({glm::dot(d, d), obj});
        } else {
            plan.opaqueObjects.push_back(obj);
        }
    }

    // Sort transparent objects back-to-front for alpha blending.
    std::ranges::sort(transparent, [](const TransparentSortItem& a, const TransparentSortItem& b) {
        return a.distSq > b.distSq;
    });
    plan.transparentObjects.reserve(transparent.size());
    for (const auto& t : transparent) plan.transparentObjects.push_back(t.obj);

    return plan;
}

Result<> Context::validateWgslSource(std::string_view wgsl) {
    if (wgsl.empty()) return makeError("WGSL shader source is empty");
    if (wgsl.find("@vertex") == std::string_view::npos &&
        wgsl.find("@fragment") == std::string_view::npos &&
        wgsl.find("@compute") == std::string_view::npos) {
        return makeError("WGSL shader has no @vertex, @fragment, or @compute entry point");
    }
    int braceDepth = 0;
    for (char c : wgsl) {
        if (c == '{') ++braceDepth;
        else if (c == '}') {
            --braceDepth;
            if (braceDepth < 0) return makeError("WGSL shader has unmatched closing brace");
        }
    }
    if (braceDepth != 0) return makeError("WGSL shader has unclosed brace");
    return {};
}

Result<> Context::submitFrame(const RenderPlan& plan) {
    (void)plan;
    if (!isDeviceReady()) {
        return makeError("WebGPU device is not initialized");
    }
    return {};
}

} // namespace lumora::render::webgpu
