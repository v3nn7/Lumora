#pragma once

#include "core/Error.hpp"
#include "input/InputState.hpp"
#include "project/Project.hpp"
#include "runtime/Simulation.hpp"
#include "scene/Camera.hpp"
#include "scene/Scene.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace lumora::player {

/// Configuration for the Qt-free standalone player (desktop SDL3, Emscripten HTML5, or headless).
struct StandalonePlayerConfig {
    std::filesystem::path projectPath;
    std::string sceneOverride;
    std::string title = "Lumora Player";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    bool fullscreen = false;
    bool headless = false;
    bool enableAudio = true;
    std::uint64_t maxFrames = 0;  // 0 = unlimited
    std::string backend = "auto"; // "auto", "vulkan", "d3d12", "webgpu"
    std::uint16_t hostGamePort = 0;
    std::string joinGameAddress;
    std::string password;
};

/// Qt-free game runtime host. Drives fixed-timestep simulation, input, audio, networking, and
/// platform windowing (SDL3 on desktop, HTML5 canvas on Emscripten, or headless for CI/servers).
class StandalonePlayer {
public:
    StandalonePlayer();
    ~StandalonePlayer();
    StandalonePlayer(const StandalonePlayer&) = delete;
    StandalonePlayer& operator=(const StandalonePlayer&) = delete;

    [[nodiscard]] Result<> initialize(const StandalonePlayerConfig& config);
    /// Advances one frame by `dtSeconds` (clamped). Returns false when exit is requested.
    [[nodiscard]] bool stepFrame(double dtSeconds);
    /// Runs the platform main loop until exit (or Emscripten hands control to the browser).
    [[nodiscard]] int run();
    void requestQuit() noexcept { quitRequested_ = true; }
    void shutdown();

    [[nodiscard]] bool isInitialized() const noexcept { return initialized_; }
    [[nodiscard]] bool quitRequested() const noexcept { return quitRequested_; }
    [[nodiscard]] std::uint64_t frameCount() const noexcept { return frameCount_; }
    [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
    [[nodiscard]] std::uint32_t height() const noexcept { return height_; }
    [[nodiscard]] Scene* scene() noexcept { return scene_.get(); }
    [[nodiscard]] Simulation* simulation() noexcept { return simulation_.get(); }
    [[nodiscard]] InputState& input() noexcept { return input_; }
    [[nodiscard]] CameraView activeCameraView() const;

    void onResize(std::uint32_t width, std::uint32_t height) noexcept;

private:
    bool pollPlatformEvents();
    void syncCamera();

    StandalonePlayerConfig config_;
    std::unique_ptr<Project> project_;
    std::unique_ptr<Scene> scene_;
    std::unique_ptr<Simulation> simulation_;
    InputState input_;
    CameraView cameraView_;
    std::uint32_t width_ = 1280;
    std::uint32_t height_ = 720;
    std::uint64_t frameCount_ = 0;
    bool initialized_ = false;
    bool quitRequested_ = false;
    bool freeCam_ = false;
    void* nativeWindow_ = nullptr;  // SDL_Window* when LUMORA_HAS_SDL3
};

} // namespace lumora::player
