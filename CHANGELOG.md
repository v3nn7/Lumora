# Changelog

Releases reach the Hub through the signed release feed, on the stable, beta and alpha channels.
The README's [What works today](README.md#what-works-today) lists everything in detail.

## 0.4.3 — Script Hot-Reload & Inspector Refresh

Patch release ensuring updated scripts refresh everywhere in the editor and Play mode:

- **Inspector & Script Refresh (`InspectorPanel`, `EditorWindow`)**:
  - Tracked `ScriptComponent.behaviour` in `InspectorPanel::LayoutSignature` and added
    `InspectorPanel::refreshScript` so `@export` / `@param` controls rebuild automatically when
    an attached script is saved or modified on disk.
- **Code Editor & Disk Watcher (`CodeEditorPanel`, `EditorWindow`)**:
  - Added `CodeEditorPanel::reloadFileIfClean` so open tabs without unsaved edits reload from disk
    when updated externally, and wired `.pluto` / `.lua` / `.lgraph` changes in `reloadChangedIn`
    to refresh the open tab, Inspector, and active Play mode simulation.

## 0.4.2 — Contact Shadow & Virtual Shadow Map Fixes

Patch release fixing shadow striping and near-camera Virtual Shadow Map rendering:

- **Contact Shadows (`shaders/contact_shadows.hlsl`)**:
  - Unprojected depth samples using the exact full-resolution texel center matching the depth buffer
    read instead of the half-resolution UV, eliminating depth-mismatch banding on flat/grazing surfaces.
  - Switched the screen-space raymarch depth lookup to interpolated `SampleLevel` with a calibrated
    self-shadowing bias (`max(0.015, 0.0025 * distance)`).
- **Virtual Shadow Maps (`SceneRendererShadows.cpp`, `shaders/shadows.hlsli`)**:
  - Recorded `VirtualShadowPages` sequentially to prevent missing near-camera VSM pages under
    parallel command list recording.
  - Tightened `minTexels` PCF clamp for distant VSM levels so small distant casters keep crisp shadows.

## 0.4.1 — Android Hub Startup & Phone Editor Layout Fixes

Patch release for Android and mobile editor ergonomics:

- **Android Hub & Mobile Editor**:
  - Skipped the 3D PBR hero render on Android Hub startup to keep launch fast and reliable.
  - Avoided dock crowding on phone viewports and skipped desktop Discord RPC initialization on Android.

## 0.4.0 — Pluto Scripting VM, Android Startup Fix & Phone-Adaptive Hub UI

Feature and platform release migrating gameplay scripting from LuaLum to the vendored **Pluto**
VM (Lua 5.4 fork with optional types, classes, `switch`, `enum`, compound assignment, and
built-in `Pluto` gameplay framework), plus mobile Hub and Android stability fixes:

- **Pluto Gameplay Scripting (`.pluto` / `.lua` + `.pobj`)**:
  - Replaced LuaLum with vendored **Pluto** (`third_party/pluto`), `PlutoHost` / `PlutoInstance`
    runtime, `PlutoPrelude.pluto` (`Behaviour`, `Pluto.Signal`, `Pluto.Tween`, `Pluto.Timer`,
    `Pluto.StateMachine`, `Pluto.Pool`, `Pluto.BehaviorTree`, `Pluto.Quest`), and `PlutoObject`
    (`.pobj`) data assets.
  - Updated the Code Editor, `PlutoAnalyzer` diagnostics, `ScriptApiCatalog` autocomplete,
    `GameExporter` (`Game.lpak`), `CollabServer`, and MCP tools (`analyze_pluto`,
    `run_pluto_console`) for Pluto syntax and keywords (`class`, `switch`, `case`, `enum`,
    `extends`, `new`, `continue`, `export`, etc.).
  - Fixed Linux linking for `lumora_pluto_soup` (`resolv`) and plain-table behaviour inheritance
    with Pluto's default table metatable.
  - Added runtime procedural meshes (`setMesh`, `setMeshOf`), procedural RGBA8 textures
    (`setTextureData`), GPU instancing (`setInstances`, `setInstancesOf`, `clearInstances`),
    cursor lock/visibility (`setCursorLocked`, `setCursorVisible`), hierarchy & world position
    (`setParent`, `parentOf`, `childrenOf`, `worldPosition`), `scaleOf`/`setScaleOf`,
    `setVisible`/`setEnabled` (with live collider & script toggling), runtime Light/Camera controls,
    angular velocity/torque, `overlapSphere`, and 3D one-shot audio (`playSoundAt`, `setSoundVolume`,
    `setSoundPitch`).
- **Primitives & VSM Shadows**:
  - Added `Capsule` as a built-in mesh primitive (`MeshPrimitive::Capsule`, `makeCapsule`, Editor Create
    menu, and `instance.new("Capsule")`).
  - Fixed Virtual Shadow Map (VSM) self-shadowing stripes and uninitialized black page tiles
    (`VirtualShadowPoolInit` clear + blocker-search receiver-plane slope bias).
- **Android & Mobile Hub**:
  - Fixed Android ARM64 startup crash and adapted the Lumora Hub UI for phone viewports without
    clipping.

## 0.3.0 — Android ARM64 APK, Strict 2D/3D Workspace Isolation, Overhauled Colliders, LZ4 Game.lpak, AgX Tonemapping & Editor Productivity Suite

Major feature release introducing unified Android ARM64 builds, strict 2D vs 3D editor workspace
isolation, overhauled 2D/3D collider detection and live physics sync, LZ4-compressed encrypted
`Game.lpak` archives, AgX/Neutral tonemapping, improved SSR & shadows, and major editor workflow
upgrades:

- **Physics Layers & Collision Matrix**:
  - Added 32 Unity-style Physics Layers (`Default`, `Player`, `Enemy`, `Projectile`, `Ground`,
    `Wall`, `Trigger`, `UI`, plus custom slots 8–31), symmetric Jolt `ObjectPairFilter` collision
    matrix, masked `raycast`/`raycast2D`, Inspector `Layer` dropdown, **Physics Layers & Collision
    Matrix…** dialog, scene serialization, and LuaLum API (`layer`, `setLayer`, `layerMask`,
    `layersCollide`, `setLayersCollide`).
- **`LuaLumObject` (`.lobj`), `@export` Inspector Fields & Optional `self`**:
  - Added `LuaLumObject` (`.lobj`, ScriptableObject-style data assets) editable in the Inspector
    and loadable via `loadObject("Content/Items/Data.lobj")`, plus full `--@export` Inspector UI
    for `number` (`min..max`), `bool`, `string`, `vec3`, `color`, `entity`, `prefab`, and `object`.
  - Made `self:` / `Behaviour:extend()` optional in LuaLum scripts — flat `start()` / `update(dt)` /
    `onCollision(other)` functions and direct calls like `moveBy(...)`, `keyDown(...)`, and
    `setUiText(...)` work alongside classic `Behaviour:extend()` classes.
- **Interactive 2D/3D Collider Gizmos, Nested Prefab Live Overrides & WebGL/WASM Export**:
  - Added draggable viewport handles (`ColliderGizmo`) for 3D Box/Sphere/Capsule and 2D Box/Circle
    colliders with Undo/Redo and `Ctrl` snapping.
  - Added live Prefab override detection, Inspector override highlighting, **Apply to Prefab**
    (propagates edits to all scene instances while keeping placement), **Revert**, and **Unpack**.
  - Upgraded `web-wasm` export with `Game.lpak` v2 (LZ4 + stripped LuaLum bytecode),
    `lumora-web.json` manifest, `serve.py` (COOP/COEP), and `run-web.bat`.
  - Upgraded the LuaLum Code Editor with `Ctrl+Scroll` / `Ctrl+`/`-`/`0` font zoom, auto-closing
    brackets & quotes, auto-`end` on `Enter`, `Ctrl+/`, `Ctrl+D`, `Alt+Up/Down`, `Tab`/`Shift+Tab`
    block indent, matching bracket & identifier occurrence highlights, and `Tab` snippets.
- **Live UI in Play Mode, Unity-Style Entity Tags & Enhanced LuaLum Autocomplete**:
  - Fixed Play Mode HUD sizing on frame 1, added live `UiScreenComponent` syncing and automatic
    preview of the active UI Editor document during Play Mode, plus an **Add to Scene** button in
    the UI Editor and `UI Screen` creation in 3D mode.
  - Added Unity-style **Entity Tags** (`TagComponent`, scene tag registry with built-in & custom
    tags, Inspector tag dropdown with `+ Add Tag…`, scene serialization, and LuaLum API
    `self:tag`, `self:setTag`, `self:compareTag`, `self:findWithTag`, `self:findAllWithTag`).
  - Upgraded LuaLum Code Editor IntelliSense with live parameter signature calltips, faster 2-char
    auto-trigger, `LuaLum.*` framework completions, and string-literal autocomplete for Scene Tags,
    UI Editor widget names, and Audio Mixer buses.
- **2D & 3D Collider Detection Overhaul + Explicit 3D Box/Sphere/Capsule Colliders**:
  - Fixed Kinematic-vs-Static solid contact detection (`mCollideKinematicVsNonDynamic`), auto-promoted
    script-moved Static colliders (`self:setPosition`) to Kinematic so they reliably detect static
    walls, triggers, and tilemaps, and synced script/Inspector teleports on Dynamic bodies into Jolt.
  - Projected all 2D colliders (`BoxCollider2D`, `CircleCollider2D`, `Tilemap`) onto the shared
    `z = 0` physics plane so sprites on different visual Z sorting layers always collide cleanly
    while preserving visual Z depth.
  - Added live body config fingerprinting (`bodyConfigKey`) so Inspector/script edits to collider
    dimensions, offsets, triggers, rigid bodies, scale, or tilemap tiles automatically rebuild Jolt
    bodies (preserving Dynamic velocity), plus compound Box+Circle 2D colliders, scaled tilemap
    colliders, and `BoxCollider2D`/`CircleCollider2D` auto-fit to `SpriteRendererComponent`.
  - Exposed explicit **Box Collider (3D)**, **Sphere Collider (3D)**, and **Capsule Collider (3D)**
    entries in Inspector **Add Component → Physics** and **Create → Physics**, plus cyan trigger
    wireframes and Tilemap collider cell outlines in the viewport.
- **Strict 2D / 3D Workspace Isolation**:
  - Added `EditorContext::isMode2D()` / `setMode2D()` and strictly separated 2D vs 3D Create menus
    (menu bar, Hierarchy, and `Ctrl+K` Command Palette), Inspector **Add Component** entries,
    3D-only toolbar/menu actions (`Import 3D Model`, `Drop to Floor`, `3D Lighting`), and automatic
    `Tilemap Palette` dock visibility.
- **Editor Productivity Suite & LZ4 `Game.lpak` v2**:
  - Added zero-dependency LZ4 block compression to encrypted `Game.lpak` v2 containers (backward
    compatible with v1) plus a live **Export Progress Bar**.
  - Added **Live LuaLum Console REPL**, **Command Palette (`Ctrl+K`)**, **Drop to Floor (`End`)**,
    and **1-Click Environment & Weather Presets** (Clear Day, Golden Sunset, Night Sky, Foggy
    Morning, Overcast Storm).
- **Rendering, Stability & Performance**:
  - Added **AgX** and **Neutral** tonemapping, Jimenez GTAO multi-bounce realism, 3D/2D performance
    optimizations, smooth SSR depth arbitration with analytic primitive reflections & shadows, and
    fixes for window resize VRAM/MMU-fault crashes and Hub startup freeze.
- **Android ARM64 Hub + Editor + Player `.apk` & Modernized Website**:
  - Added unified Android ARM64 (`arm64-v8a`) APK build (`CMakePresets.json` `android-arm64-release`,
    `scripts/build-android.ps1`), multi-touch LuaLum input API, mobile-adapted UI, Gradle game
    export, and automated Android `.apk` signing & publishing in CI and Release workflows.
  - Redesigned the Lumora landing page (`site/`) with automatic OS detection (Windows / Linux /
    Android) and a dedicated Android `.apk` download section.

## 0.2.6 — Encrypted Game.lpak VFS, Stripped LuaLum Bytecode & LuaLum Physics Joint API

Security, distribution, and physics scripting release adding encrypted asset/script packaging for
exported games and runtime Jolt Physics joint control from LuaLum:

- **Encrypted `Game.lpak` Container + Full VFS**:
  - Added `PakWriter` / `PakReader` (`engine/core/PakArchive.hpp/.cpp`) using **XChaCha20-Poly1305**
    authenticated encryption (via Monocypher) with a fresh 128-bit random salt per export, per-file
    192-bit nonces, path-bound AAD, encrypted table of contents, and Poly1305 tamper detection.
  - Wired transparent VFS fallback into `fs::readTextFile` / `fs::readBinaryFile`, `LuaHost::loadClass`,
    `require()`, and `Launch.cpp` (`--play`), so exported games mount `Game/Game.lpak` automatically
    with zero plain-text scripts, scenes, graphs, or materials exposed on disk.
- **Stripped LuaLum Bytecode Compilation**:
  - Added `LuaHost::compileBytecode(..., strip=true)` (`lua_dump` with debug stripping) to compile
    `.lualum`/`.lua` scripts into binary Lua 5.4 bytecode without source code, comments, local
    variable names, or line tables during `GameExporter` release exports.
- **LuaLum Physics Joint API**:
  - Added `self:attachJoint(target, type, maxDistance, spring)`, `self:setJointMotor(speed, force)`,
    and `self:breakJoint()` for runtime Jolt Physics doors, hinges, ropes/grappling hooks, and
    breakable chains, plus IDE autocomplete in `LuauAnalyzer`.

## 0.2.5 — LuaLum VM (Lua 5.4.8), Projected PBR Decals, PCSS Shadows & Fixed SSR, 2D Lighting, Multi-Core Transforms & Crash Handler

Major stable release replacing Luau with Lumora's vendored single-TU Lua 5.4.8 **LuaLum** runtime,
upgrading shadows/reflections/decals, adding 2D lighting & authoring tools, world & gameplay systems,
multi-core transform updates, and cross-platform crash reporting:

- **LuaLum VM (Vendored Lua 5.4.8 Fork) & IDE Workflow**:
  - Replaced external Luau FetchContent with a single-translation-unit amalgamated Lua 5.4.8 fork in
    `third_party/lualum/` (~0.4 s build, whole-VM inlining, stripped unsafe stdlib modules).
  - Enabled **Generational GC** + **hybrid C++-managed GC** (`stepGarbageCollector` per frame, full
    collection on restart), memory-capped allocator, safe sandbox, persistent watchdog hook, and
    line-level debugger support.
  - Added the built-in `LuaLum` gameplay framework (`Signal`, `EventBus`, `Tween`, `Timer`, `Task`
    coroutines + `wait()`, `Spring`, `Store`, `StateMachine`, `Pool`, `BehaviorTree`, `Quest`,
    `Math`) and full `.lualum` editor/UI/exporter/collab integration.
  - **`@param` Inspector Auto-Fields**: `--@param <name> [number|bool] [=] [default] [min..max]`
    and `self:param(...)` automatically generate Undo-aware spinboxes, sliders, and checkboxes in
    the `Script` component Inspector.
  - **State-Preserving Live Hot-Reload**: saving `.lualum` scripts in Play Mode rebinds the live
    `self` metatable in O(1), keeping all `self.*` state intact and invoking `self:onReload()`.
  - **LuaLum VM Profiler Telemetry**: per-frame `update(dt)` time, GC step time, live `lua_gc`
    heap size (KiB), and active script count in `ProfilerPanel`.
- **Renderer — Projected PBR Decals, PCSS VSM Shadows & SSR Reflections**:
  - **Projected PBR Decals (`DecalComponent`)**: full Frostbite Burley + GGX + IBL lighting with
    `BlendMode::Alpha`, optional normal maps (`normalTexture` / `normalStrength`), `roughness`,
    `metallic`, smooth 3D box `edgeFade`, receiver normal-angle `angleFade`, and `sortOrder`
    layering (rendered before SSR & Water so decals appear in reflections).
  - **Fixed Disappearing SSR Reflections**: relaxed curved-surface `frontFacing` and `cameraFade`
    cutoffs, widened depth slab `thickness`, and removed double confidence attenuation in `CSResolve`.
  - **PCSS VSM Shadows & 2.56× Denser Near-Field Resolution**: tightened VSM Level 0 `kFirstHalf`
    from `4.0 m` to `2.5 m` (~2.4 mm texels, zero extra VRAM), replaced 1.5 cm quantized shadow
    jitter with smooth interleaved gradient noise, added 8-tap PCSS blocker search (`0.85` texel
    contact → `5.5` texel soft penumbra), and tightened VSM/CSM/local/contact shadow biases.
- **2D Lighting, Soft Shadows & Authoring Tooling**:
  - Added 2D lights with soft shadows and sprite normal maps in `sprite2d.hlsl` &
    `SceneRendererLights.cpp`, Sprite Sheet Slicer, Rule Tile auto-tiling in `TilemapPalettePanel`,
    `Camera2DFollowComponent` with shake, `Parallax2D`, and 2D LuaLum APIs (`shakeCamera2D`,
    `setCamera2DTarget`, `setLight2D`).
- **World, Post-Processing & Gameplay Systems**:
  - Added `PostProcessVolumeComponent` with distance/priority blending, live lens optics
    (`chromaticAberration`, `lensFlare`, `filmGrain`), dynamic rain wetness/puddles, Day/Night
    progression, `FractureComponent` + `fractureEntity()`, Verlet `ClothComponent`,
    `ReverbZoneComponent`, `NavObstacleComponent`, and `GameplaySystems` (`AnimationStateMachine`
    + 2D BlendSpace, `BehaviorTree`, `SaveSystem`, `InputActionMap`, `DialogueGraph`, `QuestTracker`).
- **Core Engine Performance, Stability & Editor Smoothness**:
  - **Multi-Core World Transforms & Fast-Path `localMatrix()`**: parallelized
    `Scene::updateWorldTransforms()` across CPU worker threads (`JobSystem::global().parallelFor`)
    and added zero-trig / zero-matmul fast paths in `TransformComponent::localMatrix()`.
  - **Cross-Platform Crash Handler**: catches Windows SEH exceptions, Linux POSIX fatal signals,
    and `std::terminate`, writing timestamped stack-trace reports to `<userLogDir>/crashes/`.
  - Eliminated editor UI freezes ("Not Responding") and optimized Vulkan viewport pacing.

## 0.2.1 — Multi-Core Async SDF GI, O(N) Pairwise MIS ReSTIR, 12 AAA Shaders & Editor Fixes

Performance, visual fidelity, and usability release delivering massive CPU & GPU speedups without
sacrificing realism, 12 new AAA shaders, realistic procedural mud/dirt micro-relief, 2D camera
fixes, and direct `.lui` scene placement:

- **Multi-Core Async SDF GI (~200 ms → < 2 ms CPU)**: parallelized SDF voxelization, surfel shadow
  injection, and multi-bounce propagation across all CPU worker threads (`JobSystem::global()`),
  and moved dynamic SDF GI rebuilds off the render thread onto an async background worker with 2 cm
  quantized hashing and 20-frame throttling.
- **GPU Pipeline Optimizations & Higher Shadow/GI Samples**:
  - Rewrote `CSSpatialResolve` in `restir_di.hlsl` to zero-array O(N) Streaming Pairwise MIS
    (eliminating 680 B/thread register spill and O(N²) inner loop), added early range/backface
    rejection, and skipped ReSTIR when no local lights are present.
  - Half-resolution `SdfGi`, `ContactShadows`, and `VsmMarkPages` (zero-contention atomic pre-check)
    with bilinear upsampling and single-pass `computeSdfNormal` in `rtgi_sdf.hlsl`.
  - Added **Auto (Dynamic 60 FPS · Default)** dynamic resolution scaling (DRS) with automatic
    **AMD FidelityFX CAS** sharpening after TAA upscaling.
  - Increased sample counts with lossless adaptive 4-tap early-outs: VSM sun shadows (`16 → 32`
    taps), local point/spot shadows (`12 → 24` taps), 7×7 CSM 4-corner early-out, contact shadows
    (`16 → 24` steps), SDF GI (`8 → 12` rays/pixel), and ReSTIR (`48` candidates / `8` neighbors).
- **12 AAA Realism Shaders**: Volumetric Clouds (`clouds.hlsl`), Physical Sky & Aerial Perspective
  LUT (`sky_lut.hlsl`, `sky_aerial.hlsl`), Dynamic Rain / Wetness & Puddles (`lighting.hlsli`),
  Separable Screen-Space Subsurface Scattering (`sss.hlsl`), Parallax Occlusion Mapping (`lighting.hlsli`),
  Anisotropic GGX Specular (`lighting.hlsli`), Foliage Wind & Backlit Translucency (`foliage.hlsl`),
  Physical Bokeh Depth of Field (`dof.hlsl`), Anamorphic Lens Flare + Chromatic Aberration + Film
  Grain (`postfx.hlsl`), AMD FidelityFX CAS (`sharpen.hlsl`), Screen-Space Global Illumination
  (`ssgi.hlsl`), and animated Voronoi GPU Water Caustics (`water.hlsl`).
- **Realistic Procedural Mud & Micro-Relief**: replaced blocky procedural dirt with smooth multi-scale
  clay mud splatters, wetness gradients, and micro-relief normals in `mesh.hlsl`.
- **2D Camera, UI Placement & Editor Fixes**: fixed 2D orthographic camera jitter (disabled
  perspective TAA jitter/SSR on ortho cameras), added `UiScreenComponent` + `.lui` drag-and-drop
  onto the viewport, updated `docs/GUIDE.md` to Luau/Visual Scripting, and fixed the Windows Qt6
  duplicate/ghost dock tab bar repaint bug in `EditorWindow`.

## 0.2.0 — Luau IDE, Web/Standalone Foundations, Enhanced Docking & Graph/UI Editor UX

Major feature release bringing full static Luau IDE analysis, Phase 4 Web & standalone player
foundations, Phase 5 editor & rendering quality upgrades, and major usability improvements across
docking, Visual Script, Material Graph, and the UI Editor:

- **Luau IDE (`Luau.Analysis`)**: embedded Luau type checker, linter, type-aware autocomplete, and
  hover type tooltips with 1:1 API definitions matching `runtime/LuaPrelude.lua` (`Vec3` arithmetic
  metamethods, `vec3` overloads, full `Behaviour` API, `require()` resolution across `Scripts/`).
  Includes live wavy squiggles, gutter markers, `--!strict` toggle, `F8` next-issue navigation, and
  strict-typed `.luau` Platformer templates.
- **Enhanced Docking & Workspace Layouts**: custom draggable `DockTitleBar` with grip handle, 1:1
  cross-monitor floating, live `DockDropOverlay` snap/tab/main-area previews (hold `Shift` to float
  freely), double-click float/dock, right-click placement menu, `GroupedDragging`, top-aligned dock
  tabs, and `View > Workspace Layout` presets (*Default*, *Luau Scripting*, *Level Design*).
- **Visual Script & Material Graph UX**: right-click context menus now feature **Remove Link** and
  **Delete (Del)** actions directly above an inline searchable node picker, wider `14px` clickable
  wires with selection highlight, and panel-wide `Del`/`Backspace` deletion in both `.lgraph` and
  `.lmgraph`.
- **UI Editor Immediate Editing**: opens directly with an editable blank screen (`Untitled UI`) so
  widgets, drag-and-drop, templates, and properties work immediately before saving; `Save` prompts
  for a `.lui` filename on first save, and keyboard shortcuts no longer hijack text input fields.
- **Phase 4 (Web & Standalone Player)**: Qt-free standalone player (`player/standalone`), WebGPU
  context & WGSL shaders (`pbr.wgsl`, `sky.wgsl`, `tonemap.wgsl`), Emscripten toolchain support,
  and Web export in `GameExporter`.
- **Phase 5 (Quality) & Reflection Fixes**: `AssetSearch`, `MultiScene`, nested `Prefab`
  overrides, CPU `Profiler`, visual regression `ImageDiff`, realistic dirty/imperfection
  reflections in `mesh.hlsl` and `ssr.hlsl`, plus SSR self-intersection / close-up foreground wall
  occlusion fixes (`prevInFront` front-to-back crossing check, bounded thickness, strict
  front-face validation, dead-on camera ray early-out, and camera-facing fade) and safe
  reflection-probe box projection.
- **Built-in AI MCP Server**: Streamable HTTP JSON-RPC 2.0 server (`127.0.0.1:47890`) in the
  Editor with `capture_viewport` (base64 PNG), scene/entity/component CRUD (undoable),
  environment controls, path-jailed project file access, Luau type analysis, and console logs.
- **Live Collab 2.0 & Stability**: Real-time Luau script sync on join and live editing with remote
  typing carets, selections, mouse cursors, hierarchy presence dots, `"Also selected by ..."`
  Inspector banner, live sync for saved `.lmat`, `.lmgraph`, `.lgraph`, and `.lui` files,
  idle-optimized scene diffing and Inspector polling, and deterministic Jolt physics
  (`CROSS_PLATFORM_DETERMINISTIC=ON`).
- **Built-in AI MCP Server (`127.0.0.1:47890`)**: Streamable HTTP JSON-RPC 2.0 MCP server
  embedded in the Lumora Editor (`AI > Enable MCP Server`, `Configure MCP Port…`, `Copy MCP Client
  Config JSON`) exposing undoable scene/entity/component/environment tools, path-jailed project file
  access, `LuauAnalyzer` diagnostics, play mode controls, and console logs to external AI agents.
- **Live Collab 2.0 (Real-Time Collaborative Coding, Luau Sync & Multi-User Inspector)**:
  - **Live Code Editor Collaboration**: real-time buffer sync (`codeEdit`) with minimal-span diff
    patching (preserving local cursor & scroll), live remote typing carets with floating name/typing
    pills (`Alice ✎`), translucent remote text selection highlights, live remote mouse cursor arrows
    with name tags inside `CodeEdit`, collaborator tab badges, and automatic sync of `Scripts/*.luau`
    / `.lua` / `.lgraph` files on join, creation, and save (`isSafeAssetPath` + `Script.behaviour`).
  - **Scene Hierarchy & Session Panel**: colored collaborator presence dots on entities selected by
    teammates in `SceneHierarchyPanel`, live script/line status in `Session`, and double-click
    **Jump / Follow** to jump directly to a teammate's script line or 3D camera.
  - **Stable Multi-User Inspector & Dock Resizing**: `EditorContext::applyPatch` emits
    `structureChanged` only on structural edits and `InspectorPanel` diffs its layout signature so
    remote collaborators' edits never destroy widgets, drop focus, cancel drags/color pickers, or
    reset scroll/collapse state (plus a live `"Also selected by ..."` banner). Fixed dock splitter
    resize smearing over the native Vulkan/D3D12 viewport and unlocked right-dock resizing via
    compact `Vec3` spinboxes and `QSizePolicy::Ignored` inspector layouts.

## 0.1.1 — 0.1.0 Release 2

Second stable release in the 0.1 series, delivering major scripting, rendering, animation, terrain,
and editor upgrades:

- **Luau 0.748 + Native CodeGen JIT**: replaced Lua 5.4 with Luau (`Luau.Compiler`, `Luau.VM`,
  `Luau.CodeGen`) for significantly faster script execution on x86-64 and ARM64. Supports both
  `.luau` (default for new scripts) and `.lua` files, optional type annotations, `continue`,
  compound assignments (`+=`), string interpolation, native `vector`/`buffer` libraries, and
  instant syntax checking. Legacy C++ gameplay scripting and the Build Scripts workflow were
  removed in favour of Luau + Visual Scripting.
- **Script Debuggers**: live line breakpoints (`F9` / gutter click), Continue / Step Over / Step
  Into / Step Out, Locals & `self` inspector, and clickable call stack for Luau scripts, plus node
  breakpoints and step debugging for Visual Scripts.
- **UI Editor Overhaul & Live Hot-Reload**: visual hierarchy tree, zoomable WYSIWYG canvas with
  grid snapping, alignment & distribution toolbar, undo/redo, and automatic `.lui` hot-reload
  during Play mode.
- **Landscape & Foliage Brush Editor**: interactive 3D viewport sculpting (`Raise`, `Lower`,
  `Smooth`, `Flatten`, `Noise`, `Plateau`), 4-layer RGBA terrain splatmap painting (`Grass`/`Rock`/
  `Sand`/`Snow`) with Auto-Paint by slope/altitude, and Foliage Brush painting (`.lfoliage`) with
  full undo/redo.
- **GPU Compute Particles**: compute-driven particle simulation with reversed-Z depth-buffer
  collisions, GPU bitonic sorting for alpha emitters, and `drawIndirect` rendering with no CPU
  readback.
- **Animation Upgrades**: 1D and 2D blend trees with phase sync, override/additive animation layers
  with recursive bone masks, and automatic root motion extraction.
- **Audio Streaming**: automatic disk streaming (`MA_SOUND_FLAG_STREAM`) for music bus and long
  audio clips.

## 0.1.0 — first stable release

The first version of Lumora recommended for everyone: the Hub installs it from the stable channel.
It contains everything the 0.1.0 betas brought, tested on Linux and Windows.

- **Editor**: Vulkan viewport, gizmos, undo/redo for every edit, hierarchy, inspector, content
  browser, code editor, console, GPU profiler, play mode, UI editor, visual script and material
  graph editors.
- **Rendering**: physically based forward renderer with up to 4096 lights; virtual shadow maps,
  cached spot and point light shadows; image-based lighting (HDR, OpenEXR), light probe volumes and
  reflection probes; TAA with upscaling, screen-space reflections, GTAO, contact shadows; volumetric
  fog, ray-marched clouds, bloom, eye adaptation, motion blur; block-compressed, streamed textures;
  levels of detail that cross-fade; GPU Hi-Z occlusion culling, SDF global illumination and ReSTIR
  direct lighting; an experimental Direct3D 12 back end on Windows.
- **Making games**: visual scripts, Lua and C++ behaviours, all hot-reloaded during play; Jolt
  physics with a character controller; skinned animation with state-machine controllers; terrain,
  water, foliage, decals, particles, prefabs; 3D audio with mixer buses; game UI documents and HUD.
- **Together**: live collaborative editing over LAN or a playit.gg tunnel (TLS, pinned host
  certificates), now also hosted from Windows; multiplayer for games over encrypted UDP.
- **Import and export**: glTF, FBX and OBJ with skins, morph targets and animations; PNG, JPEG,
  WebP, KTX2 and OpenEXR images; *Export Game* writes a standalone game folder.
- **Hub**: projects from templates, editor versions installed side by side, signed delta updates.
- **New in this release**: Discord Rich Presence (Hub > Settings > Editor > Discord activity), and
  hosting a collaborative session from Windows works (the host certificate uses an RSA key there).
