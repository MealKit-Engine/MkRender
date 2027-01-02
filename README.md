# MkRender

The renderer of the [MealKit Engine](https://github.com/MealKit-Engine/MealKit) as engine-free libraries, part of the MealKit tool family. Free, MIT.

> **Beta (v0.x).** APIs may change between versions.

| Library | What it is |
|---|---|
| `mkrhi` | Thin graphics layer over DX12 (reference), Vulkan 1.1 (descriptor indexing) or WebGPU: device and swap chain from a native window handle, frame command lists, static buffers, textures, offscreen and depth targets, pipelines with one bindless binding layout, a per-frame upload ring, GPU timestamps, back buffer capture, an on-disk pipeline cache |
| `mkrender` | Forward renderer on `mkrhi` with plain inputs: meshes, materials, 48-byte instances, point and rectangle area lights, camera, sprites, particles, UI quads; PBR/toon/unlit lighting, sun shadows (CSM), sky HDRI and reflection probes (blended per pixel if asked), bloom/AgX (or neutral: toon colors as painted)/LUT post, dynamic resolution (bilinear, edge or temporal upscaling), frustum culling in `DrawList` (and software occlusion culling behind boxes named as occluders). Shaders (`shaders/`) are compiled to byte arrays at build time |
| `mkterrain` | Heightmap terrain and scatter layers as data (`include/mkrender/Terrain.h`): 16-bit PNG heightmaps, surface height and ray hits, chunk meshes, raise/lower/flatten/smooth brushes, scatter text, painting and erasing; the editing half of MealKit's `asset/Terrain.h` and `asset/Scatter.h` with the same layout and files |
| `mkbake` | CPU baking without GPU or files (`include/mkrender/Bake.h`): sky HDRI (sky cube, reflection cube with GGX mips, SH ambient), reflection probes from six rendered faces (`.mkprobe`), `.cube` LUTs, texture mips and BC7/BC5 (bc7enc/rgbcx) or ASTC 4x4 for phones (`setTextureBlocks`), and the cache file bytes and names. The MealKit engine and the scene editor both bake with it, so their caches are the same files |

**MkRender** (`build/windows/bin/MkRender.exe`) is a scene editor built on them, like MkUI for `.ui` screens and MkAudio for sound events: it opens a MealKit project's `.scene` files with a hierarchy, a viewport and an inspector, and saves them for the engine (below).

The libraries include no engine header. The host sets a log callback and passes plain values:

```cpp
mkrhi::setLog([](mkrhi::LogLevel level, const char* text, void*) { /* your log */ });
mkrhi::Device device;
mkrhi::DeviceDesc desc;
desc.window = hwnd;            // native handle
desc.width = 1280;
desc.height = 720;
desc.pipelineCache = cacheDir; // optional
if (!device.init(desc)) { /* device.initError() */ }
// every frame
if (device.beginFrame()) {
    mkrhi::CommandList& cmd = device.cmd();
    cmd.beginOverlay();
    // setPipeline, pushConstants, draw ...
    device.endFrame(/*vsync*/ true);
}
```

The binding layout is the same for every pipeline: 64 bytes of push constants, `ByteAddressBuffer g_buffers[]`, `Texture2D g_textures[]`, `TextureCube g_cubes[]` and two static samplers (`include/mkrhi/Rhi.h` has the registers). `queryGpu` and `gpuMinimumError` check a GPU against MealKit's minimum spec (Shader Model 6.6 bindless, Intel 11th gen integrated graphics) without a window.

## Drawing a frame

```cpp
mkrender::Renderer renderer;
mkrender::RendererDesc desc;
desc.window = hwnd;
desc.width = 1280;
desc.height = 720;
desc.parallelFor = myParallelFor; // optional: culling on your worker threads
renderer.init(desc);
mkrender::MeshId box = renderer.createMesh(meshData); // Vertex (36 bytes), u32 indices
mkrender::DrawList list;
// every frame
mkrender::FrameParams frame;
frame.viewProj = view * projection; // row vectors, reversed-Z
frame.cameraPos = eye;
if (renderer.beginFrame(frame)) {
    list.clear();
    list.add(box, {position, mkrender::rgba(255, 128, 0), rotation, scale});
    list.submit(renderer);  // shadows, culling, front-to-back, sprites, particles
    renderer.beginOverlay();
    renderer.drawUi(quads, count); // optional 2D pass (kinds: include/mkrender/Renderer.h, kUiShape ...)
    renderer.endFrame();
}
```

### Your own types

A host that already has a `Vec3`/`Quat`/`Mat4`, a vertex and material struct or an image struct with the same members and layout can use them directly, like Dear ImGui's `imconfig.h`: set `MKRENDER_USER_CONFIG` to a header that defines `MKRENDER_HOST_MATH`, `MKRENDER_HOST_MESH` and/or `MKRENDER_HOST_IMAGE` and brings its types into `namespace mkrender` with using-declarations (`include/mkrender/Config.h` lists what each one needs). The static_asserts in the headers check the layouts. MealKit does this for its math and mesh types.

### Hooks

| `RendererDesc` | Meaning |
|---|---|
| `parallelFor` | runs culling ranges on the host's workers (serial without it) |
| `shaderReload` | called once per pipeline with its `shaders/` source and entry points; the host recompiles changed files and calls the given function outside a frame to swap the pipeline |
| `beforeDeviceCreate` | loads GPU capture tools before the device exists |
| `debugViews` | builds the wireframe/overdraw pipelines for `DebugView` |

`requestCapture(fn, user)` hands the back buffer to `fn` at the next `endFrame` (the host writes the file); `captureTarget` reads an offscreen target.

### 2D

`drawUi` draws `UiQuad`s (112 bytes) over the frame, in order and in one draw call: rounded boxes, pictures and glyphs of the two UI atlases, shadows, gradients, masks, blends. Three things cost more, and only in the frames that have them:

- **Pages**: each atlas has up to `uiAtlasPages()` pages (4; 1 in the browser). `updateUiAtlas` takes page p at `p * kUiAtlasSize` added to x, and a quad names its page in the whole part of its u. A page takes memory from its first upload on.
- **Backdrop** (`kUiBackdrop`): what is drawn so far, blurred by `softness` pixels, inside the quad. It copies that part of the frame.
- **Layers** (`kUiLayer` ... `kUiLayerEnd`, up to 3 in each other): the quads between are drawn into a target of the frame's size, blurred by `softness` and drawn as one with the end's clip, mask, blend and opacity.

### Particles

**Toon materials** (`kMaterialToon`): MToon's shading for one material under the Pbr and Toon lighting models, so a toon character can stand in a physically shaded scene: `shadeColor`, `shadingShift`, `shadingToony`, `giEqualization`, `receiveShadow` and pictures for shade, shift and ramp. It can add MToon's matcap (`matcapTexture`) and rim light (`parametricRim...`, `rimMultiplyTexture`, `rimLightingMix`), a **hair highlight** ring around the head's up axis (`hairHighlight...`), and take the sun's shade of a face from a painted **face shadow map** (`faceShadowTexture`: how far the sun may turn from the front before a spot goes dark, 0 to 1 = front to behind; for a sun on the right of the picture, mirrored for the left). Ring and face turn with the joints; the model looks along +z at rest. **Outlines** (`kMaterialOutline`) also have a width as a share of the picture's height (`outlineWidthMode`), a width picture, a lighting mix and smoothed normals (`outlineSmoothNormals`: made by `createMesh`, in two spare fields of the vertex). An outline thinner than 1.5 pixels (a character far away) is drawn that wide and fades into the surface's color instead of breaking into dots. All off by default; a glTF file turns them on with the extras `mealkit_toon` (edge hardness), `mealkit_shadeColor`, `mealkit_shadingShift`, `mealkit_receiveShadow`, `mealkit_giEqualization`, `mealkit_parametricRimColor`, `mealkit_parametricRimFresnelPower`, `mealkit_parametricRimLift`, `mealkit_rimLightingMix`, `mealkit_hairHighlightColor`, `mealkit_hairHighlightPosition`, `mealkit_hairHighlightWidth`, `mealkit_hairHighlightSoftness`, `mealkit_outlineWidthMode`, `mealkit_outlineSmoothNormals` and `mealkit_outlineLightingMix`.

**See-through materials** (`kMaterialBlend`, glTF alpha mode BLEND, on static and skinned meshes): lit like the solid ones. Where the alpha is about 1 the surface is drawn with the solid meshes and writes depth, so hair exported as BLEND sorts, keeps its outline and gets ambient occlusion; the rest is blended after everything solid, objects far to near by their centers. Inside one mesh (a character is one) the materials cover each other in the order of their indices, so in a model file list the layer that goes on top last: blush, brows, lashes, hair, veil. Double-sided ones draw their far side first. Parts with alpha from 0.5 cast a shadow, none has half a shadow, and effects that read the depth (ambient occlusion, edge lines, depth of field) see what is behind. Surface shaders don't apply to them. A static mesh's see-through material with an emissive color has the glowing magic look instead (`kMaterialLitBlend` turns that off).

`DrawList::addParticle` draws soft round sprites. `addParticleLook` adds a picture (whole or two flipbook cells that fade into each other), stretching along an axis, joined segments for ribbons and beams, light from the scene, a soft edge of its own and additive or multiply blending; the order they are added in is the order they are drawn in, up to `kMaxParticleLooksPerFrame`. `particleLook(particle)` turns a plain one into the same picture. The Overdraw view counts them.

A project's particle shader (`shaders/ParticleSurface.hlsli`, one function `surfParticle`; example `tests/surfaces/Rings.particle.hlsl`) is compiled with `mkrender_particle_shader` in CMake or by the host, and made with `createParticleShader`.

`setHdrOutput` turns on HDR output (DX12 and Vulkan, `hdrAvailable`): on a display with HDR switched on, highlights go above the white of the picture and the UI. The picture stays the graded SDR one up to half of white, so looks made on an ordinary display hold. `HdrOutput` has the brightness of white, of the UI and of the peak in nits. The window follows the system's HDR switch and moves between displays by itself, screenshots stay ordinary pictures, and `simulate` runs all of it on any display for tests. Inside, everything after the 3D scene draws to a 16-bit canvas of extended sRGB values (`mkrhi::Target::Overlay` follows by itself), which `shaders/Display.hlsl` turns into HDR10 or scRGB last.

`createGpuParticles` and `DrawList::addGpuParticles` keep and move an emitter's particles on the graphics card (up to 262,144 each): shapes, forces, values over life, and bouncing off a floor or off what the camera sees in the depth buffer. They step once per frame however many views draw them. They need DX12 or Vulkan (`gpuParticlesSupported`).

## MkRender scene editor

`tool/` edits a MealKit project's scenes (`assets/scenes/*.scene`) without the engine: an SDL3 window drawn by `mkrender`, Dear ImGui panels docked around the 3D view, ImGuizmo handles.

**Icons by kind** ([View] > Icons by kind, also in the view's right-click menu): under "Markers and areas", turns the icons and lines of one kind (spawn points, cameras, probes, paths, ...) off and on. A switched-off kind can't be clicked in the view; a selected object is still drawn.

**Navigation mesh and collision** ([View] menu): *Collision shapes* draws what the game collides with: a solid object's box or, with a model, what that model collides as (the convex hull unless chosen otherwise). *Navigation mesh* draws `assets/navmesh/<scene>.navmesh` over the scene. *Bake navmesh* writes it from the saved scene by running the project's `<name>_headless --bake-navmesh`, or, when the game has no built Release, the engine's `mealkit_navbake`. That one bakes the scene's solid objects, tilemaps and terrains the same way but can't know what the game's code adds, and the message says so; the status bar shows the bake and a click there cancels it.

**Import settings**: the Inspector also has **Import scale**, **Far-away versions** and **Texture size** for the object's model; a picture in the Assets window has **Texture size in models** in its menu (for pictures a .gltf refers to by file). **Animation files** adds the clips of other model files with the same skeleton, matched by joint name. All are kept in the same `.import` file, and a game shows them once it is built with an engine that reads them.

**Animation Graph** (**View > Animation Graph**, or **Graph** in the Animation window's State preview, or `--anim-graph`): the states of an `assets/animation/<set>.anim` file as boxes and their transitions as arrows with the conditions, one group per layer. Set the parameters and fire triggers on the left and the selected character changes state as it would in the game. Transitions are added (Shift+drag between two states), changed, reordered and removed; only the transition's own line of the file is rewritten. Box places are not saved, and states themselves are still written in the file.

**Attach points**: under **Hold a model at a joint** in the Animation window, set the joint, offset and rotation and **Save attach point** with a name. They are kept in the model's `.import` file; game code places things there with `asset::attachPlace`. **Hold it in the game** saves the model that is held too (a `hold` line): games draw it there without code, always or between two animation events.

**Effects and trails** in the same window puts particle effects and weapon trails at the attach points and switches them by the events of the animation state file, without game code. They are `effect` and `trail` lines in the `.import` file. Trails are shown on the character as the clip plays or is dragged along the ruler; a particle effect is only marked where it plays (MkFx shows what it looks like).

A model or picture can be dragged from the Assets window onto the Inspector's **Model** and **Image** boxes.

**Comparing objects**: **Pin** in the Inspector (or View > Compare Objects) shows up to four pinned objects side by side with the selected one. Differences are highlighted, values can be typed, and a cell's menu copies it to the selected object.

**Collision shape of a model**: select an object with a model and pick **Collision** in the Inspector: convex hull, box, sphere, capsule, triangle mesh, none, or boxes, spheres and capsules placed by hand with numbers (model space meters). It is saved at once in `<model file>.import` next to the model, for every object that uses it, and renaming, moving or deleting the model in the Assets window takes that file along. The game follows it where its code makes bodies with `asset::createModelBody` (games made from the current templates do).

**Camera preview**: select a virtual camera and a small window in the view's corner shows what it sees when the game starts (its body kind, targets, distance, angles and fov, as the engine places it; without player input, walls or blending). A camera that follows the player is shown with the player at the first spawn point. [View] > Camera preview switches it off.

**Asset folders**: the Assets panel groups files by folder; a folder folds away and stays folded. A search shows one flat list. Right-click a folder (or the empty part of the list) for **New folder**, and a folder for **Rename or move**; drag an asset onto a folder's name to move it there, with every place that names it changed.

**Color tags and favorites**: right-click objects in the hierarchy. A color tag is a bar at the row's left edge; favorites are listed at the top and found with `is:favorite`. Both are your own and are not saved in the scene.

**Project Problems** ([View] > Check all scenes and prefabs): what `--check-files` finds, in a window: every scene and prefab of the project and its modules, one file a frame. A click on a scene's line opens the scene and selects the object the line names. It reads the files as they are on disk, so unsaved changes are not in it.

**Material Library** ([View] menu, `tool/MaterialLibrary.h`): every named material of every model file of the project, with a picture on a ball and a search box. Double-click puts one on the selected objects (their `material` field, one undo step), dragging puts it on the object it is let go over, in the view or the hierarchy. **Select objects using this** finds its users in the scene, **Use the model's own material** takes it off again. **New instance...** makes a material instance, `assets/materials/<name>.material`: the picked material with a base color, metallic, roughness and emissive of its own. It is edited with the view following, has its own undo, and is put on objects like any material; renaming it or its base model keeps the references. The game needs module-asset 0.27.0 to draw one.

**Toon look and outline of a material** (the same window): toon shading with a shade color, edge position and hardness, pictures for shade, shift and ramp, received shadows and even ambient light; a face shadow picture, matcap, rim light and a hair highlight; an outline in meters or with the same width on screen, its color, a width picture, closed corners and the surface's light. Names and values follow VRM's MToon (`tool/MaterialFile.h` lists the lines, `include/mkrender/Mesh.h` what they mean). A game needs module-asset 0.29.0 to read these lines: an older one takes a file that has them as broken.

**One material of a model**: **Single materials** in the inspector lists the materials of the object's model; each can be drawn with a `.material` file while the others stay, so a VRM avatar of one file can have a face shadow picture on its face. It is a `material <file.material> <material name>` line in the model's `.import` file (`tool/ImportSettings.h`) and counts for every object with that model; an object's own `material` field still replaces them all. The **Material Instance** window has **Put on its base material only**. A game needs module-asset 0.35.0.

**Material Graph** ([View] menu, `tool/MatGraph.h`; while it is focused Ctrl+S, Ctrl+Z and Ctrl+Y are the graph's): a node graph saved as `assets/shaders/<name>.matgraph`, from which saving writes the project surface shader `<name>.surface.hlsl` (nodes drawn with `third_party/imnodes`). The window previews the graph on a sphere or a plane: parameter defaults written into the code, compiled on a thread with the DXC and `shaders/` of this build (`tool/MatPreview.h`; a build whose DXC or shader folder is gone shows no preview). Each node has its own foldable preview from the same compiled shader: a material per node picks what it shows, drawn unlit into one 8 x 8 atlas (so 64 nodes at most). The window also counts what the graph costs (`tool/MatCost.h`): the instructions and texture samples `surf()` adds to the plain material, against `surfaceInstructionBudget` / `surfaceSampleBudget` of `mealkit.project`, and on each node the figure for it and everything feeding it (one compile per node, in the background). A **Normal map** node tilts the material's normal by a `normal` texture parameter (glTF convention, tangents from screen derivatives, written into the generated file). A **Custom HLSL** node holds the user's own code: the body of a function of `a`..`d` and `input` (or one expression), returning float to float3, edited beside the canvas. The Surface node's **offset** input moves vertices (`surfOffset` and a `//@vertex <max>` line in the generated file, `shaders/Surface.hlsli`). Nodes are copied, cut, pasted and duplicated (Ctrl+C, X, V, D, or the right-click menu) with the links among them, also into another graph (the clipboard holds `.matgraph` text); **comments** are notes on the canvas, **groups** (Ctrl+G, Ctrl+Shift+G) frames whose title selects and drags their members. Both are `#@comment` / `#@group` lines of the file, remarks to a version that does not know them. Surface shaders written by hand are listed in the same window, read-only, with the preview recompiled on each save (`//@param` defaults as constants).

A **subgraph** of the material graph is a group of nodes in a file of its own, `assets/shaders/<name>.sub.matgraph`, used as one node in other graphs (also in other subgraphs). Make one from selected nodes (right-click, **Make subgraph**) or start an empty one with the button beside New graph. Its **Subgraph input** and **Subgraph output** nodes are the named pins of that node; an input is a float, float2, float3 or the mesh's UV, with a default that each use can change. A double click (or Open) on the node edits it; saving it writes again the shader of every material graph that uses it, directly or through other subgraphs. Links follow a pin through renames and moves. A subgraph makes no shader of its own, and one that is missing or uses itself is an error that leaves the last shader in place.

- **Hierarchy**: every object with its kind, parents and children (drag one onto another to parent it, onto empty space to move it to the top level), scene tree folders, search (words: `t:<kind>`, `is:hidden`, `is:locked`, `has:problem`; Enter selects what is found), add / duplicate / delete. Edit > Select all of this kind; Alt+Left / Alt+Right go through the earlier selections
- **Viewport**: the scene drawn with the project's lighting model (`lightingModel` in `mealkit.project`), sun shadows, point lights and post values from the scene; click to select, W/E/R move/rotate/scale handles (Ctrl snaps), F frames the selection; right drag orbits (with WASD/QE to fly), middle drag pans, the wheel zooms. Spawn points, lights and cameras show as icons; probes, reverb zones and game kinds without a model as line boxes (Alt shows names)
- **The view matches the game** (View > Game look, on): shadows, ambient occlusion, TAA, reflections, contact shadows, fog, outlines, light shafts and draw distances as `mealkit.project` sets them, models at the detail level the engine would pick (`tool/ModelLod.h`, the engine's own simplifier settings), water currents. Depth of field and motion blur are a switch of their own
- **Inspector**: name, kind (built-in or a game kind's name), folder or parent, parent-relative position / rotation / scale, model (glTF under `assets/`), color, checker, and the object's field lines with widgets picked from their text (numbers, true/false, `#RRGGBB` colors, camera enums); fields can be added and removed
- **Composition** ([View] menu; projects with `assets/game.compose`; engine `docs/MODULES.md` "Composition"): the systems of each object kind and their settings, added, removed and changed there and written at once; the choices come from `build/editor/systems.txt` (MealKit-Contract "Composition systems"). The step order is edited in MkEditor
- **Environment**: sun direction and color, sky / ground / fog, sky HDRI file values, post-processing (tone mapping AgX, neutral or off, exposure, bloom, vignette, grain, chromatic aberration, LUT file)
- Undo/redo (Ctrl+Z / Ctrl+Y) with a **History** panel that lists the steps by name, save (Ctrl+S), save as, new scene, project scene list; a file changed by MkEditor reloads by itself when nothing is edited here, or asks
- Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.

The file is written the way the engine's scene module writes it (same keys, order, shortest float text, `field` lines), so a scene the engine saved comes back byte for byte, and older formats are upgraded like the engine does. Game kinds' fields are kept as text, so nothing is lost without the game's code. When the project has `build/editor/kinds.txt` (written by MkEditor when it loads the game code, or `<game>_headless --write-kinds`; MealKit-Contract "Object kinds"), MkRender uses it for kind names, the [Add] menu, field labels, typed widgets and defaults, and rereads it when it changes.

Clicking selects what is drawn under the mouse: a model is hit on its triangles (a skinned one in the pose it shows, a face seen from behind only when its material shows both sides), so a click through a doorway or between branches reaches what is behind. Terrain is hit on its heights, everything else on its box. Assets dropped into the view and scatter painted onto models land on the same triangles.

Editing beyond one object: the inspector of several objects changes the values and fields they share (a dash where they differ, an arrow back to the default), Shift/Ctrl click and box select, Edit > Arrange (align, distribute), Drop to floor (End), hide (H) and lock, camera bookmarks (Ctrl+1..9 / 1..9) kept in the project's `build/editor/<scene>.view` like MkEditor, grid (G), snapping (the button beside the view mode at the top left of the viewport; Ctrl does the opposite while held) and its steps (View > Grid and snap), recent scenes, autosave to `build/editor/autosave/` (the scene, and painted heightmaps, splat maps and scatter in `<scene>.scene.painted/`; File > Recover autosave brings both back). In a project, unsaved work is also kept in the user's folder every 10 seconds (MkKit `Recovery`), and after a crash the next start with that project asks whether to recover it: the scene comes back as one undo step, painted files as unsaved edits. Nothing in the project changes until you save. The Assets window places models, prefabs and PNG sprites by dragging into the view and finds where a file is used; Edit > Save selection as prefab writes `assets/prefabs/<name>.prefab`. Sprites, scatter layers and virtual camera frustums are drawn. Terrain draws its heightmap in chunks, the far ones with less detail by the game's distances (a chunk with holes and the chunks under the brush stay at full detail; rays, brushes and picking always use the heightmap itself). Skinned models play the clip of their `anim` field in a loop (the inspector picks it; View > Play animations), and the Assets window shows pictures of models and PNGs (Pictures button).

**Place along path** (roads and fences): select a `path` object, choose a model or prefab under **Place along path** in the Inspector and press the button. The copies go end to end or at a spacing, turned to the path's direction, with side and height offsets, stretch to fit and solid or decoration collision. They are ordinary objects in the folder `Along path/<name> #<id>`; **Place again** replaces what is in it, as one undo step.

**Prefab instances**: what is placed from a `.prefab` keeps a link to it (scene format 6: `prefab` and `override` lines). When the file changes, the instances in the open scene follow; a value changed in the scene stays, is marked in the inspector, and can be applied to the prefab or taken back, one by one or all. Prefabs can hold instances of other prefabs, and one that is nothing but an instance with its own changes is a variant. The objects in the scene are always whole, so games read them without the prefab. `--check-prefabs <project>` lists broken links and scenes that are behind (exit code 1), `--update-prefabs <project>` brings them up to date without a window.

**Assets by path**: right-click an asset in **Assets** for **Where it is used** (every place in the project that names it: scenes, prefabs, tables, screens, effects, sounds, game code) and **Rename or move**, which changes all these places at once. **Edit > Undo asset rename** takes the newest rename back. **Delete** (a file or a folder) first lists the places that name it, then moves it to the project's `build/trash/` (nothing is erased); **Edit > Undo asset delete** brings the newest one back. Not during a co-edit session.

**Editing tools**: copy, cut and paste as text, also into another scene or window; replacing the selection with a model or prefab (right click in Assets); dragging with V held puts a corner on another corner, with N held on the surface under the mouse, on request turned to it; a pivot that moves (Insert); measuring (M); layers to hide or lock groups of objects; top, front and side views beside the 3D view (the **Side Views** panel).

**Light**: spot lights with a cone handle, cookies and shadows; the **Lights** panel lists every light with its values and says when there are more than the project draws; `post_area` boxes change exposure, bloom, lens effects and fog while the camera is inside (`include/mkrender/PostArea.h`, the same code in the engine); a time of day (hour, latitude, north) sets the sun and the sky colors.

Sprites: the inspector picks the image from the project's PNGs, shows the whole sheet with its column/row grid (click a cell to show it) and sets the pivot with 3 x 3 buttons. A project with `view2d true` in `mealkit.project` opens in an orthographic front view along +z that doesn't turn (right drag pans, W/S move up and down), with the grid on z = 0, the move handle on x/y and the rotate handle about z only.

Kinds file extras: fields marked `gizmo=radius` (a point light's `range`) show as rings around the selected object with a handle to drag (Ctrl snaps to the move step). The hierarchy draws each object's kind icon in its color and a "!" after objects with a problem MkRender can see (a model or image that doesn't load, a sprite without an image, a kind the project doesn't have, an unbaked probe); hover for the text. The Look Dev tab ([View] menu) shows one model on a turning stand under fixed lighting (four presets and the project's `.hdr` files, a lighting model, zoom, flash and dissolve): the model clicked in Assets > Models, else the selected object's. A model with shape keys gets a slider for each: a face is put together by hand there, and *Copy as code* gives the lines that set it in a game (weights are not saved in the model). A model that breaks into pieces gets one slider that pulls them apart.

Brushes (select a terrain or scatter layer, B or the inspector's Brush box): terrain raise/lower/flatten/smooth and scatter paint/erase (Shift erases) onto terrain and floors, with the radius and strength in the inspector; a stroke is one undo step, and the painted 16-bit PNG and `.scatter` file are written when the scene is saved. A terrain or layer without a file gets a new one (`assets/terrain/<scene>_<id>.png` / `.scatter`). A layer material with more than four materials takes up to eight layers: the Paint layer brush then offers New weights for layers 5 to 8 (a second splat map, the `splatmap2` field; `tiling4`..`tiling7`). Terrain also has an erosion brush (rain cuts gullies), stamps (hill, mountain, mesa, crater: one per click, Shift turns it upside down) and a hole brush (cuts holes through the ground, Shift fills them; kept in the alpha of the heightmap PNG; not while co-editing). Flatten and the other height brushes don't pick the ground through a hole. Scatter painting can be limited to a range of slopes and world heights and can sink new instances into the ground; these are brush settings, not saved. A scatter layer can mix up to 16 models by weight (Inspector > Models; which one stands where follows from its place, so the `.scatter` file stays as it is) and its instances can lean with the slope of the terrain under them (Lean with ground, 0..1; on floors and other objects they stay upright). An older MkRender or engine shows such a layer upright with its first model.

Rendering parts like the engine: the sky HDRI (baked once into the project's `build/cache/environments/`, the file the engine reads), the color LUT, reflection probes from their `.mkprobe` files, and model textures as BC7/BC5 from the engine's texture cache (`build/cache/textures/`, filled when missing; View > Compress model textures turns it off). [Bake probes] in the Environment window (or the probe's inspector) renders six faces per probe and writes `assets/probes/<scene>_<id>.mkprobe`, the editor's files. [Grading capture] saves the view without the LUT to `art/grading/<scene>.png` with a `neutral.cube` beside it, to grade in an external tool and export into `assets/lut/`.

**Settings** (Ctrl+,) has the language, theme (dark, light, high contrast), size of everything and of text for the whole suite, and on Linux a native Wayland window. **View > Layouts** keeps panel arrangements under a name. **Manual** (Shift+F1) opens the manual's scene editor page. Assets can be dragged to the window of another tool (a texture onto MkFx, a sound onto MkAudio), and models and prefabs from there into the scene.

Without a project it starts on the suite's recent projects and [Open folder...]. The project menu at the right of the menu bar switches projects (an unsaved scene is asked about first) and opens this one in the editor or another tool. The status bar at the bottom shows unsaved work, unreadable scene lines and models, the scene, the selection, and the graphics backend.

```
MkRender [--project <folder>] [--file <.scene|.gltf|.glb|.vrm>] [--select <id>] [--lighting pbr|toon|unlit]
         [--debug-layer] [--frames N --capture out.png [--click x,y] [--press key]] [--bake-probes] [--grading-capture] [--editor-play] [--window <name>] [--version]
         [--coedit-host <port> | --coedit-lan <port> | --coedit-join <host:port> [--coedit-token <text>]]   # co-edit session, below
         (test and screen-check options: --view-mode, --pixel, --window-rect x,y,w,h, --no-present, --script <file>, --check-edits)
         (--script runs one line a frame, without the user's settings and without the mouse and keyboard: select, drag, wait, log, quit ... (`tool/CoeditApp.cpp`); `view <distance>` sets the orbit distance and `radius-drag <frames> <radius>` grabs
          the selected object's first `gizmo=radius` handle with the mouse, pulls it along +x to that radius and prints the field: a hand check of the handle without a person)
MkRender --check-scene <file.scene>   # read + write in memory: same / upgraded / FAIL with the first differing line
MkRender --check-prefabs <project>    # links of its scenes and prefabs: broken, or behind their file
MkRender --update-prefabs <project>   # writes the scenes and prefabs that are behind
MkRender --write <scenes/x.scene|prefabs/x.prefab> --from <text file> --project <folder> [--base <text file>] [--dry-run]   # no window: the whole new text of that file under assets, checked first; prints the difference, exit 1 when it brings in a mistake (MealKit-Contract docs/CONTRACT.md "Writing asset files")
MkRender --undo-write <scenes/x.scene|prefabs/x.prefab> --project <folder> [--dry-run]   # takes back the newest --write of that file, unless it was changed since
MkRender --check-files --project <folder>   # what --write would say about every scene and prefab of the project and its modules, exit 1 on an error; --check-file <scenes/x.scene> for one
MkRender --uses <asset> --project <folder>   # no window: every place in the project that names the asset (a path under assets, or a folder of them)
MkRender --rename-asset <asset> --to <path> --project <folder> [--dry-run] [--anyway]   # renames or moves it and changes all these places, all or nothing
MkRender --undo-rename --project <folder> [--dry-run]   # takes the newest rename back, unless one of its files was changed since
MkRender --check-terrain <file.png|file.scatter>   # decode + encode with mkterrain: same bytes, or the same samples from another encoder
MkRender --project <folder> --render-golden <shots.txt> <out folder>   # the MealKit engine's graphics regression shots (engine/tests/golden), 1600 x 900, no UI
```

Playing goes through the project's running MkEditor (MealKit-Contract "Scene service" on the live connection): MkRender finds it in `<project>/build/live/`, and the Editor menu (F5, Shift+F5) saves the scene and asks the editor to play it in its play view, from this view's camera with Shift (solo; a selected spawn point is used as is), stop, look through the selected virtual camera or preview a cutscene. The editor's [Scenes] window and asset menu open a scene here with "Open in MkRender".

**Co-edit**: two or more MkRender windows can edit one scene at the same time (`tool/CoeditLink.*`, `tool/CoeditApp.cpp`; the ops, ordering server and wire format are MealKit-Contract "Co-edit ops" and "Co-edit session"). One window hosts (`--coedit-host <port>`, this computer only; `--coedit-lan <port>` for other computers, with a room token) and the others join (`--coedit-join <host:port> [--coedit-token <text>]`), or use the dialog in the window. Windows must be the same MkRender version with the same object kinds. A joiner whose connection breaks keeps editing and reconnects. One that joins late gets the painted heightmaps, splat maps and scatter layers as they are now, however long the session has been going. After 5 wrong room tokens a computer has to wait a minute. `mkcoedit_server` (MealKit-Contract) hosts without a window and saves the scene, the painted files and the tables. The end-to-end scripts are `tests/coedit_e2e*.py`; `--script <file>` drives a window for them.

A VRM avatar's MToon materials are drawn with the toon look and outlines above (`tool/Vrm.h` `applyMtoon`); its rim light, matcap and moving textures are not drawn. A `.gltf`/`.glb`/`.vrm` opens in a new unsaved scene as one decoration. The build writes `mealkit-tool.txt` next to the exe (`opens .scene .gltf .glb .vrm`), so MkEditor lists MkRender in its [Tools] menu when that folder is in `%LOCALAPPDATA%\MealKit\tools\render\` or given with `--tool-path`; the editor starts tools with `--project <folder> --file <file>`.

## Building

```
build.bat                     # Windows: DX12, Release, Ninja; runs the tests (mkrender needs a DXC with SPIR-V support); add Vulkan for the Vulkan backend into build\windows-vulkan\
cmake -S . -B build/linux && cmake --build build/linux && ctest --test-dir build/linux   (build/<os>: windows, linux, macos)
cmake -S . -B build/linux-webgpu -G Ninja -DMKRHI_BACKEND=WebGPU   # Linux X11 (Dawn + Tint, see below)
emcmake cmake -S . -B build/web -G Ninja                            # browser (Emscripten; WebGPU is the only backend there)
```

The WebGPU backend (`src/mkrhi/webgpu/`) uses Dawn's release build (`MKRHI_DAWN_DIR`, default `~/.local/share/MealKit/tools/dawn-*`) and its `tint` to turn the shaders into WGSL: DXC writes SPIR-V 1.3 with `MKRHI_WEBGPU=1`, where `shaders/Bindless.hlsli` and `shaders/Compute.hlsli` declare separately bound resources instead of descriptor arrays, reached only through the `mk*` helpers. Square power-of-two asset textures (RGBA8, BC7, BC5 and Rgb9e5 cubes, up to 2048) go into texture array pools per format and size class (512, 2048), a smaller one starting at a lower mip of its class; the index carries pool, layer, mip bias and last mip. Everything else (render targets, storage textures, other formats and sizes) gets a direct id, and a draw binds only the ones the host names with `CommandList::useTextures` (two 2D, a cube and a depth texture, read with a comparison sampler through `mkShadowGather`; the ids go along in a small uniform buffer). The renderer names its own: shadow map, environment cubes and toon ramp for scene passes, the inputs of each post pass, the UI atlases. DX12 and Vulkan ignore the call. A material's texture of another size (not square, not a power of two) is read from a pooled square copy the renderer makes (up to 512, `Renderer::createTexture`; not for terrain layers 4 to 7). Storage buffers are read through `mkBufferLoad` (group 0, in `ShaderRead`) and written through `mkRwLoad`/`mkRwStore` (group 3, compute, in `UnorderedAccess`); storage textures are write-only (two Rgba8Unorm, one Rgba16Float, one R32Float), through `mkRwStore2D`. `mkBuffer` reaches only the upload ring there. GPU timers use pass timestamps (a section runs from the start of the next pass to the end of the current or last one), the pipeline cache keeps Dawn's blobs in `<pipelineCache>/pipelines.webgpu`, and the debug UI has its own drawing (`WgpuImGui.cpp`), so the scene editor builds too. Every binding fits WebGPU's default limits: 16 sampled textures (12 pools + 4), 7 storage buffers and 4 storage textures per shader stage; it needs BC compression, RG11B10 render targets and 64 bytes of immediates (Chrome 150+). The goldens and `mkrender_compute` match the Vulkan results on Dawn's Vulkan backend.

In a browser (Emscripten 7, its `emdawnwebgpu` port; Tint still comes from the native Dawn package) the device draws into a canvas named by `mkrhi::WebCanvas` (CSS selector). Blocking waits (adapter and device requests, readbacks) use JSPI (`-sJSPI`, Chrome 137+), so the host keeps a plain frame loop; `endFrame` waits for the next animation frame instead of presenting (a 100 ms timer in hidden tabs). `mkrender_golden.html` and `mkrender_compute.html` (reference images embedded) run the same checks and print to the page; serve `build/web` over http (`python3 -m http.server`). There's no pipeline cache there (the browser keeps its own), and timestamps are quantized by the browser.

The other tests are `mkrender_tests`, `mkrender_strings_test`, `mkrender_compose_test`, `mkrender_sceneedit_test`, `mkrender_scenefilter_test`, `mkrender_pickmesh_test` and `mkrender_model_test` (tool) and `mkrender_compute`. The tests include render goldens without the engine (`tests/GoldenTest.cpp`, Windows): `mkrender_golden` opens a hidden window, draws four fixed scenes made in code (PBR, toon and unlit lighting with shadows, point lights, an outline, bloom, particles and a UI panel; a 2D front view with sprites for layer order, blending, flips, point and linear sampling and a sheet cell; sprite effects; sprite glow and motion blur) and compares each with `tests/golden/<shot>.png` like the engine's graphics regression test (a channel more than 8 apart makes a pixel off, at most 0.5% off). DX12 and Vulkan compare against the same images. On a difference it writes the image and a `-diff.png` (red = off) to `<build>/golden/`; `mkrender_golden --update` replaces the references after a change made on purpose. With `MKRENDER_VALIDATE=1` a Vulkan or DX12 run also turns the validation layer on and counts its errors as failures. Without a GPU (CI) it prints SKIP and passes. By hand on a screen (`xvfb-run`): `tests/recovery_e2e.py <MkRender>` kills windows with unsaved work and recovers it, `tests/coedit_e2e*.py` run co-edit sessions, `tests/edit_e2e.py` drives the editing tools and prefab instances.

Options for a host project that adds it with `add_subdirectory`:

| Variable | Meaning |
|---|---|
| `MKRHI_BACKEND` | `DX12` (default on Windows) or `Vulkan` (default elsewhere) |
| `MKRHI_VULKAN_INCLUDE_DIRS` | Vulkan headers, volk and VMA folders (default: the copies in `third_party/`; volk loads `vulkan-1` at run time, no SDK needed) |
| `MKRHI_IMGUI_TARGET` | a Dear ImGui target with the matching backend: builds `mkrhi::imgui*` for debug UI. Only its include folders are used; the host links ImGui |
| `MKRHI_TRACY_TARGET` | a Tracy target: GPU frame zones on DX12 when it defines `TRACY_ENABLE` |
| `MKRENDER_OBJECT_LIBRARIES` | `ON` builds OBJECT libraries (for a host DLL that exports every symbol) |
| `MKRENDER_DXC` | `dxc` with SPIR-V support (default: on `PATH` or MealKit's download cache). Without it only `mkrhi` is built |
| `MKRENDER_USER_CONFIG`, `MKRENDER_USER_CONFIG_INCLUDE_DIRS` | your own types (above) and the folders that header needs |
| `MKTERRAIN_STB_DIR` | stb_image and stb_image_write for `mkterrain` (default `third_party/stb`) |
| `MKRHI_ASTC`, `MKRHI_ASTCENC_DIR` | ASTC on the CPU: `ENCODE` (default: `mkbake` makes ASTC, and it can be unpacked), `DECODE` (unpacked only, for GPUs without ASTC and code that needs pixels) or `OFF`, and the astc-encoder folder (default `third_party/astcenc`) |
| `MKBAKE_BC`, `MKBAKE_BC7ENC_DIR` | BC7/BC5 compression in `mkbake` (default on) and the bc7enc folder (default `third_party/bc7enc`) |
| `MKRENDER_BUILD_TOOL` | the scene editor (default: on when built standalone on Windows or Linux; it needs `mkrender`, so a DXC) |

`third_party/` holds what the standalone build and the scene editor use: Vulkan-Headers, volk, VMA, D3D12MA, SDL3, Dear ImGui (docking), ImGuizmo, imnodes, cgltf, meshoptimizer, stb_image, stb_image_write, bc7enc, astc-encoder, the RenderDoc API header, Fluent UI System Icons, Pretendard, [MkKit](https://github.com/MealKit-Engine/MkKit) (the suite's theme, widgets and strings for the scene editor, copied with its `tools/vendor.ps1`) and mkcontract (MealKit-Contract's live client, copied with its `tools/vendor.ps1`) (`mkbake`), each with its license. A host that adds MkRender with `add_subdirectory` uses its own copies through the variables above.

GPU capture tools (RenderDoc, PIX) are loaded by the host from `DeviceDesc::beforeDeviceCreate`, which runs right before the device is made.

## In MealKit

The engine pins a copy in `third_party/mkrender` (`tools\update_mkrender.ps1 -From <checkout>`) and wraps it in the engine modules `rhi` (`mealkit::rhi`, engine log, capture tools) and `render` (`render::Renderer` with the job system, shader hot reload, PNG screenshots; model, texture, sky and sprite loading from engine assets; the texture and environment caches and probe files through `mkbake`). To work on both, configure the engine with `-DMEALKIT_MKRENDER_DIR=<checkout>`.

## Third-party notices

`THIRD_PARTY_NOTICES.txt` holds the licenses of everything the program links or ships; every package has it. It is written by
`pwsh -NoProfile -File tools/gen_notices.ps1` from `third_party/<lib>/mealkit.txt` and the libraries' own license files, never by hand.
A new library needs that `mealkit.txt`; the `mkrender_notices` test fails without it, or when the file is out of date (also after copying in
another version of MkKit or another library of ours).

## License

MIT, see `LICENSE`.
