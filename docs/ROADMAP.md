# MkRender work left

Only work that is left. When an item is done, remove it here and describe it in the engine's `docs/CHANGELOG.md` under the item's name (MkRender versions are in `git log`).
Sources: engine `docs/ROADMAP.md` "Scene editing in MkRender, leftovers", "MkRender leftovers" and "Design refresh for the rest of the suite"; engine `docs/TOOL_DESIGN.md` sections 6 and 7; the scene tree, inspector and viewport items of the engine's "Editor usability" list (moved here 2026-11-22, sections 4 and 5; numbers are those of the 2026-11-04 list).

Only work an agent can do without a person is listed here. MkRender's hand checks (the screenshot beside the editor at the same DPI for TOOL_DESIGN section 6 item 7, dragging a `gizmo=radius` handle, dragging, Shift+click adding and Delete removing the points of a `path` object) and the decision whether to publish MkRender as a product of its own are in the engine's `docs/ROADMAP_HUMAN.md` (moved 2026-11-24).

**Suggested order**: section 4 one piece at a time when scenes grow (FuseTag maps); RD5 and later of section 6 are picked by the user.

## 4. Usability items moved from the editor (2026-11-22)

The editor's scene editing left in MkRender step 10, so these items of the engine's "Editor usability" list apply to MkRender's hierarchy, inspector and view. Not scheduled: pick before work starts, and put open design questions in the engine's `docs/DECISIONS.md` first. MkRender has a search with filter words (0.19.0) and a selection history in the hierarchy, a "Markers and areas" switch with a switch per kind (0.37.0), names of the selected objects (all with Alt) in the view, "Select all" and "Select all of this kind"; the rest below is missing (checked in `tool/App.cpp`).

- [ ] **Scene tree**: Left from done items: select by condition such as `power > 10` (21, deferred, engine `docs/DECISIONS.md`), separators (18).
- [ ] **Inspector**: 10. pinned and multiple inspectors for comparing objects, and remembering which sections are collapsed. Left from done items: tabs in field groups (2), drag and drop and a preview button in asset/event pickers (4), `validate` rules (6).
- [ ] **View**: Left from done items: `gizmo=point` (29; `gizmo=radius` exists).

## 5. What MkRender does not cover (2026-11-22)

By design it stays with MkEditor, which MkRender reaches over the live link (checked on Linux with `--editor-play`): playing (solo, from here, multi-player, game code hot reload, sim debug), the look-through and cutscene previews drawn by the running game's camera brain, the feedback, tables and tuning panels, event light previews, and building and exporting.
Not covered yet and not scheduled: viewing the scene through a cutscene with no editor running (virtual cameras have a preview since 0.37.0), and the items of section 4.

## 6. Commercial level (proposed 2026-12-25)

What the scene editor and the renderer still lack next to the Unreal and Unity level editors, from a read of the code. **Only the lines marked "decided" are decided** (engine `docs/DECISIONS.md` 2026-12-25): pick the others before work starts. The rules for every line and the order between the tools are in the engine's `docs/ROADMAP.md` "Suite tools at commercial level"; "row first" means an engine `docs/DECISIONS.md` row decided with the user. Items of section 4 are not repeated.

- [ ] **RD1 to RD4, leftovers**: decals and playing particles in the view (RD1; both come from the running game's events), a color LUT per area (RD4: two LUTs would have to be blended in the post pass).
- [ ] **RD5. Terrain and foliage**: holes cut in a co-edit session (needs a MealKit-Contract op); (done in 0.72.0: placement rules for scatter layers, `tool/PlaceRules.h`; prefabs by rules are not covered); scatter aligned to the ground, several models per layer (alignment needs a scene format change). Meshes along a `path` are placed as separate objects (Place along path): one mesh bent along the curve is not covered.
- [ ] **RD6. Materials and assets**: subgraphs, a material library (done: the Material Library window lists every named material of the models and sets objects' `material` field, 0.53.0; material instances with their own base color, metallic, roughness and emissive, 0.55.0; compiled, not tested); import settings per texture and model; tags in the asset browser (references: engine ROADMAP CON2).
- [ ] **RD7. Animation view**: attach points saved with a model or clip (row first: the engine has no format for them; the window previews a model held at a joint without saving). Several skins per model, up to 256 joints and shared animation files are done (0.60.0). Morph targets are the engine's G20.
- [ ] **RD8. Baking**: lightmaps and ambient occlusion (row first: AO is baked in Blender now), each with progress and cancel.
  - 2026-12-31: ambient occlusion baking stays in Blender for now (the coordinator's pick, can change later). No baking in MkRender and no lightmaps.
- [ ] **RD9. Blockout** (decided): the blockout boxes exported to Blender. No mesh editing and no cut-outs: modeling belongs to Blender (criterion 4).
- [ ] **RD11. Measuring and capture**: a shader cost view, a RenderDoc capture button, a turntable as one video file (it writes pictures now).
- [ ] **RD12. Renderer and automation**: recovery from a lost device (the window still closes; unsaved work is kept first), texture streaming, a temporal upscaler (row first; EASU is in the engine's "Opt-in rendering features", HDR output is G21); scene edits from the command line for scripts and agents (engine ROADMAP MCP2).

## 7. Commercial level in stages (user's goal, 2026-12-31)

The user asked for MkRender to reach a commercial engine's level in three stages, in this order: Godot, then Unity, then Unreal. Work a stage through before starting the next. This picks the order of the lines above; lines marked "row first" still need their decision. Modeling and animation keys stay in Blender (decided). Camera moves can be keyed in the Cutscene window or made in Blender (decided, 2026-12-31). The graphics lines are kept by the graphics work and are only listed here.

### Stage 1: Godot level
- [ ] **Editor**: import settings (RD6); attach points saved (RD7, row first); more than 4 terrain layers (done: up to 8 with a second splat map, 0.52.0; compiled, not tested).
- [x] **Graphics**: PBR materials, four shadow cascades, automatic exposure, a procedural sky (all opt-in), upscaling (edge and temporal, 0.43.0), probe blending (0.43.0).
- Reached when: a small 3D level (terrain, placed props, lights and sky, an animated character, one cutscene, a navmesh) can be made from an empty scene with MkRender and Blender only, without editing a text file, following the manual; that level is kept as a sample with a picture test; and the lines above are done.
- 2026-12-31: the level was made by hand and is kept as samples/level with the picture test mkrender_level_picture. All but the navmesh could be made in MkRender alone. 2027-01-01: the navmesh too, with an engine that has `mealkit_navbake`.

### Stage 2: Unity level
- [ ] **Editor**: pinned and multiple inspectors (section 4, item 10); material instances and a material library (RD6); lightmaps and ambient occlusion baking (RD8: not now, AO stays in Blender).
- [x] **Graphics**: area lights, global illumination (probe volumes, one box at a time), occlusion culling (occluder boxes placed by hand). All placed as scene objects; compiled, final tests still to run.
- Reached when: two people's edits to one scene merge without editing the file by hand; a scene of 10,000 objects holds 60 frames a second in the view on a mid-range graphics card (measured on Windows); and the lines above are done.

### Stage 3: Unreal level
- [ ] **Editor**: subgraphs in the material graph (RD6); large worlds that load by area, edited as one; texture streaming and recovery from a lost device (RD12).
- [ ] **Graphics**: virtual shadow maps (done: soft edges included, 0.57.0), traced global illumination (done in screen space, 0.57.0; and around the camera without any setup, also from outside the picture and behind it, with `setDynamicGi`, 0.72.0: probes that remember the surfaces they see and light them again when a lamp, the sun or an object moves; left there: mirror-like reflections of that light, emissive surface shaders, characters as light sources; hardware ray tracing is not used), GPU-driven geometry (done: view and occlusion culling of static instances with indirect draws, 0.57.0; not covered: skinned meshes, shadows, automatic detail levels). All opt-in, tried on Linux with a software Vulkan driver only.
- Reached when: a world of at least 4 km by 4 km can be edited and played while it streams, within a fixed memory budget, and the lines above are done.

