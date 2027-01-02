# MkRender work left

Only work that is left. When an item is done, remove it here and describe it in the engine's `docs/CHANGELOG.md` under the item's name (MkRender versions are in `git log`).
Sources: engine `docs/ROADMAP.md` "Scene editing in MkRender, leftovers", "MkRender leftovers" and "Design refresh for the rest of the suite"; engine `docs/TOOL_DESIGN.md` sections 6 and 7; the scene tree, inspector and viewport items of the engine's "Editor usability" list (moved here 2026-11-22, sections 4 and 5; numbers are those of the 2026-11-04 list).

Only work an agent can do without a person is listed here. MkRender's hand checks (the screenshot beside the editor at the same DPI for TOOL_DESIGN section 6 item 7, dragging a `gizmo=radius` handle, dragging, Shift+click adding and Delete removing the points of a `path` object) and the decision whether to publish MkRender as a product of its own are in the engine's `docs/ROADMAP_HUMAN.md` (moved 2026-11-24).

**Suggested order**: section 4 one piece at a time when scenes grow (FuseTag maps); RD5 and later of section 6 are picked by the user.

## 4. Usability items moved from the editor (2026-11-22)

The editor's scene editing left in MkRender step 10, so these items of the engine's "Editor usability" list apply to MkRender's hierarchy, inspector and view. Not scheduled: pick before work starts, and put open design questions in the engine's `docs/DECISIONS.md` first. MkRender has a search with filter words (0.19.0) and a selection history in the hierarchy, a "Markers and areas" switch with a switch per kind (0.37.0), names of the selected objects (all with Alt) in the view, "Select all" and "Select all of this kind"; the rest below is missing (checked in `tool/App.cpp`).

- [ ] **Scene tree**: select by condition such as `power > 10` (21, deferred, engine `docs/DECISIONS.md`; `tool/SceneFilter.h` has words only), separators (18).
- [ ] **Inspector**: tabs in field groups (2), a preview button in sound and event pickers (4), `validate` rules (6).
- [ ] **View**: `gizmo=point` (29; only `gizmo=radius` is read, `tool/AppEditTools.cpp`).

Done since the list was made: 10, pinned objects side by side (Compare Objects, `tool/AppCompare.cpp`, ab68a62) and collapsed Inspector sections remembered (`closedSection` in the preferences, 4f14052); 4, models and pictures dragged onto pickers (365e9dd).

## 5. What MkRender does not cover (2026-11-22)

By design it stays with MkEditor, which MkRender reaches over the live link (checked on Linux with `--editor-play`): playing (solo, from here, multi-player, game code hot reload, sim debug), the look-through and cutscene previews drawn by the running game's camera brain, the feedback, tables and tuning panels, event light previews, and building and exporting.
Not covered yet and not scheduled: viewing the scene through a cutscene with no editor running (virtual cameras have a preview since 0.37.0), and the items of section 4.

## 6. Commercial level (proposed 2026-12-25)

What the scene editor and the renderer still lack next to the Unreal and Unity level editors, from a read of the code. **Only the lines marked "decided" are decided** (engine `docs/DECISIONS.md` 2026-12-25): pick the others before work starts. The rules for every line and the order between the tools are in the engine's `docs/ROADMAP.md` "Suite tools at commercial level"; "row first" means an engine `docs/DECISIONS.md` row decided with the user. Items of section 4 are not repeated.

- [ ] **RD1 to RD4, leftovers**: a color LUT per area (RD4: `PostAreaFields` has no `lut`, and two LUTs would have to be blended in the post pass); in the view, the particle effects at a model's attach points and in a cutscene are only marked (`tool/AppEffects.cpp`, `tool/AppCutscene.cpp`), and decals and particles of game events come from a running game. Done: placed decals are drawn (`tool/AppRender.cpp`, 9f3cc71, 0.49.0); particle effects placed in a level play in the view (`tool/PlacedEffects.h`, 0.77.0, test `mkrender_effects_picture`).
- [ ] **RD5. Terrain and foliage**: holes cut in a co-edit session (MealKit-Contract `CoeditPaint.h` has heights, splat and scatter, no holes); a scatter layer's instances lean with terrain only, not with floors or rock models, and the brush can't paint one model of a mix by itself (use a layer each); one mesh bent along a `path` (Place along path puts separate copies). Done: placement rules for scatter layers (`tool/PlaceRules.h`, 0.72.0; prefabs by rules are not covered); several models per layer and leaning with the terrain (fields `models`, `modelWeight`, `align`, `tool/AppScatter.cpp`, 0.78.0; the game needs engine modules scene 0.15.0 and render 0.32.0 or newer).
- [ ] **RD6. Materials and assets**: subgraphs; tags in the asset browser (references: engine ROADMAP CON2). Done: the Material Library (`tool/MaterialLibrary.cpp`, ea291e3, 0.53.0), material instances (`.material` files, ce54c37, 0.55.0), import settings per model and texture (`<file>.import`, `tool/ImportSettings.h`, 4f14052).
- [ ] **RD7. Animation view**: morph targets are the engine's G20. Done: attach points saved in `<model>.import` (f2d6923; effects, trails and held models on them, 0.66.0), several skins per model, up to 256 joints and shared animation files (0.60.0).
- [ ] **RD8. Baking**: lightmaps and ambient occlusion (row first: AO is baked in Blender now), each with progress and cancel.
  - 2026-12-31: ambient occlusion baking stays in Blender for now (the coordinator's pick, can change later). No baking in MkRender and no lightmaps.
- [ ] **RD9. Blockout** (decided): the blockout boxes exported to Blender (stairs, rooms, ramps and cylinders are placed as boxes, `tool/AppMenus.cpp`; nothing exports them). No mesh editing and no cut-outs: modeling belongs to Blender (criterion 4).
- [ ] **RD11. Measuring and capture**: a turntable as one video file (it writes pictures, `tool/AppCapture.cpp`). Done: the Shader Costs window (`tool/AppShaderCost.cpp`, 89a8901) and the RenderDoc capture button (`tool/RenderDoc.cpp`, 8f32d24).
- [ ] **RD12. Renderer and automation**: recovery from a lost device (the window still closes; unsaved work is kept first), texture streaming. Done: temporal upscaling (f775abb, 0.43.0; HDR output is G21); files written from the command line for scripts and agents (`--write`, engine `docs/CHANGELOG.md` MCP2, 0.28.0).

## 7. Commercial level in stages (user's goal, 2026-12-31)

The user asked for MkRender to reach a commercial engine's level in three stages, in this order: Godot, then Unity, then Unreal. Work a stage through before starting the next. This picks the order of the lines above; lines marked "row first" still need their decision. Modeling and animation keys stay in Blender (decided). Camera moves can be keyed in the Cutscene window or made in Blender (decided, 2026-12-31). The graphics lines are kept by the graphics work and are only listed here.

### Stage 1: Godot level
Lines done (checked against the code 2027-01-02):
- **Editor**: import settings (RD6, 4f14052); attach points saved (RD7, f2d6923); up to 8 terrain layers with a second splat map (d5f22dd, 0.52.0; no picture test).
- **Graphics**: PBR materials, four shadow cascades, automatic exposure, a procedural sky (all opt-in), upscaling (edge and temporal) and probe blending (f775abb, 0.43.0); the goldens in `tests/golden` cover them.

- [ ] **Reached when**: a small 3D level (terrain, placed props, lights and sky, an animated character, one cutscene, a navmesh) can be made from an empty scene with MkRender and Blender only, without editing a text file, following the manual; that level is kept as a sample with a picture test; and the lines above are done. Left: the sample `samples/level` (picture test `mkrender_level_picture`) has a character without animation clips and no navmesh file (`samples/level/README.md`). The navmesh can be baked from MkRender with an engine that has `mealkit_navbake` (2027-01-01).

### Stage 2: Unity level
Lines done (checked against the code 2027-01-02):
- **Editor**: pinned objects compared side by side (`tool/AppCompare.cpp`; section 4, item 10); material instances and a material library (RD6).
- **Graphics**: area lights, global illumination (probe volumes, one box at a time), occlusion culling (occluder boxes placed by hand), all placed as scene objects, with goldens (`tests/golden/area_lights.png`, `gi_room.png`).

- [ ] **Editor**: lightmaps and ambient occlusion baking (RD8: not now, AO stays in Blender).
- [ ] **Reached when**: two people's edits to one scene merge without editing the file by hand (done: co-editing, and `MkRender --merge`, `tool/SceneMerge.cpp`, test `mkrender_scenemerge_test`); a scene of 10,000 objects holds 60 frames a second in the view on a mid-range graphics card (not measured: it needs such a card on Windows); and the lines above are done.

### Stage 3: Unreal level
- [ ] **Editor**: subgraphs in the material graph (RD6); large worlds that load by area, edited as one; texture streaming and recovery from a lost device (RD12).
- [ ] **Graphics**: virtual shadow maps (done: soft edges included, 0.57.0), traced global illumination (done in screen space, 0.57.0; and around the camera without any setup, also from outside the picture and behind it, with `setDynamicGi`, 0.73.0: probes that remember the surfaces they see and light them again when a lamp, the sun or an object moves; left there: mirror-like reflections of that light, emissive surface shaders, characters as light sources; hardware ray tracing is not used), GPU-driven geometry (done: view and occlusion culling of static instances with indirect draws, 0.57.0; not covered: skinned meshes, shadows, automatic detail levels). All opt-in, tried on Linux with a software Vulkan driver only.
- Reached when: a world of at least 4 km by 4 km can be edited and played while it streams, within a fixed memory budget, and the lines above are done.

