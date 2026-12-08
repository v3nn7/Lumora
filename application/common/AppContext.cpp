#include "common/AppContext.hpp"

#include "common/QtLogSink.hpp"
#include "core/Log.hpp"
#include "renderer/RenderContext.hpp"
#include "renderer/Renderer.hpp"
#include "renderer/RenderThread.hpp"

#include <QPointer>
#include <QTimer>
#include <QVulkanInstance>

#include <algorithm>
#include <chrono>
#include <future>

namespace lumora::app {

namespace {

/// Every WSI extension the loader offers; Qt picks the one matching the active platform plugin.
std::vector<std::string> surfaceExtensions() {
    const auto available = rhi::Instance::availableExtensions();
    std::vector<std::string> result;
    for (const char* name : {"VK_KHR_surface", "VK_KHR_android_surface", "VK_KHR_wayland_surface",
                             "VK_KHR_xcb_surface", "VK_KHR_xlib_surface", "VK_KHR_win32_surface"}) {
        if (std::ranges::find(available, name) != available.end()) result.emplace_back(name);
    }
    return result;
}

} // namespace

struct AppContext::AsyncInitState {
    struct Result {
        render::GraphicsBackend backend = render::GraphicsBackend::Vulkan;
        std::unique_ptr<render::RenderContext> renderContext;
        std::unique_ptr<render::Renderer> renderer;
        QString error;
    };
    std::future<Result> future;
};

AppContext::AppContext(AppOptions options)
    : options_(std::move(options)), recent_(ProjectRegistry::defaultStorageFile()), logBridge_(std::make_unique<LogBridge>()) {
    qRegisterMetaType<UiLogEntry>("lumora::app::UiLogEntry");
    logSink_ = std::make_shared<QtLogSink>(*logBridge_);
    Logger::instance().addSink(logSink_);
    if (auto loaded = recent_.load(); !loaded) {
        log::warn("Hub", "{}", loaded.error().message);
    }
}

AppContext::~AppContext() {
    initPollTimer_.reset();
    initWaiters_.clear();
    if (asyncInit_ && asyncInit_->future.valid()) {
        try {
            (void)asyncInit_->future.get();
        } catch (...) {
        }
    }
    asyncInit_.reset();
    renderThread_.reset();
    qvk_.reset();
    renderer_.reset();
    renderContext_.reset();
    Logger::instance().removeSink(logSink_);
}

bool AppContext::validationEnabled() const noexcept {
#if defined(LUMORA_DEBUG)
    return options_.validation.value_or(true);
#else
    return options_.validation.value_or(false);
#endif
}

bool AppContext::finalizeAsyncInit() {
    if (!asyncInit_ || !asyncInit_->future.valid()) return renderer_ != nullptr;
    initPollTimer_.reset();
    initAttempted_ = true;
    AsyncInitState::Result res = asyncInit_->future.get();
    asyncInit_.reset();
    if (!res.error.isEmpty()) {
        rendererError_ = res.error;
        log::error("Renderer", "graphics initialisation failed: {}", res.error.toStdString());
        return false;
    }
    try {
        renderContext_ = std::move(res.renderContext);
        renderer_ = std::move(res.renderer);
        if (res.backend == render::GraphicsBackend::Vulkan) {
            qvk_ = std::make_unique<QVulkanInstance>();
            qvk_->setVkInstance(renderContext_->instance().handle());
            if (!qvk_->create()) {
                throw rhi::VulkanError("QVulkanInstance could not adopt the Vulkan instance", VK_ERROR_INITIALIZATION_FAILED);
            }
        }
        return true;
    } catch (const std::exception& e) {
        rendererError_ = QString::fromUtf8(e.what());
        log::error("Renderer", "graphics initialisation failed: {}", e.what());
        qvk_.reset();
        renderer_.reset();
        renderContext_.reset();
        return false;
    }
}

void AppContext::initRendererAsync(QObject* receiver, std::function<void(bool)> onReady) {
    if (initAttempted_ && !(asyncInit_ && asyncInit_->future.valid())) {
        if (onReady) onReady(renderer_ != nullptr);
        return;
    }
    if (receiver != nullptr && onReady) {
        QPointer<QObject> guard(receiver);
        initWaiters_.emplace_back(receiver, [guard, fn = std::move(onReady)](bool ok) {
            if (guard) fn(ok);
        });
    }
    if (!asyncInit_ || !asyncInit_->future.valid()) {
        render::RenderContextConfig config;
        config.enableValidation = validationEnabled();
        config.gpuIndex = options_.gpuIndex;
        if (auto backend = render::parseBackend(options_.backend)) config.backend = *backend;
        if (auto backend = render::parseBackend(qEnvironmentVariable("LUMORA_BACKEND").toStdString())) config.backend = *backend;
        config.warp = qEnvironmentVariableIntValue("LUMORA_WARP") == 1;
        if (config.backend == render::GraphicsBackend::D3D12 && !render::d3d12::compiledIn()) {
            log::warn("Renderer", "this build has no Direct3D 12 back end; using Vulkan");
            config.backend = render::GraphicsBackend::Vulkan;
        }
        asyncInit_ = std::make_unique<AsyncInitState>();
        asyncInit_->future = std::async(std::launch::async, [config]() mutable -> AsyncInitState::Result {
            AsyncInitState::Result out;
            out.backend = config.backend;
            try {
                if (config.backend == render::GraphicsBackend::Vulkan) {
                    config.instanceExtensions = surfaceExtensions();
                    if (std::ranges::find(config.instanceExtensions, "VK_KHR_surface") == config.instanceExtensions.end()) {
                        throw rhi::UnsupportedHardwareError(
                            "the Vulkan loader offers no VK_KHR_surface; cannot present to windows");
                    }
                }
                out.renderContext = std::make_unique<render::RenderContext>(config);
                out.renderer = std::make_unique<render::Renderer>(*out.renderContext);
            } catch (const std::exception& e) {
                out.error = QString::fromUtf8(e.what());
                out.renderer.reset();
                out.renderContext.reset();
            }
            return out;
        });
        initPollTimer_ = std::make_unique<QTimer>();
        initPollTimer_->setInterval(40);
        QObject::connect(initPollTimer_.get(), &QTimer::timeout, [this] {
            if (!asyncInit_ || !asyncInit_->future.valid()) {
                initPollTimer_.reset();
                return;
            }
            if (asyncInit_->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            const bool ok = finalizeAsyncInit();
            auto waiters = std::move(initWaiters_);
            initWaiters_.clear();
            for (auto& [obj, fn] : waiters) {
                if (fn) fn(ok);
            }
        });
        initPollTimer_->start();
    }
}

bool AppContext::initRenderer() {
    if (asyncInit_ && asyncInit_->future.valid()) {
        const bool ok = finalizeAsyncInit();
        auto waiters = std::move(initWaiters_);
        initWaiters_.clear();
        for (auto& [obj, fn] : waiters) {
            if (fn) fn(ok);
        }
        return ok;
    }
    if (initAttempted_) return renderer_ != nullptr;
    initAttempted_ = true;
    try {
        render::RenderContextConfig config;
        config.enableValidation = validationEnabled();
        config.gpuIndex = options_.gpuIndex;
        if (auto backend = render::parseBackend(options_.backend)) config.backend = *backend;
        if (auto backend = render::parseBackend(qEnvironmentVariable("LUMORA_BACKEND").toStdString())) config.backend = *backend;
        config.warp = qEnvironmentVariableIntValue("LUMORA_WARP") == 1;
        if (config.backend == render::GraphicsBackend::D3D12 && !render::d3d12::compiledIn()) {
            log::warn("Renderer", "this build has no Direct3D 12 back end; using Vulkan");
            config.backend = render::GraphicsBackend::Vulkan;
        }
        if (config.backend == render::GraphicsBackend::Vulkan) {
            config.instanceExtensions = surfaceExtensions();
            if (std::ranges::find(config.instanceExtensions, "VK_KHR_surface") == config.instanceExtensions.end()) {
                throw rhi::UnsupportedHardwareError("the Vulkan loader offers no VK_KHR_surface; cannot present to windows");
            }
        }
        renderContext_ = std::make_unique<render::RenderContext>(config);
        renderer_ = std::make_unique<render::Renderer>(*renderContext_);

        if (config.backend == render::GraphicsBackend::Vulkan) {  // Direct3D 12 presents through window handles
            qvk_ = std::make_unique<QVulkanInstance>();
            qvk_->setVkInstance(renderContext_->instance().handle());
            if (!qvk_->create()) {
                throw rhi::VulkanError("QVulkanInstance could not adopt the Vulkan instance", VK_ERROR_INITIALIZATION_FAILED);
            }
        }
        return true;
    } catch (const std::exception& e) {
        rendererError_ = QString::fromUtf8(e.what());
        log::error("Renderer", "graphics initialisation failed: {}", e.what());
        qvk_.reset();
        renderer_.reset();
        renderContext_.reset();
        return false;
    }
}

render::Renderer* AppContext::renderer() { return initRenderer() ? renderer_.get() : nullptr; }

render::RenderContext* AppContext::renderContext() { return initRenderer() ? renderContext_.get() : nullptr; }

render::RenderThread* AppContext::renderThread() {
    if (!initRenderer()) return nullptr;
    if (!renderThread_ && render::RenderThread::enabledByEnvironment()) renderThread_ = std::make_unique<render::RenderThread>();
    return renderThread_.get();
}

QVulkanInstance* AppContext::vulkanInstance() { return initRenderer() ? qvk_.get() : nullptr; }

void AppContext::saveRecentProjects() {
    if (auto saved = recent_.save(); !saved) {
        log::warn("Hub", "could not save recent projects: {}", saved.error().message);
    }
}

} // namespace lumora::app
