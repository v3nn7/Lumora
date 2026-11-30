# Changelog

Releases reach the Hub through the signed release feed, on the stable, beta and alpha channels.
The README's [What works today](README.md#what-works-today) lists everything in detail.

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
