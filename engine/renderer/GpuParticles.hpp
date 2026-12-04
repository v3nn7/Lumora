#pragma once

#include "scene/Camera.hpp"
#include "scene/Components.hpp"

#include <entt/entity/entity.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace lumora {
class Scene;
}

namespace lumora::render {

class RenderContext;

inline constexpr std::uint32_t kGpuParticleFlagWorldSpace     = 1u;
inline constexpr std::uint32_t kGpuParticleFlagDepthCollision = 2u;
inline constexpr std::uint32_t kGpuParticleFlagSortDepth      = 4u;
inline constexpr std::uint32_t kGpuParticleFlagAdditive       = 8u;

/// Matches shaders/gpu_particles.hlsl & shaders/particle_gpu.hlsl byte-for-byte.
struct alignas(16) GpuParticle {
    glm::vec3 position{0.0f};
    float age = -1.0f;
    glm::vec3 velocity{0.0f};
    float life = 0.0f;
};
static_assert(sizeof(GpuParticle) == 32);

struct GpuSortEntry {
    float depth = -1e30f;
    std::uint32_t particleIndex = 0xFFFFFFFFu;
};
static_assert(sizeof(GpuSortEntry) == 8);

struct DrawIndirectCommand {
    std::uint32_t vertexCount = 0;
    std::uint32_t instanceCount = 1;
    std::uint32_t startVertexLocation = 0;
    std::uint32_t startInstanceLocation = 0;
};
static_assert(sizeof(DrawIndirectCommand) == 16);

struct GpuEmitterConstants {
    glm::mat4 emitterWorld{1.0f};
    glm::vec4 startColorIntensity{1.0f};
    glm::vec4 endColorIntensity{1.0f};
    glm::vec4 sizeLife{0.25f, 0.6f, 2.0f, 0.3f};
    glm::vec4 motion{2.0f, 0.3f, 0.436f, 0.2f};
    glm::vec4 physics{0.0f, 0.0f, 0.45f, 1.0f / 60.0f};
    glm::vec4 cameraRight{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec4 cameraUp{0.0f, 1.0f, 0.0f, 0.0f};
    glm::vec4 cameraForward{0.0f, 0.0f, -1.0f, 0.0f};
    glm::uvec4 counts{0u, 0u, 0u, 1u};
};
static_assert(sizeof(GpuEmitterConstants) == 208);

/// CPU reference helpers matching shaders/gpu_particles.hlsl for deterministic unit testing.
[[nodiscard]] std::uint32_t nextPowerOfTwo(std::uint32_t n) noexcept;
void bitonicSortDescendingCpu(std::vector<GpuSortEntry>& entries);
/// Simulates one step of a GPU particle on CPU, including depth-surface bounce reflection.
void simulateGpuParticleStepCpu(GpuParticle& p, float gravity, float drag, float bounce, float dt,
                                const glm::vec3* collisionSurfacePos = nullptr,
                                const glm::vec3* collisionSurfaceNormal = nullptr);

/// GPU Compute Particle System: manages persistent per-emitter GPU structured buffers,
/// dispatches compute emit/simulate/depth-collide/bitonic-sort/finalize passes, and draws
/// sorted camera-facing particle billboards via DrawIndirect with zero CPU readback.
class GpuParticleSystem {
public:
    explicit GpuParticleSystem(RenderContext& ctx);
    ~GpuParticleSystem();
    GpuParticleSystem(const GpuParticleSystem&) = delete;
    GpuParticleSystem& operator=(const GpuParticleSystem&) = delete;

    struct ActiveEmitter {
        std::uint64_t slot = 0;
        bool additive = false;
        bool sortDepth = false;
        std::uint32_t capacity = 0;
        std::uint32_t sortCapacity = 0;
        std::uint32_t emitCount = 0;
        GpuEmitterConstants constants{};
    };

    /// Collects all emitters in `scene` with `gpuSimulation == true`, advances emission accumulators,
    /// and prepares per-frame constants. Returns the list of active GPU emitters to simulate & draw.
    [[nodiscard]] std::vector<ActiveEmitter> prepare(const Scene& scene, const CameraView& camera, float dt,
                                                     std::uint32_t depthBindlessIndex, std::uint64_t frameIndex);

    /// Dispatches CSSimulate -> (optional CSBitonicSort) -> CSFinalize for all active emitters.
    void dispatchCompute(nvrhi::ICommandList* cmd, nvrhi::IBindingSet* frameBindings,
                         const std::vector<ActiveEmitter>& emitters);

    /// Draws all active GPU emitters using DrawIndirect into the active HDR framebuffer.
    void draw(nvrhi::ICommandList* cmd, nvrhi::IFramebuffer* framebuffer, const nvrhi::ViewportState& viewport,
              nvrhi::IBindingSet* frameBindings, const std::vector<ActiveEmitter>& emitters);

    [[nodiscard]] std::size_t activeEmitterCount() const noexcept { return emitters_.size(); }

private:
    struct EmitterGpu {
        std::uint32_t capacity = 0;
        std::uint32_t sortCapacity = 0;
        float emitAccumulator = 0.0f;
        bool burstDone = false;
        std::uint32_t frameSeed = 1;
        std::uint64_t lastFrame = 0;
        nvrhi::BufferHandle particleBuffer;
        nvrhi::BufferHandle sortBuffer;
        nvrhi::BufferHandle counterBuffer;
        nvrhi::BufferHandle indirectBuffer;
        nvrhi::BufferHandle constantsBuffer;
        nvrhi::BindingSetHandle computeSet;
        nvrhi::BindingSetHandle drawSet;
    };

    EmitterGpu& ensureEmitter(std::uint64_t slot, std::uint32_t capacity, std::uint32_t sortCapacity,
                              std::uint64_t frameIndex);

    RenderContext& ctx_;
    nvrhi::BindingLayoutHandle computeLayout_;
    nvrhi::BindingLayoutHandle drawLayout_;
    nvrhi::ComputePipelineHandle simPipeline_;
    nvrhi::ComputePipelineHandle sortPipeline_;
    nvrhi::ComputePipelineHandle finalizePipeline_;
    nvrhi::GraphicsPipelineHandle drawAlphaPipeline_;
    nvrhi::GraphicsPipelineHandle drawAdditivePipeline_;
    std::unordered_map<std::uint64_t, EmitterGpu> emitters_;
};

} // namespace lumora::render
