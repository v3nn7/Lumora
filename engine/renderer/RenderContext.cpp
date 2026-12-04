#include "renderer/RenderContext.hpp"

#include "renderer/RenderGraph.hpp"

#include "assets/MeshData.hpp"
#include "core/Log.hpp"
#include "platform/Paths.hpp"
#include "renderer/GpuTypes.hpp"
#include "renderer/HudRenderer.hpp"
#include "renderer/Overlay.hpp"

#include <nvrhi/validation.h>
#include <nvrhi/vulkan.h>

#include <algorithm>
#include <cctype>
#include <format>

namespace lumora::render {

void initVulkanHppDispatcher(VkInstance instance, VkDevice device);  // VulkanHppDispatch.cpp

namespace {

/// NVRHI's messages go to the engine log; errors also become exceptions in debug builds' tests.
class LogMessages final : public nvrhi::IMessageCallback {
public:
    void message(nvrhi::MessageSeverity severity, const char* text) override {
        switch (severity) {
            case nvrhi::MessageSeverity::Info: log::debug("NVRHI", "{}", text); break;
            case nvrhi::MessageSeverity::Warning: log::warn("NVRHI", "{}", text); break;
            default: log::error("NVRHI", "{}", text); break;
        }
    }
};

std::vector<nvrhi::VertexAttributeDesc> vertexAttributes(VertexInput input) {
    using A = nvrhi::VertexAttributeDesc;
    using F = nvrhi::Format;
    auto attr = [](const char* name, F format, std::uint32_t buffer, std::uint32_t offset, std::uint32_t stride) {
        return A().setName(name).setFormat(format).setBufferIndex(buffer).setOffset(offset).setElementStride(stride);
    };
    constexpr auto vs = static_cast<std::uint32_t>(sizeof(Vertex));
    constexpr auto ss = static_cast<std::uint32_t>(sizeof(SkinVertex));
    switch (input) {
        case VertexInput::Mesh:
            // Vulkan locations follow the order (0-4); D3D12 matches the semantic names.
            return {attr("POSITION", F::RGB32_FLOAT, 0, offsetof(Vertex, position), vs),
                    attr("NORMAL", F::RGB32_FLOAT, 0, offsetof(Vertex, normal), vs),
                    attr("TEXCOORD", F::RG32_FLOAT, 0, offsetof(Vertex, uv), vs),
                    attr("TANGENT", F::RGBA32_FLOAT, 0, offsetof(Vertex, tangent), vs),
                    attr("UVSET", F::RG32_FLOAT, 0, offsetof(Vertex, uv1), vs)};
        case VertexInput::MeshPosition:
            return {attr("POSITION", F::RGB32_FLOAT, 0, offsetof(Vertex, position), vs)};
        case VertexInput::MeshSkinned:
        case VertexInput::MeshSkinnedPosition:
            // Locations 0-3 for the vertex, 4-5 for the skin, 6 the second UV set, as the skinned shaders declare them
            // (depth-only ones simply ignore the normal, uv and tangent).
            return {attr("POSITION", F::RGB32_FLOAT, 0, offsetof(Vertex, position), vs),
                    attr("NORMAL", F::RGB32_FLOAT, 0, offsetof(Vertex, normal), vs),
                    attr("TEXCOORD", F::RG32_FLOAT, 0, offsetof(Vertex, uv), vs),
                    attr("TANGENT", F::RGBA32_FLOAT, 0, offsetof(Vertex, tangent), vs),
                    attr("BLENDINDICES", F::RGBA16_UINT, 1, offsetof(SkinVertex, joints), ss),
                    attr("BLENDWEIGHT", F::RGBA32_FLOAT, 1, offsetof(SkinVertex, weights), ss),
                    attr("UVSET", F::RG32_FLOAT, 0, offsetof(Vertex, uv1), vs)};
        case VertexInput::Overlay:
            return {attr("POSITION", F::RGB32_FLOAT, 0, 0, 16), attr("COLOR", F::RGBA8_UNORM, 0, 12, 16)};
        case VertexInput::Hud:
            return {attr("POSITION", F::RG32_FLOAT, 0, 0, 32), attr("TEXCOORD", F::RG32_FLOAT, 0, 8, 32),
                    attr("COLOR", F::RGBA32_FLOAT, 0, 16, 32)};
        case VertexInput::Particle:
            return {attr("POSITION", F::RGB32_FLOAT, 0, 0, 36), attr("TEXCOORD", F::RG32_FLOAT, 0, 12, 36),
                    attr("COLOR", F::RGBA32_FLOAT, 0, 20, 36)};
        case VertexInput::None:
        default:
            return {};
    }
}

nvrhi::SamplerHandle makeSampler(nvrhi::IDevice* gpu, const nvrhi::SamplerDesc& desc) {
    nvrhi::SamplerHandle s = gpu->createSampler(desc);
    if (!s) throw rhi::VulkanError("could not create a sampler", VK_ERROR_INITIALIZATION_FAILED);
    return s;
}

} // namespace

const char* backendName(GraphicsBackend backend) noexcept {
    switch (backend) {
        case GraphicsBackend::D3D12: return "Direct3D 12";
        case GraphicsBackend::WebGPU: return "WebGPU";
        case GraphicsBackend::Vulkan:
        default: return "Vulkan";
    }
}

std::optional<GraphicsBackend> parseBackend(std::string_view name) noexcept {
    std::string lower(name);
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "vulkan" || lower == "vk") return GraphicsBackend::Vulkan;
    if (lower == "d3d12" || lower == "dx12" || lower == "direct3d12") return GraphicsBackend::D3D12;
    if (lower == "webgpu" || lower == "wgpu") return GraphicsBackend::WebGPU;
    return std::nullopt;
}

void RenderContext::createVulkan(const RenderContextConfig& config) {
    rhi::InstanceConfig ic;
    ic.applicationName = "Lumora";
    ic.enableValidation = config.enableValidation;
    ic.requiredExtensions = config.instanceExtensions;
    instance_ = std::make_unique<rhi::Instance>(ic);
    device_ = std::make_unique<rhi::Device>(*instance_, rhi::DeviceSelection{config.gpuIndex, config.requirePresentation});

    if (!device_->supportsFormat(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_FEATURE_2_COLOR_ATTACHMENT_BIT |
                                                                    VK_FORMAT_FEATURE_2_COLOR_ATTACHMENT_BLEND_BIT |
                                                                    VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT)) {
        throw rhi::UnsupportedHardwareError("GPU cannot render to/sample R16G16B16A16_SFLOAT");
    }
    if (!device_->supportsFormat(VK_FORMAT_D32_SFLOAT, VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT)) {
        depthFormat_ = nvrhi::Format::D32S8;
        if (!device_->supportsFormat(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT)) {
            throw rhi::UnsupportedHardwareError("GPU supports no 32-bit float depth format");
        }
    }

    // NVRHI on the device Lumora chose and created.
    static LogMessages messages;  // stateless, shared by every context
    std::vector<const char*> instanceExtensions;
    for (const auto& e : instance_->enabledExtensions()) instanceExtensions.push_back(e.c_str());
    std::vector<const char*> deviceExtensions;
    for (const auto& e : device_->enabledExtensions()) deviceExtensions.push_back(e.c_str());
    nvrhi::vulkan::DeviceDesc desc;
    desc.errorCB = &messages;
    desc.instance = instance_->handle();
    desc.physicalDevice = device_->physical();
    desc.device = device_->handle();
    desc.graphicsQueue = device_->graphicsQueue();
    desc.graphicsQueueIndex = static_cast<int>(device_->graphicsFamily());
    desc.instanceExtensions = instanceExtensions.data();
    desc.numInstanceExtensions = instanceExtensions.size();
    desc.deviceExtensions = deviceExtensions.data();
    desc.numDeviceExtensions = deviceExtensions.size();
    initVulkanHppDispatcher(instance_->handle(), device_->handle());
    vulkanDevice_ = nvrhi::vulkan::createDevice(desc);
    if (!vulkanDevice_) throw rhi::VulkanError("NVRHI could not use the Vulkan device", VK_ERROR_INITIALIZATION_FAILED);
    vulkanGpu_ = static_cast<nvrhi::vulkan::IDevice*>(vulkanDevice_.Get());
    gpu_ = vulkanDevice_;

    caps_ = device_->caps();
}

RenderContext::RenderContext(const RenderContextConfig& config) : backend_(config.backend) {
    static LogMessages d3dMessages;
    if (backend_ == GraphicsBackend::D3D12) {
        d3d12::Options options;
        options.validation = config.enableValidation;
        options.adapterIndex = config.gpuIndex;
        options.warp = config.warp;
        d3d12_ = std::make_unique<d3d12::Context>(options, &d3dMessages, BindlessTable::kCapacity);
        gpu_ = d3d12_->device();
        caps_ = d3d12_->caps();
    } else {
        createVulkan(config);
    }
    if (config.enableValidation) {
        validated_ = nvrhi::validation::createValidationLayer(gpu_);
        gpu_ = validated_;
    }

    bindless_ = std::make_unique<BindlessTable>(gpu_, backend_ == GraphicsBackend::D3D12);
    shaders_ = std::make_unique<ShaderLibrary>(gpu_, config.shaderDirectory.empty() ? paths::shaderDir()
                                                                                    : config.shaderDirectory,
                                               backend_ == GraphicsBackend::D3D12 ? ".dxil" : ".spv");
    // Set 0 keeps the shaders' binding numbers: no per-type offsets.
    nvrhi::BindingLayoutDesc frame;
    frame.visibility = nvrhi::ShaderType::All;
    frame.registerSpace = 0;
    frame.registerSpaceIsDescriptorSet = true;
    frame.bindingOffsets.setShaderResourceOffset(0).setSamplerOffset(0).setConstantBufferOffset(0).setUnorderedAccessViewOffset(0);
    frame.bindings = {nvrhi::BindingLayoutItem::ConstantBuffer(0),        nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1),
                      nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2),  nvrhi::BindingLayoutItem::StructuredBuffer_SRV(3),
                      nvrhi::BindingLayoutItem::StructuredBuffer_SRV(4),
                      nvrhi::BindingLayoutItem::Sampler(5).setSize(4),
                      nvrhi::BindingLayoutItem::PushConstants(1, sizeof(PushConstants))};  // b1: b0 is the frame CB
    // D3D12 cannot alias a comparison-sampler array onto s5: the same samplers again at s9.
    if (backend_ == GraphicsBackend::D3D12) frame.bindings.push_back(nvrhi::BindingLayoutItem::Sampler(9).setSize(4));
    frameLayout_ = gpu_->createBindingLayout(frame);
    if (!frameLayout_) throw rhi::VulkanError("could not create the frame binding layout", VK_ERROR_INITIALIZATION_FAILED);
    // Compute: storage images u0..u3 in set 1 (NVRHI places the bindless table after the regular
    // sets, so compute shaders see it in set 2; see LUMORA_COMPUTE in common.hlsli).
    nvrhi::BindingLayoutDesc storage;
    storage.visibility = nvrhi::ShaderType::Compute;
    storage.registerSpace = 1;
    storage.registerSpaceIsDescriptorSet = true;
    storage.bindingOffsets.setShaderResourceOffset(0).setSamplerOffset(0).setConstantBufferOffset(0).setUnorderedAccessViewOffset(0);
    for (std::uint32_t slot = 0; slot < RenderGraph::kStorageSlots; ++slot) {
        storage.bindings.push_back(nvrhi::BindingLayoutItem::Texture_UAV(slot));
    }
    storageLayout_ = gpu_->createBindingLayout(storage);
    if (!storageLayout_) throw rhi::VulkanError("could not create the storage binding layout", VK_ERROR_INITIALIZATION_FAILED);
    nvrhi::TextureDesc fallback;
    fallback.width = fallback.height = 1;
    fallback.format = nvrhi::Format::RGBA16_FLOAT;
    fallback.isUAV = true;
    fallback.debugName = "StorageFallback";
    fallback.initialState = nvrhi::ResourceStates::UnorderedAccess;
    fallback.keepInitialState = true;
    storageFallback_ = gpu_->createTexture(fallback);
    if (!storageFallback_) throw rhi::VulkanError("could not create the storage fallback image", VK_ERROR_OUT_OF_DEVICE_MEMORY);
    uploadList_ = gpu_->createCommandList();

    auto linear = nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp);
    linearClampIndex_ = 0;
    samplers_[0] = makeSampler(gpu_, linear);
    // Hardware PCF: bilinear depth comparison, outside the map counts as lit.
    auto compare = nvrhi::SamplerDesc()
                       .setAllFilters(true)
                       .setMipFilter(false)
                       .setAllAddressModes(nvrhi::SamplerAddressMode::Border)
                       .setBorderColor(nvrhi::Color(1.0f))
                       .setReductionType(nvrhi::SamplerReductionType::Comparison);
    shadowCompareIndex_ = 1;
    samplers_[1] = makeSampler(gpu_, compare);
    auto material = nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Wrap);
    if (caps_.samplerAnisotropy) material.setMaxAnisotropy(std::min(8.0f, caps_.maxAnisotropy));
    materialSamplerIndex_ = 2;
    samplers_[2] = makeSampler(gpu_, material);
    samplers_[3] = samplers_[0];  // spare

    meshes_ = std::make_unique<MeshCache>(*this);
    textures_ = std::make_unique<TextureCache>(*this);
    environments_ = std::make_unique<EnvironmentCache>(*this);
}

RenderContext::~RenderContext() {
    if (gpu_ != nullptr) gpu_->waitForIdle();
    environments_.reset();
    textures_.reset();
    meshes_.reset();
    uploadList_ = nullptr;
    bufferHeaps_.clear();
    if (gpu_ != nullptr) gpu_->runGarbageCollection();
    // NVRHI objects go before the Vulkan device they live on (members below the device).
    samplers_ = {};
    storageFallback_ = nullptr;
    storageLayout_ = nullptr;
    frameLayout_ = nullptr;
    shaders_.reset();
    bindless_.reset();
    validated_ = nullptr;
    gpu_ = nullptr;
    vulkanGpu_ = nullptr;
    vulkanDevice_ = nullptr;
    d3d12_.reset();
}

rhi::Device::MemoryUsage RenderContext::memoryUsage() const {
    if (backend_ == GraphicsBackend::D3D12) return d3d12_->memoryUsage();
    return device_->deviceLocalMemoryUsage();
}

nvrhi::GraphicsPipelineHandle RenderContext::createPipeline(const PipelineDesc& d) {
    nvrhi::GraphicsPipelineDesc desc;
    desc.VS = shaders_->get(d.vertexShader, d.vertexEntry);
    if (!d.pixelShader.empty()) desc.PS = shaders_->get(d.pixelShader, d.pixelEntry);
    const auto attributes = vertexAttributes(d.input);
    if (!attributes.empty()) {
        desc.inputLayout = gpu_->createInputLayout(attributes.data(), static_cast<std::uint32_t>(attributes.size()), desc.VS);
    }
    desc.primType = nvrhi::PrimitiveType::TriangleList;
    desc.bindingLayouts = {frameLayout_, bindless_->layout()};
    auto& raster = desc.renderState.rasterState;
    raster.setCullMode(d.cull).setFrontCounterClockwise(true).setDepthClipEnable(true);
    raster.depthBias = d.depthBias;
    raster.slopeScaledDepthBias = d.slopeScaledDepthBias;
    auto& depth = desc.renderState.depthStencilState;
    depth.setDepthTestEnable(d.depthTest).setDepthWriteEnable(d.depthWrite).setDepthFunc(d.depthFunc).setStencilEnable(false);
    for (std::size_t i = 0; i < d.colorFormats.size(); ++i) {
        auto& target = desc.renderState.blendState.targets[i];
        switch (d.blend) {
            case BlendMode::Opaque: target.setBlendEnable(false); break;
            case BlendMode::Alpha:
                target.setBlendEnable(true)
                    .setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
                    .setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
                    .setSrcBlendAlpha(nvrhi::BlendFactor::One)
                    .setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
                break;
            case BlendMode::Multiply:
                target.setBlendEnable(true)
                    .setSrcBlend(nvrhi::BlendFactor::DstColor)
                    .setDestBlend(nvrhi::BlendFactor::Zero)
                    .setSrcBlendAlpha(nvrhi::BlendFactor::Zero)
                    .setDestBlendAlpha(nvrhi::BlendFactor::One);
                break;
            case BlendMode::Additive:
                target.setBlendEnable(true)
                    .setSrcBlend(nvrhi::BlendFactor::One)
                    .setDestBlend(nvrhi::BlendFactor::One)
                    .setSrcBlendAlpha(nvrhi::BlendFactor::One)
                    .setDestBlendAlpha(nvrhi::BlendFactor::One);
                break;
        }
    }
    nvrhi::FramebufferInfo info;
    for (const nvrhi::Format f : d.colorFormats) info.colorFormats.push_back(f);
    info.depthFormat = d.depthFormat;
    nvrhi::GraphicsPipelineHandle pipeline = gpu_->createGraphicsPipeline(desc, info);
    if (!pipeline) throw rhi::VulkanError("could not create pipeline " + d.name, VK_ERROR_INITIALIZATION_FAILED);
    return pipeline;
}

nvrhi::ComputePipelineHandle RenderContext::createComputePipeline(const std::string& shader, const char* entry) {
    const std::string key = shader + "|" + entry;
    {
        std::scoped_lock lock(pipelineCacheMutex_);
        if (auto it = computePipelineCache_.find(key); it != computePipelineCache_.end()) return it->second;
    }
    nvrhi::ComputePipelineDesc desc;
    desc.CS = shaders_->get(shader, entry);
    desc.bindingLayouts = {frameLayout_, bindless_->layout(), storageLayout_};
    nvrhi::ComputePipelineHandle pipeline = gpu_->createComputePipeline(desc);
    if (!pipeline) throw rhi::VulkanError("could not create compute pipeline " + shader, VK_ERROR_INITIALIZATION_FAILED);
    std::scoped_lock lock(pipelineCacheMutex_);
    return computePipelineCache_.emplace(key, pipeline).first->second;
}

nvrhi::BufferHandle RenderContext::createBuffer(std::span<const std::byte> bytes, bool vertex, bool index,
                                                const char* name, bool sharedHeap) {
    nvrhi::BufferDesc desc;
    desc.byteSize = std::max<std::uint64_t>(bytes.size(), 4);
    desc.debugName = name;
    desc.isVertexBuffer = vertex;
    desc.isIndexBuffer = index;
    desc.structStride = 0;
    desc.canHaveRawViews = !vertex && !index;
    desc.initialState = vertex ? nvrhi::ResourceStates::VertexBuffer
                               : index ? nvrhi::ResourceStates::IndexBuffer : nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.isVirtual = sharedHeap;  // memory from a shared heap
    nvrhi::BufferHandle buffer = sharedHeap ? gpu_->createBuffer(desc) : nullptr;
    if (buffer && !placeInHeap(buffer)) buffer = nullptr;
    if (!buffer) {  // e.g. larger than a heap: a buffer of its own
        desc.isVirtual = false;
        buffer = gpu_->createBuffer(desc);
    }
    if (!buffer) throw rhi::VulkanError(std::string("could not create buffer ") + name, VK_ERROR_OUT_OF_DEVICE_MEMORY);
    if (!bytes.empty()) upload([&](nvrhi::ICommandList* cmd) { cmd->writeBuffer(buffer, bytes.data(), bytes.size()); });
    return buffer;
}

bool RenderContext::placeInHeap(nvrhi::IBuffer* buffer) {
    constexpr std::uint64_t kHeapSize = 64ull << 20;
    const nvrhi::MemoryRequirements req = gpu_->getBufferMemoryRequirements(buffer);
    if (req.size == 0 || req.size > kHeapSize) return false;
    const std::uint64_t alignment = std::max<std::uint64_t>(req.alignment, 1);
    for (BufferHeap& h : bufferHeaps_) {
        const std::uint64_t offset = (h.used + alignment - 1) / alignment * alignment;
        if (offset + req.size <= kHeapSize && gpu_->bindBufferMemory(buffer, h.heap, offset)) {
            h.used = offset + req.size;
            return true;
        }
    }
    nvrhi::HeapDesc desc;
    desc.capacity = kHeapSize;
    desc.type = nvrhi::HeapType::DeviceLocal;
    desc.debugName = "MeshHeap";
    BufferHeap heap{gpu_->createHeap(desc), 0};
    if (!heap.heap || !gpu_->bindBufferMemory(buffer, heap.heap, 0)) return false;
    heap.used = req.size;
    bufferHeaps_.push_back(std::move(heap));
    return true;
}

nvrhi::TextureHandle RenderContext::createTexture(std::span<const std::span<const std::byte>> levels, std::uint32_t width,
                                                  std::uint32_t height, nvrhi::Format format, const char* name) {
    nvrhi::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = static_cast<std::uint32_t>(levels.size());
    desc.format = format;
    desc.debugName = name;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    nvrhi::TextureHandle texture = gpu_->createTexture(desc);
    if (!texture) throw rhi::VulkanError(std::string("could not create texture ") + name, VK_ERROR_OUT_OF_DEVICE_MEMORY);
    const nvrhi::FormatInfo& info = nvrhi::getFormatInfo(format);
    upload([&](nvrhi::ICommandList* cmd) {
        for (std::uint32_t mip = 0; mip < levels.size(); ++mip) {
            // A row of blocks: one texel for plain formats, 4 x 4 texels for BC / ASTC 4x4.
            const std::uint32_t w = std::max(width >> mip, 1u);
            const std::uint32_t blocksAcross = (w + info.blockSize - 1) / info.blockSize;
            cmd->writeTexture(texture, 0, mip, levels[mip].data(), static_cast<std::size_t>(blocksAcross) * info.bytesPerBlock);
        }
    });
    return texture;
}

nvrhi::TextureHandle RenderContext::createVolumeTexture(std::span<const std::byte> texels, std::uint32_t width,
                                                        std::uint32_t height, std::uint32_t depth, nvrhi::Format format,
                                                        const char* name) {
    nvrhi::TextureDesc desc;
    desc.dimension = nvrhi::TextureDimension::Texture3D;
    desc.width = width;
    desc.height = height;
    desc.depth = depth;
    desc.format = format;
    desc.debugName = name;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    nvrhi::TextureHandle texture = gpu_->createTexture(desc);
    if (!texture) throw rhi::VulkanError(std::string("could not create texture ") + name, VK_ERROR_OUT_OF_DEVICE_MEMORY);
    const std::size_t row = static_cast<std::size_t>(width) * nvrhi::getFormatInfo(format).bytesPerBlock;
    upload([&](nvrhi::ICommandList* cmd) { cmd->writeTexture(texture, 0, 0, texels.data(), row, row * height); });
    return texture;
}

std::string RenderContext::describeDevices(bool requirePresentation) {
    rhi::InstanceConfig ic;
    ic.applicationName = "Lumora (device query)";
    rhi::Instance instance(ic);
    std::string out = std::format("Vulkan loader: {}\n", rhi::versionString(instance.loaderVersion()));
    for (const auto& c : rhi::enumerateDevices(instance.handle(), requirePresentation)) {
        const auto& caps = c.caps;
        out += std::format("[{}] {}\n    type: {}  driver: {} {}\n    Vulkan: {}  VRAM: {} MiB\n", c.index, caps.name,
                           caps.typeName(), caps.driverName, caps.driverInfo, rhi::versionString(caps.apiVersion),
                           caps.deviceLocalBytes >> 20);
        out += std::format("    timestamps: {}  ray tracing: {}  ray query: {}  mesh shaders: {}\n",
                           caps.timestamps ? "yes" : "no",
                           caps.rayTracingPipeline && caps.accelerationStructure ? "yes" : "no",
                           caps.rayQuery ? "yes" : "no", caps.meshShader ? "yes" : "no");
        out += std::format("    status: {}\n", c.suitable ? "SUITABLE" : "unsuitable - " + c.rejectReason);
    }
    return out;
}

} // namespace lumora::render
