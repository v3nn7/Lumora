// Particles and post-processing: sun shafts, TAA, depth of field, motion blur, exposure, bloom, tone mapping and FXAA (see SceneRendererFrame.hpp).
#include "renderer/SceneRenderer.hpp"
#include "renderer/SceneRendererFrame.hpp"

#include "assets/GltfImporter.hpp"

#include "assets/AssetLibrary.hpp"
#include "assets/Material.hpp"
#include "assets/MaterialGraph.hpp"
#include "assets/MeshLod.hpp"

#include "core/FileSystem.hpp"
#include "core/JobSystem.hpp"
#include "core/Log.hpp"
#include "renderer/FrameResources.hpp"
#include "renderer/GpuParticles.hpp"
#include "renderer/GpuTypes.hpp"
#include "renderer/LightGrid.hpp"
#include "renderer/LightProbes.hpp"
#include "renderer/RenderContext.hpp"
#include "scene/Landscape.hpp"
#include "scene/Scene.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_access.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <span>
#include <string>


namespace lumora::render {

void SceneRenderer::addSprites2D(SceneFrame& f) {
    nvrhi::IDevice* gpu = f.gpu;
    SceneDrawStats& stats = f.stats;
    const auto& reg = f.reg;
    const RenderSettings& settings = f.settings;
    RenderGraph& graph = f.graph;
    FrameResources& frame = f.frame;
    const DrawState stateFor = f.stateFor;
    const RGImage hdr = f.hdr;
    const RGImage depth = f.depth;

    struct SpriteQuad {
        std::int32_t sortingLayer = 0;
        std::int32_t orderInLayer = 0;
        float worldZ = 0.0f;
        std::uint32_t texture = kNoTexture;
        std::uint32_t normalTexture = kNoTexture;
        std::uint32_t flags = 0;
        std::array<ParticleVertex, 6> verts;
    };

    auto toLinear = [](const glm::vec3& srgb) { return glm::pow(glm::max(srgb, glm::vec3(0.0f)), glm::vec3(2.2f)); };
    auto resolveTex = [&](const std::string& key, TextureKind kind = TextureKind::Color) -> std::uint32_t {
        if (key.empty() || settings.assets == nullptr) return kNoTexture;
        return ctx_.textures().index(*settings.assets, key, kind, settings.blockOnAssets);
    };
    auto makeFlags = [&](bool receiveLight, float normalStrength) -> std::uint32_t {
        if (!f.hasLights2D || !receiveLight) return 0u;
        const std::uint32_t lc = std::min(f.light2dCount, 127u);
        const std::uint32_t sc = std::min(f.shadow2dSegCount, 255u);
        const std::uint32_t ns = static_cast<std::uint32_t>(std::clamp(std::lround(normalStrength * 256.0f), 0l, 65535l));
        return 1u | (lc << 1u) | (sc << 8u) | (ns << 16u);
    };

    std::vector<SpriteQuad> quads;
    const Frustum frustum = Frustum::fromViewProjection(f.fc.viewProjection);
    const bool cull2D = settings.frustumCulling;
    const glm::vec2 camXY(f.camera.position.x, f.camera.position.y);
    const float timeSec = static_cast<float>(f.timeSeconds);

    // 1. SpriteRendererComponent entities (with optional Parallax2DComponent & 2D Normal Map)
    for (auto [e, sp, wt] : reg.view<SpriteRendererComponent, WorldTransformComponent>().each()) {
        if (!sp.visible || sp.opacity <= 0.001f) continue;
        const float hw = std::max(sp.size.x, 0.001f) * 0.5f;
        const float hh = std::max(sp.size.y, 0.001f) * 0.5f;
        float u0 = sp.uvRect.x, v0 = sp.uvRect.y, u1 = sp.uvRect.z, v1 = sp.uvRect.w;
        if (sp.flipX) std::swap(u0, u1);
        if (sp.flipY) std::swap(v0, v1);
        const glm::vec4 col(toLinear(sp.color), std::clamp(sp.opacity, 0.0f, 1.0f));
        const std::uint32_t albedoTex = resolveTex(sp.texture, TextureKind::Color);
        const std::uint32_t normTex = resolveTex(sp.normalTexture, TextureKind::Normal);
        const std::uint32_t qFlags = makeFlags(sp.receiveLight2D, sp.normalStrength);

        auto emitQuad = [&](const glm::mat4& m) {
            if (cull2D) {
                const glm::vec3 center(m[3]);
                const glm::vec3 ext = glm::abs(glm::vec3(m[0])) * hw + glm::abs(glm::vec3(m[1])) * hh + glm::vec3(0.05f);
                if (!frustum.intersectsAabb(center, ext)) return;
            }
            const glm::vec3 p00 = glm::vec3(m * glm::vec4(-hw, -hh, 0.0f, 1.0f));
            const glm::vec3 p10 = glm::vec3(m * glm::vec4(hw, -hh, 0.0f, 1.0f));
            const glm::vec3 p11 = glm::vec3(m * glm::vec4(hw, hh, 0.0f, 1.0f));
            const glm::vec3 p01 = glm::vec3(m * glm::vec4(-hw, hh, 0.0f, 1.0f));
            SpriteQuad q;
            q.sortingLayer = sp.sortingLayer;
            q.orderInLayer = sp.orderInLayer;
            q.worldZ = m[3][2];
            q.texture = albedoTex;
            q.normalTexture = normTex;
            q.flags = qFlags;
            q.verts = {
                ParticleVertex{p00, {u0, v1}, col}, ParticleVertex{p10, {u1, v1}, col}, ParticleVertex{p11, {u1, v0}, col},
                ParticleVertex{p00, {u0, v1}, col}, ParticleVertex{p11, {u1, v0}, col}, ParticleVertex{p01, {u0, v0}, col},
            };
            quads.push_back(q);
        };

        if (const auto* px = reg.try_get<Parallax2DComponent>(e)) {
            glm::mat4 baseM = wt.matrix;
            glm::vec2 shift = camXY * (glm::vec2(1.0f) - px->factor) + px->scrollSpeed * timeSec;
            const float tw = std::max(px->tileWidth, 0.1f);
            const float th = std::max(px->tileHeight, 0.1f);
            if (px->repeatX) {
                const float relX = (baseM[3][0] + shift.x) - camXY.x;
                shift.x -= std::floor(relX / tw + 0.5f) * tw;
            }
            if (px->repeatY) {
                const float relY = (baseM[3][1] + shift.y) - camXY.y;
                shift.y -= std::floor(relY / th + 0.5f) * th;
            }
            const int rxMin = px->repeatX ? -1 : 0, rxMax = px->repeatX ? 1 : 0;
            const int ryMin = px->repeatY ? -1 : 0, ryMax = px->repeatY ? 1 : 0;
            for (int iy = ryMin; iy <= ryMax; ++iy) {
                for (int ix = rxMin; ix <= rxMax; ++ix) {
                    glm::mat4 tm = baseM;
                    tm[3][0] += shift.x + static_cast<float>(ix) * tw;
                    tm[3][1] += shift.y + static_cast<float>(iy) * th;
                    emitQuad(tm);
                }
            }
        } else {
            emitQuad(wt.matrix);
        }
    }

    // 2. TilemapComponent grids (cached decoded tiles + frustum/ortho visible-window culling)
    const std::uint32_t tileFlags = makeFlags(true, 1.0f);
    std::erase_if(tilemapCache_, [&](const auto& item) { return item.second.lastFrame + 300 < frameCounter_; });
    for (auto [e, tm, wt] : reg.view<TilemapComponent, WorldTransformComponent>().each()) {
        if (tm.width <= 0 || tm.height <= 0) continue;
        const float cell = std::max(tm.cellSize, 0.05f);
        const glm::mat4& m = wt.matrix;
        if (cull2D) {
            const float halfW = static_cast<float>(tm.width) * cell * 0.5f;
            const float halfH = static_cast<float>(tm.height) * cell * 0.5f;
            const glm::vec3 center = glm::vec3(m * glm::vec4(halfW, halfH, 0.0f, 1.0f));
            const glm::vec3 ext = glm::abs(glm::vec3(m[0])) * halfW + glm::abs(glm::vec3(m[1])) * halfH + glm::vec3(0.05f);
            if (!frustum.intersectsAabb(center, ext)) continue;
        }

        // Cache decoded tile IDs keyed by (scene, entity) + FNV-1a hash of tm.tilesCsv string.
        std::uint64_t dataHash = 1469598103934665603ull;
        for (unsigned char ch : tm.tilesCsv) dataHash = (dataHash ^ ch) * 1099511628211ull;
        const std::uint64_t tmKey = (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&f.scene)) * 0x9E3779B97F4A7C15ull) ^
                                    static_cast<std::uint64_t>(entt::to_integral(e));
        auto& tmCache = tilemapCache_[tmKey];
        if (tmCache.hash != dataHash || tmCache.width != tm.width || tmCache.height != tm.height || tmCache.tiles.empty()) {
            tmCache.hash = dataHash;
            tmCache.width = tm.width;
            tmCache.height = tm.height;
            tmCache.tiles = tm.decodeTiles();
        }
        tmCache.lastFrame = frameCounter_;
        const auto& tiles = tmCache.tiles;

        const std::uint32_t tex = resolveTex(tm.tilesetTexture);
        const std::int32_t cols = std::max(tm.tileColumns, 1);
        const std::int32_t rows = std::max(tm.tileRows, 1);
        const float du = 1.0f / static_cast<float>(cols);
        const float dv = 1.0f / static_cast<float>(rows);
        const glm::vec4 baseCol(toLinear(tm.tint), 1.0f);

        std::int32_t minX = 0, maxX = tm.width - 1;
        std::int32_t minY = 0, maxY = tm.height - 1;
        // When orthographic and axis-aligned, restrict the loop directly to the visible tile window.
        if (cull2D && f.camera.orthographic && std::abs(m[0][1]) < 1e-4f && std::abs(m[1][0]) < 1e-4f &&
            std::abs(m[0][0]) > 1e-4f && std::abs(m[1][1]) > 1e-4f) {
            const float viewHalfH = f.camera.orthoSize * 1.05f;
            const float viewHalfW = viewHalfH * std::max(f.camera.aspect, 0.1f);
            const float worldMinX = f.camera.position.x - viewHalfW;
            const float worldMaxX = f.camera.position.x + viewHalfW;
            const float worldMinY = f.camera.position.y - viewHalfH;
            const float worldMaxY = f.camera.position.y + viewHalfH;
            const float invScaleX = 1.0f / (m[0][0] * cell);
            const float invScaleY = 1.0f / (m[1][1] * cell);
            const float lx0 = (worldMinX - m[3][0]) * invScaleX;
            const float lx1 = (worldMaxX - m[3][0]) * invScaleX;
            const float ly0 = (worldMinY - m[3][1]) * invScaleY;
            const float ly1 = (worldMaxY - m[3][1]) * invScaleY;
            minX = std::clamp(static_cast<std::int32_t>(std::floor(std::min(lx0, lx1))) - 1, 0, tm.width - 1);
            maxX = std::clamp(static_cast<std::int32_t>(std::ceil(std::max(lx0, lx1))) + 1, 0, tm.width - 1);
            minY = std::clamp(static_cast<std::int32_t>(std::floor(std::min(ly0, ly1))) - 1, 0, tm.height - 1);
            maxY = std::clamp(static_cast<std::int32_t>(std::ceil(std::max(ly0, ly1))) + 1, 0, tm.height - 1);
        }

        for (std::int32_t y = minY; y <= maxY; ++y) {
            for (std::int32_t x = minX; x <= maxX; ++x) {
                const std::int32_t id = tiles[static_cast<std::size_t>(y) * static_cast<std::size_t>(tm.width) +
                                              static_cast<std::size_t>(x)];
                if (id < 0) continue;
                const float x0 = static_cast<float>(x) * cell;
                const float y0 = static_cast<float>(y) * cell;
                const float x1 = x0 + cell;
                const float y1 = y0 + cell;
                const glm::vec3 p00 = glm::vec3(m * glm::vec4(x0, y0, 0.0f, 1.0f));
                const glm::vec3 p10 = glm::vec3(m * glm::vec4(x1, y0, 0.0f, 1.0f));
                const glm::vec3 p11 = glm::vec3(m * glm::vec4(x1, y1, 0.0f, 1.0f));
                const glm::vec3 p01 = glm::vec3(m * glm::vec4(x0, y1, 0.0f, 1.0f));
                const std::int32_t tc = id % cols;
                const std::int32_t tr = (id / cols) % rows;
                const float u0 = static_cast<float>(tc) * du;
                const float v0 = static_cast<float>(tr) * dv;
                const float u1 = u0 + du;
                const float v1 = v0 + dv;
                // Subtle per-tile shade variation when no tileset texture is bound so tiles remain readable.
                const float shade = tex == kNoTexture ? (0.85f + 0.15f * static_cast<float>((id + x + y) % 2)) : 1.0f;
                const glm::vec4 col(baseCol.r * shade, baseCol.g * shade, baseCol.b * shade, 1.0f);

                SpriteQuad q;
                q.sortingLayer = tm.sortingLayer;
                q.orderInLayer = tm.orderInLayer;
                q.worldZ = m[3][2];
                q.texture = tex;
                q.normalTexture = kNoTexture;
                q.flags = tileFlags;
                q.verts = {
                    ParticleVertex{p00, {u0, v1}, col}, ParticleVertex{p10, {u1, v1}, col}, ParticleVertex{p11, {u1, v0}, col},
                    ParticleVertex{p00, {u0, v1}, col}, ParticleVertex{p11, {u1, v0}, col}, ParticleVertex{p01, {u0, v0}, col},
                };
                quads.push_back(q);
            }
        }
    }

    if (quads.empty() || !sprite2d_) return;

    // Sort back-to-front by (sortingLayer, orderInLayer, worldZ, texture/normal/flags for batching).
    std::ranges::stable_sort(quads, [](const SpriteQuad& a, const SpriteQuad& b) {
        if (a.sortingLayer != b.sortingLayer) return a.sortingLayer < b.sortingLayer;
        if (a.orderInLayer != b.orderInLayer) return a.orderInLayer < b.orderInLayer;
        if (std::abs(a.worldZ - b.worldZ) > 1e-4f) return a.worldZ < b.worldZ;
        if (a.texture != b.texture) return a.texture < b.texture;
        if (a.normalTexture != b.normalTexture) return a.normalTexture < b.normalTexture;
        return a.flags < b.flags;
    });

    struct Batch {
        std::uint32_t texture = kNoTexture;
        std::uint32_t normalTexture = kNoTexture;
        std::uint32_t flags = 0;
        std::uint32_t startVertex = 0;
        std::uint32_t vertexCount = 0;
    };
    std::vector<ParticleVertex> vertices;
    vertices.reserve(quads.size() * 6);
    std::vector<Batch> batches;
    for (const SpriteQuad& q : quads) {
        if (batches.empty() || batches.back().texture != q.texture ||
            batches.back().normalTexture != q.normalTexture || batches.back().flags != q.flags) {
            batches.push_back({q.texture, q.normalTexture, q.flags, static_cast<std::uint32_t>(vertices.size()), 0u});
        }
        vertices.insert(vertices.end(), q.verts.begin(), q.verts.end());
        batches.back().vertexCount += 6u;
    }

    nvrhi::IBuffer* vb = frame.sprite2dVertices.write(gpu, std::as_bytes(std::span(vertices)),
                                                      DynamicBuffer::Kind::Vertex, sizeof(ParticleVertex),
                                                      "Sprite2DVertices");
    stats.drawCalls += static_cast<std::uint32_t>(batches.size());
    stats.triangles += static_cast<std::uint32_t>(quads.size() * 2);
    const std::uint32_t samplerIdx = ctx_.linearClampSampler();

    graph.addRasterPass(
        "Sprites2D",
        [&](PassBuilder& b) {
            b.writeColor(hdr, LoadOp::Load);
            b.readDepth(depth);
        },
        [this, stateFor, vb, samplerIdx, batches = std::move(batches)](PassContext& ctx) {
            nvrhi::GraphicsState state = stateFor(sprite2d_, ctx);
            state.vertexBuffers = {nvrhi::VertexBufferBinding().setBuffer(vb).setSlot(0)};
            ctx.cmd->setGraphicsState(state);
            for (const Batch& batch : batches) {
                PushConstants pc;
                pc.index0 = batch.texture;
                pc.index1 = samplerIdx;
                pc.index2 = batch.normalTexture;
                pc.flags = batch.flags;
                push(ctx.cmd, pc);
                ctx.cmd->draw(nvrhi::DrawArguments().setVertexCount(batch.vertexCount).setStartVertexLocation(batch.startVertex));
            }
        });
}

void SceneRenderer::addParticles(SceneFrame& f) {
    nvrhi::IDevice* gpu = f.gpu;
    SceneDrawStats& stats = f.stats;
    const auto& reg = f.reg;
    const CameraView& camera = f.camera;
    RenderGraph& graph = f.graph;
    FrameResources& frame = f.frame;
    const DrawState stateFor = f.stateFor;
    const RGImage hdr = f.hdr;
    const RGImage depth = f.depth;

    // ---- Particles: camera-facing quads, alpha-blended ones far to near, then additive ones.
    {
        struct Quad {
            glm::vec3 center;
            float size;
            glm::vec4 color;
            float depth;
        };
        std::vector<Quad> alpha;
        std::vector<Quad> additive;
        const glm::vec3 right(camera.view[0][0], camera.view[1][0], camera.view[2][0]);
        const glm::vec3 up(camera.view[0][1], camera.view[1][1], camera.view[2][1]);
        const glm::vec3 forward(-camera.view[0][2], -camera.view[1][2], -camera.view[2][2]);
        auto linear = [](const glm::vec3& srgb) { return glm::pow(glm::max(srgb, glm::vec3(0.0f)), glm::vec3(2.2f)); };
        for (auto [e, emitter, state] : reg.view<ParticleEmitterComponent, ParticleStateComponent>().each()) {
            if (emitter.gpuSimulation || state.particles.empty()) continue;
            const auto* worldTransform = reg.try_get<WorldTransformComponent>(e);
            const glm::mat4 world = worldTransform != nullptr ? worldTransform->matrix : glm::mat4(1.0f);
            const glm::vec3 c0 = linear(emitter.startColor) * emitter.intensity;
            const glm::vec3 c1 = linear(emitter.endColor) * emitter.intensity;
            auto& out = emitter.blend == ParticleBlend::Additive ? additive : alpha;
            for (const auto& p : state.particles) {
                const float t = std::clamp(p.age / p.life, 0.0f, 1.0f);
                const glm::vec3 position = emitter.worldSpace ? p.position : glm::vec3(world * glm::vec4(p.position, 1.0f));
                const float a = glm::mix(emitter.startAlpha, emitter.endAlpha, t);
                if (a <= 0.0f) continue;
                out.push_back({position, glm::mix(emitter.startSize, emitter.endSize, t) * 0.5f,
                               glm::vec4(glm::mix(c0, c1, t), a), glm::dot(position - camera.position, forward)});
            }
        }
        std::ranges::sort(alpha, std::greater<>{}, &Quad::depth);  // far first
        const std::size_t alphaCount = alpha.size();
        const std::size_t total = alphaCount + additive.size();
        stats.particles = static_cast<std::uint32_t>(total);
        if (total > 0) {
            std::vector<ParticleVertex> vertices;
            vertices.reserve(total * 6);
            auto emit = [&](const Quad& q) {
                const glm::vec3 r = right * q.size;
                const glm::vec3 u = up * q.size;
                const ParticleVertex v00{q.center - r - u, {-1.0f, -1.0f}, q.color};
                const ParticleVertex v10{q.center + r - u, {1.0f, -1.0f}, q.color};
                const ParticleVertex v11{q.center + r + u, {1.0f, 1.0f}, q.color};
                const ParticleVertex v01{q.center - r + u, {-1.0f, 1.0f}, q.color};
                vertices.insert(vertices.end(), {v00, v10, v11, v00, v11, v01});
            };
            for (const Quad& q : alpha) emit(q);
            for (const Quad& q : additive) emit(q);
            nvrhi::IBuffer* vb = frame.particleVertices.write(gpu, std::as_bytes(std::span(vertices)),
                                                              DynamicBuffer::Kind::Vertex, sizeof(ParticleVertex),
                                                              "ParticleVertices");
            const auto alphaVertices = static_cast<std::uint32_t>(alphaCount * 6);
            const auto additiveVertices = static_cast<std::uint32_t>((total - alphaCount) * 6);
            graph.addRasterPass(
                "Particles",
                [&](PassBuilder& b) {
                    b.writeColor(hdr, LoadOp::Load);
                    b.readDepth(depth);
                },
                [this, stateFor, vb, alphaVertices, additiveVertices](PassContext& ctx) {
                    nvrhi::GraphicsState state = stateFor(particlesAlpha_, ctx);
                    state.vertexBuffers = {nvrhi::VertexBufferBinding().setBuffer(vb).setSlot(0)};
                    PushConstants pc;
                    if (alphaVertices > 0) {
                        ctx.cmd->setGraphicsState(state);
                        pc.flags = 0u;
                        push(ctx.cmd, pc);
                        ctx.cmd->draw(nvrhi::DrawArguments().setVertexCount(alphaVertices));
                    }
                    if (additiveVertices > 0) {
                        state.pipeline = particlesAdditive_;
                        ctx.cmd->setGraphicsState(state);
                        pc.flags = 1u;
                        push(ctx.cmd, pc);
                        ctx.cmd->draw(nvrhi::DrawArguments().setVertexCount(additiveVertices).setStartVertexLocation(alphaVertices));
                    }
                });
        }
    }

    // ---- GPU Compute Particles: compute simulation + depth collisions + GPU bitonic sort + DrawIndirect.
    bool hasGpuEmitters = false;
    for (auto [e, emitter] : reg.view<ParticleEmitterComponent>().each()) {
        if (emitter.gpuSimulation) {
            hasGpuEmitters = true;
            break;
        }
    }
    if (hasGpuEmitters) {
        if (GpuParticleSystem* gp = ensureGpuParticles()) {
            const float dt = gpuParticlesLastTime_ < 0.0
                                 ? (1.0f / 60.0f)
                                 : static_cast<float>(std::clamp(f.timeSeconds - gpuParticlesLastTime_, 0.0, 0.1));
            gpuParticlesLastTime_ = f.timeSeconds;
            auto gpuEmitters = std::make_shared<std::vector<GpuParticleSystem::ActiveEmitter>>(
                gp->prepare(f.scene, camera, dt > 0.0f ? dt : (1.0f / 60.0f), UINT32_MAX, frameCounter_));
            if (!gpuEmitters->empty()) {
                for (const auto& em : *gpuEmitters) stats.particles += em.capacity;
                graph.addComputePass(
                    "GpuParticlesSim",
                    [&](PassBuilder& b) {
                        b.sample(depth);
                        b.keepAlways();
                    },
                    [gp, depth, gpuEmitters](PassContext& ctx) {
                        const std::uint32_t depthIdx = ctx.bindlessIndex(depth);
                        for (auto& em : *gpuEmitters) em.constants.cameraRight.w = std::bit_cast<float>(depthIdx);
                        gp->dispatchCompute(ctx.cmd, ctx.frameBindings(), *gpuEmitters);
                    });
                graph.addRasterPass(
                    "GpuParticlesDraw",
                    [&](PassBuilder& b) {
                        b.writeColor(hdr, LoadOp::Load);
                        b.readDepth(depth);
                    },
                    [gp, gpuEmitters](PassContext& ctx) {
                        gp->draw(ctx.cmd, ctx.framebuffer, ctx.viewport(), ctx.frameBindings(), *gpuEmitters);
                    });
            }
        }
    }
}

void SceneRenderer::addPostProcessing(SceneFrame& f) {
    nvrhi::IDevice* gpu = f.gpu;
    SceneDrawStats& stats = f.stats;
    const EnvironmentSettings& env = f.env;
    const RenderSettings& settings = f.settings;
    RenderGraph& graph = f.graph;
    const DrawState stateFor = f.stateFor;
    const VkExtent2D extent = f.extent;              // after TAA
    const VkExtent2D renderExtent = f.renderExtent;  // before it
    const double timeSeconds = f.timeSeconds;
    const FrameConstants& fc = f.fc;
    const bool temporal = f.temporal;
    const RGImage hdr = f.hdr;
    const RGImage depth = f.depth;
    const RGImage motion = f.motion;
    const RGImage output = f.output;
    const nvrhi::Format outputFormat = f.outputFormat;

    // ---- Sun shafts (half resolution, added onto the HDR image), then depth of field.
    const std::uint32_t linearSampler = ctx_.linearClampSampler();
    if (fc.sunShafts.z > 0.0f && fc.sunShafts.w > 0.0f) {
        const RGImage shaftsImage = graph.createImage("SunShafts", {ctx_.hdrFormat(), std::max(renderExtent.width / 2, 1u),
                                                                    std::max(renderExtent.height / 2, 1u)});
        graph.addRasterPass(
            "SunShafts",
            [&](PassBuilder& b) {
                b.writeColor(shaftsImage, LoadOp::DontCare);
                b.sample(hdr);
                b.sample(depth);
            },
            [this, stateFor, hdr, depth, linearSampler](PassContext& ctx) {
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(hdr);
                pc.index1 = ctx.bindlessIndex(depth);
                pc.index2 = linearSampler;
                fullscreen(ctx.cmd, stateFor(shafts_, ctx), pc);
            });
        graph.addRasterPass(
            "SunShaftsAdd",
            [&](PassBuilder& b) {
                b.writeColor(hdr, LoadOp::Load);
                b.sample(shaftsImage);
            },
            [this, stateFor, shaftsImage, linearSampler](PassContext& ctx) {
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(shaftsImage);
                pc.index2 = linearSampler;
                fullscreen(ctx.cmd, stateFor(shaftsAdd_, ctx), pc);
            });
    }
    // ---- Temporal anti-aliasing: the jittered frame blended into the history, which the rest
    // of the frame then reads.
    RGImage resolved = hdr;
    if (temporal) {
        if (extent.width != taaWidth_ || extent.height != taaHeight_ || !taaHistory_[0]) {
            if (taaHistory_[0] || taaHistory_[1]) gpu->waitForIdle();
            for (std::size_t i = 0; i < 2; ++i) {
                if (taaHistoryIndex_[i] != UINT32_MAX) ctx_.bindless().releaseTexture(taaHistoryIndex_[i]);
                nvrhi::TextureDesc desc;
                desc.width = extent.width;
                desc.height = extent.height;
                desc.format = ctx_.hdrFormat();
                desc.debugName = i == 0 ? "TaaHistoryA" : "TaaHistoryB";
                desc.isUAV = true;
                desc.initialState = nvrhi::ResourceStates::ShaderResource;
                desc.keepInitialState = true;
                taaHistory_[i] = gpu->createTexture(desc);
                if (!taaHistory_[i]) throw rhi::VulkanError("could not create the TAA history", VK_ERROR_OUT_OF_DEVICE_MEMORY);
                taaHistoryIndex_[i] = ctx_.bindless().registerTexture(taaHistory_[i]);
            }
            taaWidth_ = extent.width;
            taaHeight_ = extent.height;
            taaHistoryValid_ = false;
        }
        const std::size_t write = taaFrame_ % 2;
        const RGImage previousHistory = graph.importImage("TaaHistoryPrevious", {taaHistory_[1 - write], taaHistoryIndex_[1 - write]});
        resolved = graph.importImage("TaaHistory", {taaHistory_[write], taaHistoryIndex_[write]});
        const bool historyValid = taaHistoryValid_;
        nvrhi::IDescriptorTable* bindlessTable = ctx_.bindless().table();
        graph.addComputePass(
            "TAA",
            [&](PassBuilder& b) {
                b.writeStorage(resolved);
                b.sample(hdr);
                b.sample(depth);
                b.sample(motion);
                b.sample(previousHistory);
            },
            [this, hdr, depth, motion, previousHistory, historyValid, bindlessTable, extent,
             upscale = renderExtent.width != extent.width || renderExtent.height != extent.height](PassContext& ctx) {
                nvrhi::ComputeState state;
                state.pipeline = taa_;
                state.bindings = {ctx.frameBindings(), bindlessTable, ctx.storageBindings()};
                ctx.cmd->setComputeState(state);
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(hdr);
                pc.index1 = ctx.bindlessIndex(depth);
                pc.index2 = ctx.bindlessIndex(motion);
                pc.param0 = std::bit_cast<float>(ctx.bindlessIndex(previousHistory));
                pc.param1 = 0.1f;  // weight of the new frame: about the last 10 frames are averaged
                pc.flags = (historyValid ? 1u : 0u) | (upscale ? 2u : 0u);
                push(ctx.cmd, pc);
                ctx.cmd->dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);
            });
        taaHistoryValid_ = true;
        stats.temporalAntiAliasing = true;
        // FidelityFX CAS sharpening after TAA upscaling restores native-like crispness.
        if (casSharpen_ && (renderExtent.width != extent.width || renderExtent.height != extent.height)) {
            const RGImage sharpened = graph.createImage("CasSharpen", {ctx_.hdrFormat(), extent.width, extent.height, true});
            graph.addComputePass(
                "CasSharpen",
                [&](PassBuilder& b) {
                    b.writeStorage(sharpened);
                    b.sample(resolved);
                },
                [this, resolved, bindlessTable, extent](PassContext& ctx) {
                    ctx.cmd->setComputeState(nvrhi::ComputeState()
                                                 .setPipeline(casSharpen_)
                                                 .addBindingSet(ctx.frameBindings())
                                                 .addBindingSet(bindlessTable)
                                                 .addBindingSet(ctx.storageBindings()));
                    PushConstants pc;
                    pc.index0 = ctx.bindlessIndex(resolved);
                    pc.param0 = 0.65f;
                    push(ctx.cmd, pc);
                    ctx.cmd->dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);
                });
            resolved = sharpened;
        }
    }
    RGImage sceneColor = resolved;
    if (fc.depthOfField.z > 0.5f) {
        sceneColor = graph.createImage("DepthOfField", {ctx_.hdrFormat(), extent.width, extent.height});
        graph.addRasterPass(
            "DepthOfField",
            [&](PassBuilder& b) {
                b.writeColor(sceneColor, LoadOp::DontCare);
                b.sample(resolved);
                b.sample(depth);
            },
            [this, stateFor, resolved, depth, linearSampler](PassContext& ctx) {
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(resolved);
                pc.index1 = ctx.bindlessIndex(depth);
                pc.index2 = linearSampler;
                fullscreen(ctx.cmd, stateFor(depthOfField_, ctx), pc);
            });
    }

    // ---- Motion blur along each pixel's motion (motion_blur.hlsl).
    if (env.motionBlur > 0.0f && motionBlur_ && extent.width >= 8 && extent.height >= 8) {
        const RGImage blurred = graph.createImage("MotionBlur", {ctx_.hdrFormat(), extent.width, extent.height, true});
        nvrhi::IDescriptorTable* bindlessTable = ctx_.bindless().table();
        graph.addComputePass(
            "MotionBlur",
            [&](PassBuilder& b) {
                b.writeStorage(blurred);
                b.sample(sceneColor);
                b.sample(depth);
                b.sample(motion);
            },
            [this, sceneColor, depth, motion, bindlessTable, extent, shutter = std::min(env.motionBlur, 2.0f),
             longest = std::clamp(env.motionBlurMax, 1.0f, 256.0f), frame = taaFrame_](PassContext& ctx) {
                ctx.cmd->setComputeState(nvrhi::ComputeState().setPipeline(motionBlur_).addBindingSet(ctx.frameBindings())
                                             .addBindingSet(bindlessTable).addBindingSet(ctx.storageBindings()));
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(sceneColor);
                pc.index1 = ctx.bindlessIndex(depth);
                pc.index2 = ctx.bindlessIndex(motion);
                pc.param0 = shutter;
                pc.param1 = longest;
                pc.param2 = static_cast<float>(frame % 1024u);
                push(ctx.cmd, pc);
                ctx.cmd->dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);
            });
        sceneColor = blurred;
        stats.motionBlur = true;
    }

    // ---- Cinematic Lens Optics: Anamorphic Lens Flare + Chromatic Aberration + Film Grain.
    if (lensOptics_ && !settings.linearOutput &&
        (env.chromaticAberration > 1e-4f || env.lensFlare > 1e-4f || env.filmGrain > 1e-4f)) {
        const RGImage opticsOut = graph.createImage("LensOptics", {ctx_.hdrFormat(), extent.width, extent.height});
        graph.addRasterPass(
            "LensOptics",
            [&](PassBuilder& b) {
                b.writeColor(opticsOut, LoadOp::DontCare);
                b.sample(sceneColor);
            },
            [this, stateFor, sceneColor, linearSampler, ca = std::max(env.chromaticAberration, 0.0f),
             flare = std::max(env.lensFlare, 0.0f), grain = std::max(env.filmGrain, 0.0f),
             t = static_cast<float>(timeSeconds)](PassContext& ctx) {
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(sceneColor);
                pc.index2 = linearSampler;
                pc.param0 = ca;
                pc.param1 = flare;
                pc.param2 = grain;
                pc.param3 = t;
                fullscreen(ctx.cmd, stateFor(lensOptics_, ctx), pc);
            });
        sceneColor = opticsOut;
    }

    // ---- Automatic exposure: histogram of the image, then adaptation (see exposure_*.hlsl).
    RGImage exposureImage{};
    if (env.autoExposure && exposureHistogram_ && exposureAdapt_ && !settings.linearOutput) {
        if (!exposure_) {
            nvrhi::TextureDesc desc;
            desc.width = desc.height = 1;
            desc.format = nvrhi::Format::R32_FLOAT;
            desc.isUAV = true;
            desc.debugName = "Exposure";
            desc.initialState = nvrhi::ResourceStates::ShaderResource;
            desc.keepInitialState = true;
            exposure_ = ctx_.gpu()->createTexture(desc);
            if (!exposure_) throw rhi::VulkanError("could not create the exposure texture", VK_ERROR_OUT_OF_DEVICE_MEMORY);
            exposureIndex_ = ctx_.bindless().registerTexture(exposure_);
        }
        exposureImage = graph.importImage("Exposure", {exposure_, exposureIndex_});
        const RGImage histogram = graph.createImage("ExposureHistogram", {nvrhi::Format::R32_UINT, 64, 1, true});
        // A live view adapts over time; a single capture (or a jump in time) takes the target.
        const double dt = exposureTime_ < 0.0 ? 1.0e9 : timeSeconds - exposureTime_;
        exposureTime_ = timeSeconds;
        const bool live = settings.temporalAntiAliasing && dt >= 0.0 && dt < 1.0;
        const float adaptation = live ? 1.0f - std::exp(-static_cast<float>(dt) * std::max(env.adaptationSpeed, 0.01f)) : 1.0f;
        constexpr float kLowEv = -10.0f, kRangeEv = 24.0f;
        nvrhi::IDescriptorTable* bindlessTable = ctx_.bindless().table();
        graph.addComputePass(
            "ExposureHistogram",
            [&](PassBuilder& b) {
                b.writeStorage(histogram);
                b.sample(sceneColor);
            },
            [this, histogram, sceneColor, bindlessTable, extent, kLowEv, kRangeEv](PassContext& ctx) {
                ctx.cmd->clearTextureUInt(ctx.texture(histogram), nvrhi::AllSubresources, 0u);
                ctx.cmd->setComputeState(nvrhi::ComputeState().setPipeline(exposureHistogram_).addBindingSet(ctx.frameBindings())
                                             .addBindingSet(bindlessTable).addBindingSet(ctx.storageBindings()));
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(sceneColor);
                pc.param0 = kLowEv;
                pc.param1 = kRangeEv;
                push(ctx.cmd, pc);
                ctx.cmd->dispatch((extent.width / 2 + 7) / 8 + 1, (extent.height / 2 + 7) / 8 + 1, 1);
            });
        const float minimum = std::max(env.autoExposureMin, 1e-4f);
        const float maximum = std::max(env.autoExposureMax, minimum);
        graph.addComputePass(
            "ExposureAdapt",
            [&](PassBuilder& b) {
                b.writeStorage(exposureImage);
                b.writeStorage(histogram);  // u1, read
            },
            [this, bindlessTable, adaptation, minimum, maximum, compensation = std::max(env.exposure, 0.0f), kLowEv, kRangeEv](PassContext& ctx) {
                ctx.cmd->setComputeState(nvrhi::ComputeState().setPipeline(exposureAdapt_).addBindingSet(ctx.frameBindings())
                                             .addBindingSet(bindlessTable).addBindingSet(ctx.storageBindings()));
                PushConstants pc;
                pc.index0 = std::bit_cast<std::uint32_t>(minimum);
                pc.index1 = std::bit_cast<std::uint32_t>(maximum);
                pc.param0 = kLowEv;
                pc.param1 = kRangeEv;
                pc.param2 = adaptation;
                pc.param3 = compensation;
                push(ctx.cmd, pc);
                ctx.cmd->dispatch(1, 1, 1);
            });
        stats.autoExposure = true;
    } else {
        exposureTime_ = -1.0;  // start from the target when it comes back
    }

    // ---- Bloom: downsample chain, then additive tent upsample back to the half-res level.
    const std::uint32_t sampler = ctx_.linearClampSampler();
    std::vector<RGImage> bloomChain;
    if (settings.bloom && env.bloomIntensity > 0.0f) {
        std::uint32_t w = extent.width, h = extent.height;
        while (bloomChain.size() < 6 && w >= 16 && h >= 16) {
            w /= 2;
            h /= 2;
            bloomChain.push_back(graph.createImage("Bloom" + std::to_string(bloomChain.size()), {ctx_.hdrFormat(), w, h}));
        }
    }
    nvrhi::IGraphicsPipeline* bloomDown = bloomDown_;
    nvrhi::IGraphicsPipeline* bloomUp = bloomUp_;
    for (std::size_t i = 0; i < bloomChain.size(); ++i) {
        const RGImage source = i == 0 ? sceneColor : bloomChain[i - 1];
        const RGImage target = bloomChain[i];
        graph.addRasterPass(
            "BloomDown" + std::to_string(i),
            [&](PassBuilder& b) {
                b.sample(source);
                b.writeColor(target, LoadOp::DontCare);
            },
            [=](PassContext& ctx) {
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(source);
                pc.index1 = sampler;
                pc.flags = i == 0 ? 1u : 0u;
                fullscreen(ctx.cmd, stateFor(bloomDown, ctx), pc);
            });
    }
    for (std::size_t i = bloomChain.size(); i-- > 1;) {
        const RGImage source = bloomChain[i];
        const RGImage target = bloomChain[i - 1];
        const float radius = 1.0f / static_cast<float>(std::max(extent.width >> (i + 1), 1u));
        graph.addRasterPass(
            "BloomUp" + std::to_string(i),
            [&](PassBuilder& b) {
                b.sample(source);
                b.writeColor(target, LoadOp::Load);
            },
            [=](PassContext& ctx) {
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(source);
                pc.index1 = sampler;
                pc.param0 = radius;
                fullscreen(ctx.cmd, stateFor(bloomUp, ctx), pc);
            });
    }
    stats.drawCalls += static_cast<std::uint32_t>(bloomChain.empty() ? 0 : bloomChain.size() * 2 - 1);

    // With FXAA the tonemapper writes a gamma-encoded LDR image (luma in alpha) that FXAA then
    // resolves into the output; without, it writes the output directly.
    const bool fxaa = settings.antiAliasing && !temporal && !settings.linearOutput;
    // Half floats: the gamma-encoded image is quantised only once, when FXAA writes the output.
    constexpr nvrhi::Format kLdrFormat = nvrhi::Format::RGBA16_FLOAT;
    const RGImage ldr = fxaa ? graph.createImage("LDR", {kLdrFormat, extent.width, extent.height}) : output;
    const nvrhi::Format tonemapFormat = fxaa ? kLdrFormat : outputFormat;
    PipelineDesc fullscreenDesc;
    fullscreenDesc.vertexShader = "tonemap.vert";
    fullscreenDesc.pixelShader = "tonemap.frag";
    fullscreenDesc.name = "Tonemap";
    nvrhi::IGraphicsPipeline* tonemap = outputPipeline(tonemap_, fullscreenDesc, tonemapFormat);
    const bool shaderSrgb = !isSrgbFormat(tonemapFormat);
    const bool haveBloom = !bloomChain.empty();
    const RGImage bloomResult = haveBloom ? bloomChain.front() : RGImage{};
    // Bloom is a lerp towards the blurred image; normalise for the summed chain levels.
    const float bloomStrength = haveBloom ? std::clamp(env.bloomIntensity, 0.0f, 1.0f) : 0.0f;
    const float bloomNormalisation = haveBloom ? 1.0f / static_cast<float>(bloomChain.size()) : 1.0f;
    const float exposure = env.exposure;
    const float vignette = std::clamp(env.vignette, 0.0f, 1.0f);
    const bool linear = settings.linearOutput;
    graph.addRasterPass(
        "Tonemap",
        [&](PassBuilder& b) {
            b.sample(sceneColor);
            if (haveBloom) b.sample(bloomResult);
            if (exposureImage.valid()) b.sample(exposureImage);
            b.writeColor(ldr, LoadOp::DontCare);
        },
        [=](PassContext& ctx) {
            PushConstants pc;
            pc.index0 = ctx.bindlessIndex(sceneColor);
            pc.index1 = sampler;
            pc.index2 = haveBloom ? ctx.bindlessIndex(bloomResult) : 0u;
            const std::uint32_t tmBits = (static_cast<std::uint32_t>(settings.tonemapper) & 3u) << 5u;
            pc.flags = (shaderSrgb ? 1u : 0u) | (haveBloom ? 2u : 0u) | (fxaa ? 4u : 0u) | (linear ? 8u : 0u) |
                       (exposureImage.valid() ? 16u : 0u) | tmBits;
            pc.param0 = exposureImage.valid() ? std::bit_cast<float>(ctx.bindlessIndex(exposureImage)) : exposure;
            pc.param1 = bloomStrength;
            pc.param2 = vignette;
            pc.param3 = bloomNormalisation;
            fullscreen(ctx.cmd, stateFor(tonemap, ctx), pc);
        });
    if (fxaa) {
        PipelineDesc fxaaDesc;
        fxaaDesc.vertexShader = "fxaa.vert";
        fxaaDesc.pixelShader = "fxaa.frag";
        fxaaDesc.name = "FXAA";
        nvrhi::IGraphicsPipeline* resolve = outputPipeline(fxaa_, fxaaDesc, outputFormat);
        const bool outputSrgb = isSrgbFormat(outputFormat);
        graph.addRasterPass(
            "FXAA",
            [&](PassBuilder& b) {
                b.sample(ldr);
                b.writeColor(output, LoadOp::DontCare);
            },
            [=](PassContext& ctx) {
                PushConstants pc;
                pc.index0 = ctx.bindlessIndex(ldr);
                pc.index1 = sampler;
                pc.flags = outputSrgb ? 1u : 0u;
                fullscreen(ctx.cmd, stateFor(resolve, ctx), pc);
            });
        stats.drawCalls += 1;
    }
}

} // namespace lumora::render
