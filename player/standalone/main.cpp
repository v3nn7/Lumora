#include "StandalonePlayer.hpp"

#include "core/Log.hpp"

#include <cstdlib>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    lumora::player::StandalonePlayerConfig cfg;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if ((arg == "--project" || arg == "-p") && i + 1 < argc) {
            cfg.projectPath = argv[++i];
        } else if (arg == "--scene" && i + 1 < argc) {
            cfg.sceneOverride = argv[++i];
        } else if (arg == "--width" && i + 1 < argc) {
            cfg.width = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            cfg.height = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--fullscreen") {
            cfg.fullscreen = true;
        } else if (arg == "--headless") {
            cfg.headless = true;
        } else if (arg == "--frames" && i + 1 < argc) {
            cfg.maxFrames = static_cast<std::uint64_t>(std::atoll(argv[++i]));
        } else if (arg == "--backend" && i + 1 < argc) {
            cfg.backend = argv[++i];
        } else if (arg == "--host-game" && i + 1 < argc) {
            cfg.hostGamePort = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (arg == "--join-game" && i + 1 < argc) {
            cfg.joinGameAddress = argv[++i];
        } else if (arg == "--password" && i + 1 < argc) {
            cfg.password = argv[++i];
        }
    }

    lumora::player::StandalonePlayer player;
    if (auto init = player.initialize(cfg); !init) {
        std::cerr << "lumora-player: " << init.error().message << "\n";
        return 1;
    }
    return player.run();
}
