#include "renderer/GpuParticles.hpp"

#include "renderer/GpuTypes.hpp"
#include "renderer/RenderContext.hpp"
#include "renderer/vulkan/VulkanCommon.hpp"
#include "scene/Scene.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace lumora::render {

namespace {

nvrhi::BufferHandle createStructuredBuffer(nvrhi::IDevice* gpu, std::uint64_t byteSize, std::uint32_t stride,
                                           bool isConstant, bool isIndirect, bool isUav,
                                           nvrhi::ResourceStates initialState, const char* name) {
    nvrhi::BufferDesc desc;
    desc.byteSize = std::max<std::uint64_t>(byteSize, 16u);
    desc.structStride = isConstant ? 0u : stride;
    desc.isConstantBuffer = isConstant;
    desc.isDrawIndirectArgs = isIndirect;
    desc.canHaveUAVs = isUav;
    desc.initialState = initialState;
    desc.keepInitialState = true;
    desc.debugName = name;
    nvrhi::BufferHandle buf = gpu->createBuffer(desc);
    if (!buf) {
        throw rhi::VulkanError(std::string("could not create GPU particle buffer ") + name,
                               VK_ERROR_OUT_OF_DEVICE_MEMORY);
    }
    return buf;
}

glm::vec3 srgbToLinear(const glm::vec3& c) {
    return glm::pow(glm::max(c, glm::vec3(0.0f)), glm::vec3(2.2f));
}

} // namespace

std::uint32_t nextPowerOfTwo(std::uint32_t n) noexcept {
    if (n <= 1u) return 1u;
    return std::bit_ceil(n);
}

void bitonicSortDescendingCpu(std::vector<GpuSortEntry>& entries) {
    const std::uint32_t n = static_cast<std::uint32_t>(entries.size());
    if (n < 2u || (n & (n - 1u)) != 0u) return;
    for (std::uint32_t k = 2u; k <= n; k <<= 1u) {
        for (std::uint32_t j = k >> 1u; j > 0u; j >>= 1u) {
            for (std::uint32_t i = 0u; i < n; ++i) {
                const std::uint32_t ixj = i ^ j;
                if (ixj > i) {
                    const bool descending = ((i & k) == 0u);
                    const bool swapNeeded =
                        descending ? (entries[i].depth < entries[ixj].depth) : (entries[i].depth > entries[ixj].depth);
                    if (swapNeeded) std::swap(entries[i], entries[ixj]);
                }
            }
        }
    }
}

void simulateGpuParticleStepCpu(GpuParticle& p, float gravity, float drag, float bounce, float dt,
                                const glm::vec3* collisionSurfacePos, const glm::vec3* collisionSurfaceNormal) {
    if (p.life <= 0.0f || p.age < 0.0f || p.age >= p.life) return;
    p.age += dt;
    if (p.age >= p.life) {
        p.life = 0.0f;
        p.age = -1.0f;
        return;
    }
    const float damping = std::exp(-std::max(drag, 0.0f) * dt);
    p.velocity = (p.velocity + glm::vec3(0.0f, -9.81f * gravity, 0.0f) * dt) * damping;
    glm::vec3 nextPos = p.position + p.velocity * dt;
    if (collisionSurfacePos != nullptr && collisionSurfaceNormal != nullptr) {
        const glm::vec3 n = glm::normalize(*collisionSurfaceNormal);
        const float signedDist = glm::dot(nextPos - *collisionSurfacePos, n);
        const float vn = glm::dot(p.velocity, n);
        if (signedDist < 0.0f && vn < 0.0f) {
            const float rest = std::clamp(bounce, 0.0f, 1.0f);
            const glm::vec3 vNormal = n * vn;
            const glm::vec3 vTangent = p.velocity - vNormal;
            p.velocity = vTangent * 0.85f - vNormal * rest;
            nextPos = *collisionSurfacePos + n * 0.03f;
        }
    }
    p.position = nextPos;
}

// ---- GpuParticleSystem -------------------------------------------------------------------------

GpuParticleSystem::GpuParticleSystem(RenderContext& ctx) : ctx_(ctx) {
    nvrhi::IDevice* gpu = ctx_.gpu();

    // Compute binding layout (Set 1 in shaders/gpu_particles.hlsl).
    nvrhi::BindingLayoutDesc compDesc;
    compDesc.visibility = nvrhi::ShaderType::Compute;
    compDesc.registerSpace = 1;
    compDesc.registerSpaceIsDescriptorSet = true;
    compDesc.bindingOffsets.setShaderResourceOffset(0)
        .setSamplerOffset(0)
        .setConstantBufferOffset(0)
        .setUnorderedAccessViewOffset(0);
    compDesc.bindings = {
        nvrhi::BindingLayoutItem::ConstantBuffer(0),
        nvrhi::BindingLayoutItem::StructuredBuffer_UAV(1),
        nvrhi::BindingLayoutItem::StructuredBuffer_UAV(2),
        nvrhi::BindingLayoutItem::StructuredBuffer_UAV(3),
        nvrhi::BindingLayoutItem::StructuredBuffer_UAV(4),
    };
    computeLayout_ = gpu->createBindingLayout(compDesc);
    if (!computeLayout_) {
        throw rhi::VulkanError("could not create GPU particle compute binding layout", VK_ERROR_INITIALIZATION_FAILED);
    }

    // Draw binding layout (Set 1 in shaders/particle_gpu.hlsl).
    nvrhi::BindingLayoutDesc drawDesc;
    drawDesc.visibility = nvrhi::ShaderType::AllGraphics;
    drawDesc.registerSpace = 1;
    drawDesc.registerSpaceIsDescriptorSet = true;
    drawDesc.bindingOffsets.setShaderResourceOffset(0)
        .setSamplerOffset(0)
        .setConstantBufferOffset(0)
        .setUnorderedAccessViewOffset(0);
    drawDesc.bindings = {
        nvrhi::BindingLayoutItem::ConstantBuffer(0),
        nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1),
        nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2),
    };
    drawLayout_ = gpu->createBindingLayout(drawDesc);
    if (!drawLayout_) {
        throw rhi::VulkanError("could not create GPU particle draw binding layout", VK_ERROR_INITIALIZATION_FAILED);
    }

    // Compute pipelines.
    auto makeComp = [&](const std::string& shader, const char* entry) {
        nvrhi::ComputePipelineDesc desc;
        desc.bindingLayouts = {ctx_.frameLayout(), ctx_.bindless().layout(), computeLayout_};
        desc.CS = ctx_.shaders().get(shader, entry);
        nvrhi::ComputePipelineHandle p = gpu->createComputePipeline(desc);
        if (!p) throw rhi::VulkanError("could not create compute pipeline " + shader, VK_ERROR_INITIALIZATION_FAILED);
        return p;
    };
    simPipeline_ = makeComp("gpu.particles.sim.comp", "CSSimulate");
    sortPipeline_ = makeComp("gpu.particles.sort.comp", "CSBitonicSort");
    finalizePipeline_ = makeComp("gpu.particles.finalize.comp", "CSFinalize");

    // Graphics pipelines (Alpha + Additive, depth-tested against HDR scene depth without depth write).
    auto makeDraw = [&](bool additive, const char* name) {
        nvrhi::GraphicsPipelineDesc desc;
        desc.VS = ctx_.shaders().get("particle.gpu.vert", "VSMain");
        desc.PS = ctx_.shaders().get("particle.gpu.frag", "PSMain");
        desc.bindingLayouts = {ctx_.frameLayout(), ctx_.bindless().layout(), drawLayout_};
        desc.primType = nvrhi::PrimitiveType::TriangleList;
        desc.renderState.rasterState.setCullMode(nvrhi::RasterCullMode::None)
            .setFrontCounterClockwise(true)
            .setDepthClipEnable(true);
        desc.renderState.depthStencilState.setDepthTestEnable(true)
            .setDepthWriteEnable(false)
            .setDepthFunc(nvrhi::ComparisonFunc::GreaterOrEqual)
            .setStencilEnable(false);
        auto& target = desc.renderState.blendState.targets[0];
        if (additive) {
            target.setBlendEnable(true)
                .setSrcBlend(nvrhi::BlendFactor::One)
                .setDestBlend(nvrhi::BlendFactor::One)
                .setBlendOp(nvrhi::BlendOp::Add)
                .setSrcBlendAlpha(nvrhi::BlendFactor::Zero)
                .setDestBlendAlpha(nvrhi::BlendFactor::One)
                .setBlendOpAlpha(nvrhi::BlendOp::Add);
        } else {
            target.setBlendEnable(true)
                .setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
                .setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
                .setBlendOp(nvrhi::BlendOp::Add)
                .setSrcBlendAlpha(nvrhi::BlendFactor::One)
                .setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha)
                .setBlendOpAlpha(nvrhi::BlendOp::Add);
        }
        nvrhi::FramebufferInfo info;
        info.colorFormats = {ctx_.hdrFormat()};
        info.depthFormat = ctx_.depthFormat();
        nvrhi::GraphicsPipelineHandle p = gpu->createGraphicsPipeline(desc, info);
        if (!p) throw rhi::VulkanError(std::string("could not create GPU particle pipeline ") + name, VK_ERROR_INITIALIZATION_FAILED);
        return p;
    };
    drawAlphaPipeline_ = makeDraw(false, "GpuParticlesAlpha");
    drawAdditivePipeline_ = makeDraw(true, "GpuParticlesAdditive");
}

GpuParticleSystem::~GpuParticleSystem() = default;

GpuParticleSystem::EmitterGpu& GpuParticleSystem::ensureEmitter(std::uint64_t slot, std::uint32_t capacity,
                                                                std::uint32_t sortCapacity, std::uint64_t frameIndex) {
    EmitterGpu& eg = emitters_[slot];
    eg.lastFrame = frameIndex;
    if (eg.capacity == capacity && eg.sortCapacity == sortCapacity && eg.particleBuffer) {
        return eg;
    }

    nvrhi::IDevice* gpu = ctx_.gpu();
    eg.capacity = capacity;
    eg.sortCapacity = sortCapacity;
    eg.burstDone = false;
    eg.emitAccumulator = 0.0f;

    eg.particleBuffer = createStructuredBuffer(
        gpu, static_cast<std::uint64_t>(capacity) * sizeof(GpuParticle), sizeof(GpuParticle),
        false, false, true, nvrhi::ResourceStates::UnorderedAccess, "GpuParticlesBuffer");
    eg.sortBuffer = createStructuredBuffer(
        gpu, static_cast<std::uint64_t>(sortCapacity) * sizeof(GpuSortEntry), sizeof(GpuSortEntry),
        false, false, true, nvrhi::ResourceStates::UnorderedAccess, "GpuParticleSortBuffer");
    eg.counterBuffer = createStructuredBuffer(
        gpu, sizeof(std::uint32_t) * 4ull, sizeof(std::uint32_t),
        false, false, true, nvrhi::ResourceStates::UnorderedAccess, "GpuParticleCounters");
    eg.indirectBuffer = createStructuredBuffer(
        gpu, sizeof(DrawIndirectCommand), sizeof(DrawIndirectCommand),
        false, true, true, nvrhi::ResourceStates::IndirectArgument, "GpuParticleIndirect");
    eg.constantsBuffer = createStructuredBuffer(
        gpu, sizeof(GpuEmitterConstants), 0u,
        true, false, false, nvrhi::ResourceStates::ConstantBuffer, "GpuParticleConstants");

    // Zero-initialize particle buffer so all slots start dead (life = 0).
    const std::vector<GpuParticle> zeroParticles(capacity);
    ctx_.upload([&](nvrhi::ICommandList* cmd) {
        cmd->writeBuffer(eg.particleBuffer, zeroParticles.data(), zeroParticles.size() * sizeof(GpuParticle));
        cmd->clearBufferUInt(eg.counterBuffer, 0u);
    });

    nvrhi::BindingSetDesc compSet;
    compSet.bindings = {
        nvrhi::BindingSetItem::ConstantBuffer(0, eg.constantsBuffer),
        nvrhi::BindingSetItem::StructuredBuffer_UAV(1, eg.particleBuffer),
        nvrhi::BindingSetItem::StructuredBuffer_UAV(2, eg.sortBuffer),
        nvrhi::BindingSetItem::StructuredBuffer_UAV(3, eg.counterBuffer),
        nvrhi::BindingSetItem::StructuredBuffer_UAV(4, eg.indirectBuffer),
    };
    eg.computeSet = gpu->createBindingSet(compSet, computeLayout_);

    nvrhi::BindingSetDesc drawSet;
    drawSet.bindings = {
        nvrhi::BindingSetItem::ConstantBuffer(0, eg.constantsBuffer),
        nvrhi::BindingSetItem::StructuredBuffer_SRV(1, eg.particleBuffer),
        nvrhi::BindingSetItem::StructuredBuffer_SRV(2, eg.sortBuffer),
    };
    eg.drawSet = gpu->createBindingSet(drawSet, drawLayout_);

    return eg;
}

std::vector<GpuParticleSystem::ActiveEmitter> GpuParticleSystem::prepare(const Scene& scene, const CameraView& camera,
                                                                         float dt, std::uint32_t depthBindlessIndex,
                                                                         std::uint64_t frameIndex) {
    std::vector<ActiveEmitter> active;
    const auto& reg = scene.registry();
    const glm::vec3 right(camera.view[0][0], camera.view[1][0], camera.view[2][0]);
    const glm::vec3 up(camera.view[0][1], camera.view[1][1], camera.view[2][1]);
    const glm::vec3 forward(-camera.view[0][2], -camera.view[1][2], -camera.view[2][2]);
    const float clampedDt = std::clamp(dt, 0.0f, 0.1f);

    for (auto [e, emitter] : reg.view<ParticleEmitterComponent>().each()) {
        if (!emitter.gpuSimulation) continue;
        const std::uint32_t capacity = static_cast<std::uint32_t>(std::clamp(emitter.maxParticles, 1, 65536));
        const bool sortDepth = emitter.sortBackToFront && emitter.blend == ParticleBlend::Alpha;
        // Cap bitonic sort power-of-two size to keep frame time bounded (up to 65536).
        const std::uint32_t sortCapacity = sortDepth ? nextPowerOfTwo(capacity) : capacity;
        const std::uint64_t slot =
            (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&scene)) * 0x9E3779B97F4A7C15ull) ^
            static_cast<std::uint64_t>(entt::to_integral(e));

        EmitterGpu& eg = ensureEmitter(slot, capacity, sortCapacity, frameIndex);
        std::uint32_t emitCount = 0;
        if (!eg.burstDone) {
            eg.burstDone = true;
            if (emitter.burst > 0) emitCount += static_cast<std::uint32_t>(emitter.burst);
        }
        if (emitter.playing && emitter.rate > 0.0f && clampedDt > 0.0f) {
            eg.emitAccumulator += emitter.rate * clampedDt;
            const auto whole = static_cast<std::uint32_t>(eg.emitAccumulator);
            eg.emitAccumulator -= static_cast<float>(whole);
            emitCount += whole;
        }
        if (const auto* st = reg.try_get<ParticleStateComponent>(e); st != nullptr && st->requested > 0) {
            emitCount += static_cast<std::uint32_t>(st->requested);
        }
        emitCount = std::min(emitCount, capacity);
        eg.frameSeed += 1u;

        const auto* wt = reg.try_get<WorldTransformComponent>(e);
        const glm::mat4 world = wt != nullptr ? wt->matrix : glm::mat4(1.0f);

        std::uint32_t flags = 0u;
        if (emitter.worldSpace) flags |= kGpuParticleFlagWorldSpace;
        if (emitter.depthCollision) flags |= kGpuParticleFlagDepthCollision;
        if (sortDepth) flags |= kGpuParticleFlagSortDepth;
        if (emitter.blend == ParticleBlend::Additive) flags |= kGpuParticleFlagAdditive;

        ActiveEmitter item;
        item.slot = slot;
        item.additive = emitter.blend == ParticleBlend::Additive;
        item.sortDepth = sortDepth;
        item.capacity = capacity;
        item.sortCapacity = sortCapacity;
        item.emitCount = emitCount;

        GpuEmitterConstants& c = item.constants;
        c.emitterWorld = world;
        c.startColorIntensity = glm::vec4(srgbToLinear(emitter.startColor) * emitter.intensity, emitter.startAlpha);
        c.endColorIntensity = glm::vec4(srgbToLinear(emitter.endColor) * emitter.intensity, emitter.endAlpha);
        c.sizeLife = glm::vec4(emitter.startSize, emitter.endSize, std::max(emitter.lifetime, 0.01f), emitter.lifetimeVariation);
        c.motion = glm::vec4(emitter.speed, emitter.speedVariation, glm::radians(emitter.spreadDeg), emitter.shapeSize);
        c.physics = glm::vec4(-9.81f * emitter.gravity, emitter.drag, std::clamp(emitter.bounce, 0.0f, 1.0f), clampedDt);
        c.cameraRight = glm::vec4(right, std::bit_cast<float>(depthBindlessIndex));
        c.cameraUp = glm::vec4(up, std::bit_cast<float>(static_cast<std::uint32_t>(emitter.shape)));
        c.cameraForward = glm::vec4(forward, std::bit_cast<float>(flags));
        c.counts = glm::uvec4(capacity, sortCapacity, emitCount, eg.frameSeed);
        active.push_back(item);
    }

    // Prune GPU buffers of removed emitters.
    std::erase_if(emitters_, [&](const auto& pair) { return pair.second.lastFrame + 180u < frameIndex; });
    return active;
}

void GpuParticleSystem::dispatchCompute(nvrhi::ICommandList* cmd, nvrhi::IBindingSet* frameBindings,
                                        const std::vector<ActiveEmitter>& emitters) {
    if (emitters.empty()) return;
    nvrhi::IDescriptorTable* bindlessTable = ctx_.bindless().table();

    for (const ActiveEmitter& item : emitters) {
        auto it = emitters_.find(item.slot);
        if (it == emitters_.end()) continue;
        EmitterGpu& eg = it->second;

        cmd->writeBuffer(eg.constantsBuffer, &item.constants, sizeof(item.constants));
        cmd->clearBufferUInt(eg.counterBuffer, 0u);

        // 1. Emit + simulate + depth-buffer collision.
        {
            nvrhi::ComputeState state;
            state.pipeline = simPipeline_;
            state.bindings = {frameBindings, bindlessTable, eg.computeSet};
            cmd->setComputeState(state);
            const PushConstants pc{};
            cmd->setPushConstants(&pc, sizeof(pc));
            cmd->dispatch((item.sortCapacity + 63u) / 64u, 1u, 1u);
        }

        // 2. Optional GPU Bitonic Sort (far-to-near for alpha-blended particles).
        if (item.sortDepth && item.sortCapacity >= 2u) {
            nvrhi::ComputeState state;
            state.pipeline = sortPipeline_;
            state.bindings = {frameBindings, bindlessTable, eg.computeSet};
            cmd->setComputeState(state);
            const std::uint32_t groups = (item.sortCapacity + 63u) / 64u;
            for (std::uint32_t k = 2u; k <= item.sortCapacity; k <<= 1u) {
                for (std::uint32_t j = k >> 1u; j > 0u; j >>= 1u) {
                    cmd->setBufferState(eg.sortBuffer, nvrhi::ResourceStates::UnorderedAccess);
                    cmd->commitBarriers();
                    PushConstants pc{};
                    pc.index0 = j;
                    pc.index1 = k;
                    cmd->setPushConstants(&pc, sizeof(pc));
                    cmd->dispatch(groups, 1u, 1u);
                }
            }
        }

        // 3. Finalize indirect draw command (vertexCount = aliveCount * 6).
        {
            cmd->setBufferState(eg.counterBuffer, nvrhi::ResourceStates::UnorderedAccess);
            cmd->setBufferState(eg.indirectBuffer, nvrhi::ResourceStates::UnorderedAccess);
            cmd->commitBarriers();
            nvrhi::ComputeState state;
            state.pipeline = finalizePipeline_;
            state.bindings = {frameBindings, bindlessTable, eg.computeSet};
            cmd->setComputeState(state);
            const PushConstants pc{};
            cmd->setPushConstants(&pc, sizeof(pc));
            cmd->dispatch(1u, 1u, 1u);
        }
    }
}

void GpuParticleSystem::draw(nvrhi::ICommandList* cmd, nvrhi::IFramebuffer* framebuffer,
                             const nvrhi::ViewportState& viewport, nvrhi::IBindingSet* frameBindings,
                             const std::vector<ActiveEmitter>& emitters) {
    if (emitters.empty()) return;
    nvrhi::IDescriptorTable* bindlessTable = ctx_.bindless().table();

    auto drawPass = [&](bool additivePass) {
        for (const ActiveEmitter& item : emitters) {
            if (item.additive != additivePass) continue;
            auto it = emitters_.find(item.slot);
            if (it == emitters_.end()) continue;
            EmitterGpu& eg = it->second;

            nvrhi::GraphicsState state;
            state.pipeline = additivePass ? drawAdditivePipeline_ : drawAlphaPipeline_;
            state.framebuffer = framebuffer;
            state.viewport = viewport;
            state.bindings = {frameBindings, bindlessTable, eg.drawSet};
            state.indirectParams = eg.indirectBuffer;
            cmd->setGraphicsState(state);
            PushConstants pc{};
            pc.flags = additivePass ? 1u : 0u;
            cmd->setPushConstants(&pc, sizeof(pc));
            cmd->drawIndirect(0u);
        }
    };
    drawPass(false);  // Alpha-blended (sorted far-to-near) first
    drawPass(true);   // Additive emitters on top
}

} // namespace lumora::render
