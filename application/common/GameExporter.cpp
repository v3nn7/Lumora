#include "common/GameExporter.hpp"

#include "common/ProjectUi.hpp"
#include "core/Log.hpp"
#include "core/PakArchive.hpp"
#include "renderer/TextureCooker.hpp"
#include "runtime/LuaScript.hpp"

#include <QCoreApplication>

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <system_error>

namespace lumora::app {

namespace {

namespace fs = std::filesystem;

Result<> copyTree(const fs::path& from, const fs::path& to, const std::function<bool(const fs::path&)>& skip) {
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) return makeError("cannot create {}: {}", to.string(), ec.message());
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        const fs::path relative = fs::relative(it->path(), from, ec);
        if (skip && skip(relative)) {
            if (it->is_directory()) it.disable_recursion_pending();
            continue;
        }
        const fs::path target = to / relative;
        if (it->is_symlink()) {
            fs::copy_symlink(it->path(), target, ec);
        } else if (it->is_directory()) {
            fs::create_directories(target, ec);
        } else {
            fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
        }
        if (ec) return makeError("cannot copy {}: {}", it->path().string(), ec.message());
    }
    if (ec) return makeError("cannot read {}: {}", from.string(), ec.message());
    return {};
}

bool isWindows(std::string_view platform) { return platform.starts_with("windows"); }
bool isWeb(std::string_view platform) { return platform == "web" || platform == "web-wasm"; }
bool isAndroid(std::string_view platform) { return platform == "android" || platform == "android-arm64"; }

std::string sanitizeAndroidId(std::string_view name) {
    std::string slug;
    for (unsigned char c : name) {
        if (std::isalnum(c)) slug.push_back(static_cast<char>(std::tolower(c)));
    }
    if (slug.empty() || std::isdigit(static_cast<unsigned char>(slug.front()))) slug = "game" + slug;
    return "com.lumora." + slug;
}

fs::path ownInstallation() { return toPath(QCoreApplication::applicationDirPath()).parent_path(); }

Result<fs::path> exportWebGame(const GameExport& request, const fs::path& runtime) {
    std::error_code ec;
    if (fs::exists(request.output, ec) && !fs::is_empty(request.output, ec)) {
        return makeError("{} is not empty: choose an empty or new folder", request.output.string());
    }
    if (fs::weakly_canonical(request.output, ec).string().starts_with(
            fs::weakly_canonical(request.projectRoot, ec).string())) {
        return makeError("export into a folder outside the project");
    }
    fs::create_directories(request.output, ec);
    if (ec) return makeError("cannot create {}: {}", request.output.string(), ec.message());

    // Copy Emscripten WebGPU runtime files if Web Build Support is installed.
    bool hasWasmRuntime = false;
    if (!runtime.empty() && fs::is_directory(runtime / "bin", ec)) {
        for (const char* f : {"lumora-player.js", "lumora-player.wasm", "lumora-player.data", "lumora-player.worker.js"}) {
            const fs::path src = runtime / "bin" / f;
            if (fs::is_regular_file(src, ec)) {
                fs::copy_file(src, request.output / f, fs::copy_options::overwrite_existing, ec);
                if (std::string_view(f) == "lumora-player.wasm") hasWasmRuntime = true;
            }
        }
    }
    if (!hasWasmRuntime && request.warnings != nullptr) {
        request.warnings->push_back(
            "Web Build Support (lumora-player.wasm) is not installed; exported Game/, index.html and serve.py shell. "
            "Install Web Build Support from the Hub or build with Emscripten to populate lumora-player.wasm.");
    }

    // Pack & encrypt Game/Game.lpak if requested (same LZ4 + stripped LuaLum bytecode as desktop).
    if (request.packAndEncrypt) {
        PakWriter pak;
        for (auto it = fs::recursive_directory_iterator(request.projectRoot, ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const fs::path rel = fs::relative(it->path(), request.projectRoot, ec);
            if (ec || rel.empty()) continue;
            const std::string first = rel.begin()->string();
            if (first == "Saved" || first == ".git" || first == "Cooked") continue;
            std::ifstream in(it->path(), std::ios::binary);
            if (!in) continue;
            std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const auto ext = rel.extension();
            const bool isLua = (first == "Scripts") && (ext == ".lualum" || ext == ".luau" || ext == ".lua");
            if (isLua) {
                std::vector<std::uint8_t> bytecode;
                std::string compileErr;
                if (!LuaHost::compileBytecode(raw, rel.generic_string(), bytecode, compileErr, true)) {
                    return makeError("cannot compile {}: {}", rel.generic_string(), compileErr);
                }
                pak.addFile(rel.generic_string(), bytecode, true);
            } else {
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(raw.data());
                pak.addFile(rel.generic_string(), std::span<const std::uint8_t>(bytes, raw.size()), false);
            }
        }
        PakWriter::ProgressCallback pakProgress;
        if (request.progress) {
            pakProgress = [&](std::size_t done, std::size_t total, const std::string& path) {
                return request.progress(done, total, path.empty() ? std::string() : ("Game.lpak: " + path));
            };
        }
        if (auto written = pak.write(request.output / "Game" / "Game.lpak", request.encryptionPassphrase, pakProgress);
            !written) {
            return std::unexpected(written.error());
        }
    }

    // Copy game assets (Luau and visual scripts run directly on Web without native compilation).
    auto copied = copyTree(request.projectRoot, request.output / "Game", [&](const fs::path& relative) {
        const std::string first = relative.begin()->string();
        if (first == "Saved" || first == ".git" || first == "Cooked") return true;
        std::error_code e;
        if (fs::is_directory(request.projectRoot / relative, e)) return false;
        const auto ext = relative.extension();
        if (request.packAndEncrypt) {
            if (ext == ".lualum" || ext == ".luau" || ext == ".lua" || ext == ".lgraph" || ext == ".lobj" ||
                ext == ".lscene" || ext == ".lmat" || ext == ".lmgraph" || ext == ".lprefab" || ext == ".lui") {
                return true;
            }
        }
        if (first != "Scripts") return false;
        return ext != ".lualum" && ext != ".luau" && ext != ".lua" && ext != ".lgraph";
    });
    if (!copied) return std::unexpected(copied.error());

    // Write responsive WebGPU HTML5 host page.
    const fs::path indexHtml = request.output / "index.html";
    {
        std::ofstream out(indexHtml, std::ios::binary);
        out << "<!DOCTYPE html>\n"
            << "<html lang=\"en\">\n"
            << "<head>\n"
            << "  <meta charset=\"utf-8\">\n"
            << "  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">\n"
            << "  <title>" << request.name << " — Lumora Engine</title>\n"
            << "  <style>\n"
            << "    html, body { margin: 0; padding: 0; width: 100%; height: 100%; background: #0e1015; color: #e6e9ef; font-family: system-ui, sans-serif; overflow: hidden; }\n"
            << "    #canvas { width: 100vw; height: 100vh; display: block; }\n"
            << "    #overlay { position: fixed; inset: 0; display: flex; flex-direction: column; align-items: center; justify-content: center; background: rgba(14,16,21,0.92); gap: 12px; }\n"
            << "    #overlay.hidden { display: none; }\n"
            << "    .btn { position: fixed; right: 12px; bottom: 12px; background: #1e2430; color: #e6e9ef; border: 1px solid #354055; border-radius: 6px; padding: 6px 12px; cursor: pointer; }\n"
            << "  </style>\n"
            << "</head>\n"
            << "<body>\n"
            << "  <canvas id=\"canvas\" oncontextmenu=\"event.preventDefault()\" tabindex=\"-1\"></canvas>\n"
            << "  <div id=\"overlay\"><h2 id=\"title\">" << request.name << "</h2><p id=\"status\">Initializing WebGPU runtime...</p></div>\n"
            << "  <button class=\"btn\" onclick=\"document.getElementById('canvas').requestFullscreen?.()\">Fullscreen</button>\n"
            << "  <script>\n"
            << "    const statusEl = document.getElementById('status');\n"
            << "    if (!navigator.gpu) {\n"
            << "      statusEl.textContent = 'WebGPU is not supported in this browser. Please use Chrome/Edge 113+ or Firefox/Safari with WebGPU enabled.';\n"
            << "    } else {\n"
            << "      window.Module = {\n"
            << "        canvas: document.getElementById('canvas'),\n"
            << "        arguments: ['--project', '/Game', '--backend', 'webgpu'],\n"
            << "        onRuntimeInitialized: () => document.getElementById('overlay').classList.add('hidden'),\n"
            << "        setStatus: (t) => { if (t) statusEl.textContent = t; }\n"
            << "      };\n"
            << "    }\n"
            << "  </script>\n"
            << "  <script async src=\"lumora-player.js\"></script>\n"
            << "</body>\n"
            << "</html>\n";
    }

    // Local preview server with COOP/COEP headers for WebGPU & optional WASM pthreads.
    const fs::path servePy = request.output / "serve.py";
    {
        std::ofstream out(servePy, std::ios::binary);
        out << "#!/usr/bin/env python3\n"
            << "import http.server, socketserver, sys, webbrowser, threading\n"
            << "PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8080\n"
            << "class Handler(http.server.SimpleHTTPRequestHandler):\n"
            << "    def end_headers(self):\n"
            << "        self.send_header('Cross-Origin-Opener-Policy', 'same-origin')\n"
            << "        self.send_header('Cross-Origin-Embedder-Policy', 'require-corp')\n"
            << "        super().end_headers()\n"
            << "url = f'http://localhost:{PORT}'\n"
            << "print(f'Serving Lumora Web build at {url}')\n"
            << "threading.Timer(0.4, lambda: webbrowser.open(url)).start()\n"
            << "socketserver.TCPServer(('', PORT), Handler).serve_forever()\n";
    }
    {
        std::ofstream out(request.output / "lumora-web.json", std::ios::binary);
        out << "{\n"
            << "  \"name\": \"" << request.name << "\",\n"
            << "  \"platform\": \"web-wasm\",\n"
            << "  \"entry\": \"index.html\",\n"
            << "  \"hasWasmRuntime\": " << (hasWasmRuntime ? "true" : "false") << ",\n"
            << "  \"packed\": " << (request.packAndEncrypt ? "true" : "false") << "\n"
            << "}\n";
    }
    {
        std::ofstream out(request.output / "run-web.bat", std::ios::binary);
        out << "@echo off\r\ncd /d \"%~dp0\"\r\npython serve.py 8080\r\n";
    }

    if (!fs::exists(indexHtml, ec)) return makeError("cannot write {}", indexHtml.string());
    log::info("Export", "exported '{}' for web-wasm to {}", request.name, request.output.string());
    return indexHtml;
}

Result<fs::path> exportAndroidGame(const GameExport& request, const fs::path& runtime) {
    std::error_code ec;
    if (fs::exists(request.output, ec) && !fs::is_empty(request.output, ec)) {
        return makeError("{} is not empty: choose an empty or new folder", request.output.string());
    }
    if (fs::weakly_canonical(request.output, ec).string().starts_with(
            fs::weakly_canonical(request.projectRoot, ec).string())) {
        return makeError("export into a folder outside the project");
    }
    const fs::path appDir = request.output / "app";
    const fs::path assetsGameDir = appDir / "src" / "main" / "assets" / "Game";
    const fs::path jniArm64Dir = appDir / "src" / "main" / "jniLibs" / "arm64-v8a";
    fs::create_directories(assetsGameDir, ec);
    fs::create_directories(jniArm64Dir, ec);
    if (ec) return makeError("cannot create {}: {}", request.output.string(), ec.message());

    bool hasAndroidRuntime = false;
    if (!runtime.empty() && fs::is_directory(runtime / "lib", ec)) {
        for (auto it = fs::directory_iterator(runtime / "lib", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            if (it->is_regular_file() && it->path().extension() == ".so") {
                fs::copy_file(it->path(), jniArm64Dir / it->path().filename(), fs::copy_options::overwrite_existing, ec);
                if (it->path().filename().string().find("Lumora") != std::string::npos) hasAndroidRuntime = true;
            }
        }
    }
    if (!hasAndroidRuntime && request.warnings != nullptr) {
        request.warnings->push_back(
            "Android Build Support (libLumora_arm64-v8a.so) is not installed; exported Android Gradle project and Game assets. "
            "Build with `scripts/build-android.ps1` or install Android Build Support to bundle the native arm64-v8a library.");
    }

    if (request.packAndEncrypt) {
        PakWriter pak;
        for (auto it = fs::recursive_directory_iterator(request.projectRoot, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const fs::path rel = fs::relative(it->path(), request.projectRoot, ec);
            if (rel.empty()) continue;
            const std::string first = rel.begin()->string();
            if (first == "Saved" || first == ".git" || first == "Cooked") {
                if (it->is_directory()) it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file()) continue;
            std::ifstream in(it->path(), std::ios::binary);
            if (!in) return makeError("cannot read {} for Game.lpak", it->path().string());
            const std::string raw((std::istreambuf_iterator<char>(in)), {});
            const auto ext = rel.extension();
            const bool isLua = (first == "Scripts") && (ext == ".lualum" || ext == ".luau" || ext == ".lua");
            if (isLua) {
                std::vector<std::uint8_t> bytecode;
                std::string compileErr;
                if (!LuaHost::compileBytecode(raw, rel.generic_string(), bytecode, compileErr, true)) {
                    return makeError("cannot compile {}: {}", rel.generic_string(), compileErr);
                }
                pak.addFile(rel.generic_string(), bytecode, true);
            } else {
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(raw.data());
                pak.addFile(rel.generic_string(), std::span<const std::uint8_t>(bytes, raw.size()), false);
            }
        }
        if (auto written = pak.write(assetsGameDir / "Game.lpak", request.encryptionPassphrase); !written) {
            return std::unexpected(written.error());
        }
    } else {
        auto copied = copyTree(request.projectRoot, assetsGameDir, [&](const fs::path& relative) {
            const std::string first = relative.begin()->string();
            if (first == "Saved" || first == ".git" || first == "Cooked") return true;
            if (first != "Scripts") return false;
            std::error_code e;
            if (fs::is_directory(request.projectRoot / relative, e)) return false;
            const auto ext = relative.extension();
            return ext != ".lualum" && ext != ".luau" && ext != ".lua" && ext != ".lgraph";
        });
        if (!copied) return std::unexpected(copied.error());
    }

    const std::string pkgId = request.androidPackageId.empty() ? sanitizeAndroidId(request.name) : request.androidPackageId;
    const std::string orientation = request.androidOrientation.empty() ? "sensorLandscape" : request.androidOrientation;
    const std::string verName = request.androidVersionName.empty() ? "1.0.0" : request.androidVersionName;
    const int verCode = std::max(request.androidVersionCode, 1);

    {
        std::ofstream out(request.output / "settings.gradle.kts", std::ios::binary);
        out << "rootProject.name = \"" << request.name << "\"\ninclude(\":app\")\n";
    }
    {
        std::ofstream out(request.output / "build.gradle.kts", std::ios::binary);
        out << "plugins {\n"
            << "    id(\"com.android.application\") version \"8.5.2\" apply false\n"
            << "}\n";
    }
    const fs::path appGradle = appDir / "build.gradle.kts";
    {
        std::ofstream out(appGradle, std::ios::binary);
        out << "plugins {\n"
            << "    id(\"com.android.application\")\n"
            << "}\n\n"
            << "android {\n"
            << "    namespace = \"" << pkgId << "\"\n"
            << "    compileSdk = 34\n"
            << "    defaultConfig {\n"
            << "        applicationId = \"" << pkgId << "\"\n"
            << "        minSdk = 26\n"
            << "        targetSdk = 34\n"
            << "        versionCode = " << verCode << "\n"
            << "        versionName = \"" << verName << "\"\n"
            << "        ndk { abiFilters += listOf(\"arm64-v8a\") }\n"
            << "    }\n"
            << "    packaging { jniLibs { useLegacyPackaging = true } }\n"
            << "}\n";
    }
    {
        std::ofstream out(appDir / "src" / "main" / "AndroidManifest.xml", std::ios::binary);
        out << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            << "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
            << "    package=\"" << pkgId << "\">\n"
            << "    <uses-feature android:name=\"android.hardware.vulkan.version\" android:version=\"0x401000\" android:required=\"true\" />\n"
            << "    <uses-permission android:name=\"android.permission.INTERNET\" />\n"
            << "    <application android:label=\"" << request.name << "\" android:hardwareAccelerated=\"true\" android:extractNativeLibs=\"true\">\n"
            << "        <activity android:name=\"org.qtproject.qt.android.bindings.QtActivity\"\n"
            << "            android:exported=\"true\"\n"
            << "            android:screenOrientation=\"" << orientation << "\"\n"
            << "            android:configChanges=\"orientation|screenSize|screenLayout|keyboardHidden\">\n"
            << "            <intent-filter>\n"
            << "                <action android:name=\"android.intent.action.MAIN\" />\n"
            << "                <category android:name=\"android.intent.category.LAUNCHER\" />\n"
            << "            </intent-filter>\n"
            << "            <meta-data android:name=\"android.app.lib_name\" android:value=\"Lumora\" />\n"
            << "            <meta-data android:name=\"android.app.arguments\" android:value=\"--project assets:/Game --play\" />\n"
            << "        </activity>\n"
            << "    </application>\n"
            << "</manifest>\n";
    }
    log::info("Export", "exported '{}' for android-arm64 ({}) to {}", request.name, pkgId, request.output.string());
    return appGradle;
}

} // namespace

std::string hostPlatform() {
#if defined(__ANDROID__)
    return "android-arm64";
#elif defined(_WIN32)
    std::string os = "windows";
#elif defined(__APPLE__)
    std::string os = "macos";
#else
    std::string os = "linux";
#endif
#if !defined(__ANDROID__)
#if defined(__aarch64__) || defined(_M_ARM64)
    return os + "-arm64";
#else
    return os + "-x64";
#endif
#endif
}

fs::path playerExecutable(std::string_view platform) {
    if (isWeb(platform)) return fs::path("bin") / "lumora-player.wasm";
    if (isAndroid(platform)) return fs::path("lib") / "libLumora_arm64-v8a.so";
    return fs::path("bin") / (isWindows(platform) ? "lumora-editor.exe" : "lumora-editor");
}

std::vector<ExportTarget> exportTargets(const fs::path& editorRoot) {
    const fs::path root = editorRoot.empty() ? ownInstallation() : editorRoot;
    std::vector<ExportTarget> targets{{hostPlatform(), root}};
    bool hasWeb = false;
    bool hasAndroid = isAndroid(hostPlatform());
    std::error_code ec;
    for (auto it = fs::directory_iterator(root / "platforms", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const std::string platform = it->path().filename().string();
        if (platform == hostPlatform() || !fs::is_regular_file(it->path() / playerExecutable(platform), ec)) continue;
        if (isWeb(platform)) hasWeb = true;
        if (isAndroid(platform)) hasAndroid = true;
        targets.push_back({platform, it->path()});
    }
    if (!hasWeb) {
        targets.push_back({"web-wasm", root / "platforms" / "web-wasm"});
    }
    if (!hasAndroid) {
        targets.push_back({"android-arm64", root / "platforms" / "android-arm64"});
    }
    std::sort(targets.begin() + 1, targets.end(), [](const ExportTarget& a, const ExportTarget& b) { return a.platform < b.platform; });
    return targets;
}

Result<fs::path> exportGame(const GameExport& request) {
    std::error_code ec;
    const std::string platform = request.platform.empty() ? hostPlatform() : request.platform;
    if (isWeb(platform)) {
        fs::path runtime = request.runtimeRoot;
        if (runtime.empty()) {
            for (const ExportTarget& t : exportTargets()) {
                if (isWeb(t.platform)) runtime = t.runtimeRoot;
            }
        }
        return exportWebGame(request, runtime);
    }
    if (isAndroid(platform)) {
        fs::path runtime = request.runtimeRoot;
        if (runtime.empty()) {
            for (const ExportTarget& t : exportTargets()) {
                if (isAndroid(t.platform)) runtime = t.runtimeRoot;
            }
        }
        return exportAndroidGame(request, runtime);
    }
    fs::path runtime = request.runtimeRoot;
    if (runtime.empty()) {
        for (const ExportTarget& t : exportTargets()) {
            if (t.platform == platform) runtime = t.runtimeRoot;
        }
        if (runtime.empty()) {
            return makeError("this editor cannot export for {}: add its build support to the editor in the Lumora Hub "
                             "(Editors)",
                             platform);
        }
    }
    const fs::path player = runtime / playerExecutable(platform);
    if (!fs::is_regular_file(player, ec)) return makeError("no {} runtime at {}", platform, runtime.string());
    if (fs::exists(request.output, ec) && !fs::is_empty(request.output, ec)) {
        return makeError("{} is not empty: choose an empty or new folder", request.output.string());
    }
    if (fs::weakly_canonical(request.output, ec).string().starts_with(fs::weakly_canonical(request.projectRoot, ec).string())) {
        return makeError("export into a folder outside the project");
    }

    // Runtime: everything the player needs.
    for (const char* dir : {"bin", "lib", "plugins"}) {
        if (!fs::is_directory(runtime / dir, ec)) continue;
        if (auto copied = copyTree(runtime / dir, request.output / dir, {}); !copied) return std::unexpected(copied.error());
    }
    for (const char* file : {"LICENSE", "THIRD_PARTY.md", "LICENSE-DejaVu.txt"}) {
        if (fs::is_regular_file(runtime / file, ec)) fs::copy_file(runtime / file, request.output / file, ec);
    }

    // The project, without editor state: Saved/ holds caches and thumbnails; LuaLum (.lualum/.luau/.lua) and
    // visual scripts (.lgraph) run on every platform. When `packAndEncrypt` is enabled, all scripts are compiled
    // to stripped Lua 5.4 bytecode and packed + encrypted (XChaCha20-Poly1305) into `Game/Game.lpak`.
    if (request.packAndEncrypt) {
        PakWriter pak;
        for (auto it = fs::recursive_directory_iterator(request.projectRoot, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const fs::path rel = fs::relative(it->path(), request.projectRoot, ec);
            if (rel.empty()) continue;
            const std::string first = rel.begin()->string();
            if (first == "Saved" || first == ".git" || first == "Cooked") {
                if (it->is_directory()) it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file()) continue;
            std::ifstream in(it->path(), std::ios::binary);
            if (!in) return makeError("cannot read {} for Game.lpak", it->path().string());
            const std::string raw((std::istreambuf_iterator<char>(in)), {});
            const auto ext = rel.extension();
            const bool isLua = (first == "Scripts") && (ext == ".lualum" || ext == ".luau" || ext == ".lua");
            if (isLua) {
                std::vector<std::uint8_t> bytecode;
                std::string compileErr;
                if (!LuaHost::compileBytecode(raw, rel.generic_string(), bytecode, compileErr, true)) {
                    return makeError("cannot compile {}: {}", rel.generic_string(), compileErr);
                }
                pak.addFile(rel.generic_string(), bytecode, true);
            } else {
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(raw.data());
                pak.addFile(rel.generic_string(), std::span<const std::uint8_t>(bytes, raw.size()), false);
            }
        }
        PakWriter::ProgressCallback pakProgress;
        if (request.progress) {
            pakProgress = [&](std::size_t done, std::size_t total, const std::string& path) {
                return request.progress(done, total, path.empty() ? std::string() : ("Game.lpak: " + path));
            };
        }
        if (auto written = pak.write(request.output / "Game" / "Game.lpak", request.encryptionPassphrase, pakProgress);
            !written) {
            return std::unexpected(written.error());
        }
        log::info("Export", "packed, LZ4-compressed & encrypted {} files into Game/Game.lpak (stripped LuaLum bytecode)",
                  pak.fileCount());
    }

    auto copied = copyTree(request.projectRoot, request.output / "Game", [&](const fs::path& relative) {
        const std::string first = relative.begin()->string();
        if (first == "Saved" || first == ".git" || first == "Cooked") return true;
        std::error_code e;
        if (fs::is_directory(request.projectRoot / relative, e)) return false;
        const auto ext = relative.extension();
        if (request.packAndEncrypt) {
            // Everything packed & encrypted inside Game/Game.lpak; keep only the .lumora descriptor on disk.
            if (ext == ".lualum" || ext == ".luau" || ext == ".lua" || ext == ".lgraph" || ext == ".lobj" ||
                ext == ".lscene" || ext == ".lmat" || ext == ".lmgraph" || ext == ".lprefab" || ext == ".lui") {
                return true;
            }
        }
        if (first != "Scripts") return false;
        return ext != ".lualum" && ext != ".luau" && ext != ".lua" && ext != ".lgraph";
    });
    if (!copied) return std::unexpected(copied.error());

    // Textures, compressed once here instead of on every player's first run.
    render::TextureCooking cooking{request.projectRoot, request.output / "Game", request.progress, request.warnings};
    if (auto cooked = render::cookTextures(cooking); !cooked) return std::unexpected(cooked.error());

    fs::path launcher;
    if (isWindows(platform)) {
        launcher = request.output / (request.name + ".bat");
        std::ofstream out(launcher, std::ios::binary);
        out << "@echo off\r\nstart \"\" \"%~dp0bin\\lumora-editor.exe\" --project \"%~dp0Game\" --play %*\r\n";
    } else {
        launcher = request.output / "run.sh";
        {
            std::ofstream out(launcher, std::ios::binary);
            // Copied from Windows the files lose their executable bit: `sh run.sh` restores it.
            out << "#!/bin/sh\n# Starts " << request.name << " (made with the Lumora engine).\n"
                << "HERE=\"$(dirname \"$(readlink -f \"$0\")\")\"\n"
                << "[ -x \"$HERE/bin/lumora-editor\" ] || chmod +x \"$HERE/bin/lumora-editor\" \"$0\" 2>/dev/null\n"
                << "exec \"$HERE/bin/lumora-editor\" --project \"$HERE/Game\" --play \"$@\"\n";
        }
        fs::permissions(launcher, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add, ec);
        ec.clear();
    }
    if (!fs::exists(launcher, ec)) return makeError("cannot write {}", launcher.string());
    log::info("Export", "exported '{}' for {} to {}", request.name, platform, request.output.string());
    return launcher;
}

} // namespace lumora::app
