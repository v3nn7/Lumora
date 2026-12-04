# Changelog

Releases reach the Hub through the signed release feed, on the stable, beta and alpha channels.
The README's [What works today](README.md#what-works-today) lists everything in detail.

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
