#include "StandalonePlayer.hpp"

#include "core/Log.hpp"
#include "core/Profiler.hpp"
#include "runtime/AudioWorld.hpp"
#include "runtime/net/NetSession.hpp"
#include "scene/SceneSerializer.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/html5.h>
#elif defined(LUMORA_HAS_SDL3) && LUMORA_HAS_SDL3
#include <SDL3/SDL.h>
#endif

namespace lumora::player {

namespace {

#if defined(LUMORA_HAS_SDL3) && LUMORA_HAS_SDL3 && !defined(__EMSCRIPTEN__)
Key mapSdlKey(SDL_Keycode key) noexcept {
    switch (key) {
        case SDLK_W: return Key::W;
        case SDLK_A: return Key::A;
        case SDLK_S: return Key::S;
        case SDLK_D: return Key::D;
        case SDLK_Q: return Key::Q;
        case SDLK_E: return Key::E;
        case SDLK_SPACE: return Key::Space;
        case SDLK_LSHIFT:
        case SDLK_RSHIFT: return Key::LeftShift;
        case SDLK_ESCAPE: return Key::Escape;
        case SDLK_UP: return Key::Up;
        case SDLK_DOWN: return Key::Down;
        case SDLK_LEFT: return Key::Left;
        case SDLK_RIGHT: return Key::Right;
        default: return Key::Count;
    }
}
#endif

#if defined(__EMSCRIPTEN__)
EM_BOOL onEmscriptenResize(int, const EmscriptenUiEvent*, void* userData) {
    auto* self = static_cast<StandalonePlayer*>(userData);
    double cssW = 1280.0, cssH = 720.0;
    emscripten_get_element_css_size("#canvas", &cssW, &cssH);
    const double dpr = emscripten_get_device_pixel_ratio();
    const auto w = static_cast<std::uint32_t>(std::max(1.0, cssW * dpr));
    const auto h = static_cast<std::uint32_t>(std::max(1.0, cssH * dpr));
    emscripten_set_canvas_element_size("#canvas", static_cast<int>(w), static_cast<int>(h));
    self->onResize(w, h);
    return EM_TRUE;
}

void emscriptenMainLoopTick(void* userData) {
    auto* self = static_cast<StandalonePlayer*>(userData);
    if (!self->stepFrame(1.0 / 60.0)) {
        emscripten_cancel_main_loop();
        self->shutdown();
    }
}
#endif

} // namespace

StandalonePlayer::StandalonePlayer() = default;

StandalonePlayer::~StandalonePlayer() {
    shutdown();
}

Result<> StandalonePlayer::initialize(const StandalonePlayerConfig& config) {
    config_ = config;
    width_ = std::max(config.width, 1u);
    height_ = std::max(config.height, 1u);
    frameCount_ = 0;
    quitRequested_ = false;

    if (!config.projectPath.empty()) {
        auto opened = Project::load(config.projectPath);
        if (!opened) return std::unexpected(opened.error());
        project_ = std::make_unique<Project>(std::move(*opened));

        std::filesystem::path sceneFile;
        if (!config.sceneOverride.empty()) {
            sceneFile = std::filesystem::path(config.sceneOverride);
            if (sceneFile.is_relative()) sceneFile = project_->rootDir() / sceneFile;
        } else {
            sceneFile = project_->defaultScenePath();
        }
        auto loaded = SceneSerializer::load(sceneFile);
        if (!loaded) return std::unexpected(loaded.error());
        scene_ = std::move(*loaded);
    } else {
        scene_ = std::make_unique<Scene>("StandaloneEmpty");
    }

    simulation_ = std::make_unique<Simulation>(*scene_);
    if (project_) {
        simulation_->setProjectRoot(project_->rootDir());
    }
    if (config.enableAudio && !config.headless) {
        const std::filesystem::path root = project_ ? project_->rootDir() : std::filesystem::path{};
        auto audio = AudioWorld::create(*scene_, {root, true});
        if (audio) {
            simulation_->setAudio(std::move(*audio));
        } else {
            log::warn("StandalonePlayer", "Audio disabled: {}", audio.error().message);
        }
    }
    simulation_->setScripts(&input_);

    if (config.hostGamePort != 0) {
        if (auto res = simulation_->network().host(config.hostGamePort, config.password); !res) {
            return std::unexpected(res.error());
        }
    } else if (!config.joinGameAddress.empty()) {
        if (auto res = simulation_->network().join(config.joinGameAddress, config.password); !res) {
            return std::unexpected(res.error());
        }
    }

#if defined(__EMSCRIPTEN__)
    if (!config.headless) {
        emscripten_set_resize_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_FALSE, onEmscriptenResize);
        onEmscriptenResize(0, nullptr, this);
    }
#elif defined(LUMORA_HAS_SDL3) && LUMORA_HAS_SDL3
    if (!config.headless) {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
            return makeError("SDL_Init failed: {}", SDL_GetError());
        }
        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
        if (config.fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
        if (config.backend != "webgpu" && config.backend != "d3d12") {
            flags |= SDL_WINDOW_VULKAN;
        }
        SDL_Window* win = SDL_CreateWindow(config.title.c_str(), static_cast<int>(width_),
                                           static_cast<int>(height_), flags);
        if (win == nullptr) {
            SDL_Quit();
            return makeError("SDL_CreateWindow failed: {}", SDL_GetError());
        }
        nativeWindow_ = win;
    }
#endif

    syncCamera();
    initialized_ = true;
    log::info("StandalonePlayer", "Initialized Qt-free player ({}x{}, headless={}, backend={})",
              width_, height_, config.headless, config.backend);
    return {};
}

bool StandalonePlayer::pollPlatformEvents() {
#if defined(LUMORA_HAS_SDL3) && LUMORA_HAS_SDL3 && !defined(__EMSCRIPTEN__)
    if (nativeWindow_ == nullptr) return !quitRequested_;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_EVENT_QUIT:
                quitRequested_ = true;
                break;
            case SDL_EVENT_WINDOW_RESIZED:
                onResize(static_cast<std::uint32_t>(std::max(1, ev.window.data1)),
                         static_cast<std::uint32_t>(std::max(1, ev.window.data2)));
                break;
            case SDL_EVENT_KEY_DOWN:
                if (ev.key.key == SDLK_ESCAPE) quitRequested_ = true;
                else if (ev.key.key == SDLK_F8) freeCam_ = !freeCam_;
                else if (ev.key.key == SDLK_F11) {
                    auto* win = static_cast<SDL_Window*>(nativeWindow_);
                    const bool isFs = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
                    SDL_SetWindowFullscreen(win, !isFs);
                } else if (const Key k = mapSdlKey(ev.key.key); k != Key::Count) {
                    input_.setKey(k, true);
                }
                break;
            case SDL_EVENT_KEY_UP:
                if (const Key k = mapSdlKey(ev.key.key); k != Key::Count) {
                    input_.setKey(k, false);
                }
                break;
            default:
                break;
        }
    }
#endif
    return !quitRequested_;
}

void StandalonePlayer::syncCamera() {
    if (!scene_) return;
    const entt::entity camEnt = scene_->primaryCamera();
    const float aspect = static_cast<float>(width_) / static_cast<float>(std::max(height_, 1u));
    if (camEnt != entt::null && scene_->registry().all_of<CameraComponent>(camEnt)) {
        const auto& c = scene_->registry().get<CameraComponent>(camEnt);
        const glm::mat4 world = scene_->worldMatrix(camEnt);
        cameraView_.position = glm::vec3(world[3]);
        cameraView_.view = glm::inverse(world);
        cameraView_.fovYRadians = glm::radians(c.fovDeg);
        cameraView_.nearPlane = c.nearPlane;
        cameraView_.aspect = aspect;
        cameraView_.projection = perspectiveReverseZ(cameraView_.fovYRadians, aspect, cameraView_.nearPlane);
    } else {
        cameraView_.position = {0.0f, 2.0f, 5.0f};
        cameraView_.view = glm::lookAt(cameraView_.position, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        cameraView_.aspect = aspect;
        cameraView_.projection = perspectiveReverseZ(cameraView_.fovYRadians, aspect, cameraView_.nearPlane);
    }
}

bool StandalonePlayer::stepFrame(double dtSeconds) {
    if (!initialized_ || quitRequested_) return false;
    LUMORA_PROFILE_ZONE_NAMED("StandalonePlayer::stepFrame");

    if (!pollPlatformEvents()) return false;

    const double clampedDt = std::clamp(dtSeconds, 0.0, 0.25);
    simulation_->advance(clampedDt);
    syncCamera();
    input_.endFrame();
    ++frameCount_;
    LUMORA_PROFILE_FRAME();

    if (config_.maxFrames > 0 && frameCount_ >= config_.maxFrames) {
        quitRequested_ = true;
        return false;
    }
    return true;
}

int StandalonePlayer::run() {
    if (!initialized_) return 1;

#if defined(__EMSCRIPTEN__)
    if (!config_.headless) {
        emscripten_set_main_loop_arg(emscriptenMainLoopTick, this, 0, EM_TRUE);
        return 0;
    }
#endif

    auto last = std::chrono::steady_clock::now();
    while (!quitRequested_) {
        const auto now = std::chrono::steady_clock::now();
        const double dt = config_.headless
                              ? Simulation::kDefaultFixedStep
                              : std::chrono::duration<double>(now - last).count();
        last = now;
        if (!stepFrame(dt)) break;
    }
    shutdown();
    return 0;
}

void StandalonePlayer::shutdown() {
    if (!initialized_) return;
    simulation_.reset();
    scene_.reset();
    project_.reset();
#if defined(LUMORA_HAS_SDL3) && LUMORA_HAS_SDL3 && !defined(__EMSCRIPTEN__)
    if (nativeWindow_ != nullptr) {
        SDL_DestroyWindow(static_cast<SDL_Window*>(nativeWindow_));
        nativeWindow_ = nullptr;
        SDL_Quit();
    }
#endif
    initialized_ = false;
}

CameraView StandalonePlayer::activeCameraView() const {
    return cameraView_;
}

void StandalonePlayer::onResize(std::uint32_t width, std::uint32_t height) noexcept {
    width_ = std::max(width, 1u);
    height_ = std::max(height, 1u);
}

} // namespace lumora::player
