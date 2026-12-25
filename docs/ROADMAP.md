# MkRender work left

Only work that is left. When an item is done, remove it here and describe it in the engine's `docs/CHANGELOG.md` under the item's name (MkRender versions are in `git log`).
Sources: engine `docs/ROADMAP.md` "Scene editing in MkRender, leftovers", "MkRender leftovers" and "Design refresh for the rest of the suite"; engine `docs/TOOL_DESIGN.md` sections 6 and 7; the scene tree, inspector and viewport items of the engine's "Editor usability" list (moved here 2026-11-22, sections 4 and 5; numbers are those of the 2026-11-04 list).

Only work an agent can do without a person is listed here. MkRender's hand checks (the screenshot beside the editor at the same DPI for TOOL_DESIGN section 6 item 7, dragging a `gizmo=radius` handle, dragging, Shift+click adding and Delete removing the points of a `path` object) and the decision whether to publish MkRender as a product of its own are in the engine's `docs/ROADMAP_HUMAN.md` (moved 2026-11-24).

**Suggested order**: RD0 of section 6, then 4 one piece at a time when scenes grow (FuseTag maps), then RD1-RD4.

## 4. Usability items moved from the editor (2026-11-22)

The editor's scene editing left in MkRender step 10, so these items of the engine's "Editor usability" list apply to MkRender's hierarchy, inspector and view. Not scheduled: pick before work starts, and put open design questions in the engine's `docs/DECISIONS.md` first. MkRender has a search with filter words (0.19.0) and a selection history in the hierarchy, a single "Markers and areas" switch, names of the selected objects (all with Alt) in the view, "Select all" and "Select all of this kind"; the rest below is missing (checked in `tool/App.cpp`).

- [ ] **Scene tree**: 19. color tags (in the existing `.view` file), connecting lines and row stripes. 22. favorite objects. 23. hover link between hierarchy rows and the view. Left from done items: select by condition such as `power > 10` (21, deferred, engine `docs/DECISIONS.md`), separators (18), a prefab badge (20; objects keep no prefab link yet).
- [ ] **Inspector**: 10. pinned and multiple inspectors for comparing objects, and remembering which sections are collapsed. Left from done items: tabs in field groups (2), drag and drop and a preview button in asset/event pickers (4), `validate` rules (6).
- [ ] **View**: 30. icons and labels for spawns, cameras and probes, toggled per kind (today one switch for all markers). 31. a small preview window for the selected virtual camera (today "Look through selected camera" goes through a running editor). Left from done items: `gizmo=point` (29; `gizmo=radius` exists).

## 5. What MkRender does not cover (2026-11-22)

By design it stays with the MealKit editor, which MkRender reaches over the live link (checked on Linux with `--editor-play`): playing (solo, from here, multi-player, game code hot reload, sim debug), the look-through and cutscene previews drawn by the running game's camera brain, the feedback, tables and tuning panels, event light previews, and building and exporting.
Not covered yet and not scheduled: viewing the scene through a virtual camera or a cutscene with no editor running (item 31 would cover the camera), and the items of section 4.

## 6. Commercial level (proposed 2026-12-25)

What the scene editor and the renderer still lack next to the Unreal and Unity level editors, from a read of the code. **Only the lines marked "decided" are decided** (engine `docs/DECISIONS.md` 2026-12-25): pick the others before work starts. The rules for every line and the order between the tools are in the engine's `docs/ROADMAP.md` "Suite tools at commercial level"; "row first" means an engine `docs/DECISIONS.md` row decided with the user. Items of section 4 are not repeated.

- [ ] **RD0. Fixes**: an offer to recover after a crash (now a menu item); clicking tests triangles, not bounding boxes.
- [ ] **RD1. The view matches the game**: the project's shadow, ambient occlusion, TAA, reflection, fog and depth of field settings applied in the view (the tool turns on none of them), LODs by distance (the engine makes them at import, the tool draws the full mesh), water, decals, particles and the scatter draw distance.
- [ ] **RD2. Prefab instances** (row first: scene format): a link to the prefab, overrides shown and applied or reverted, nested prefabs and variants. Now a placed prefab is a plain copy.
- [ ] **RD3. Editing**: a field changed on all selected objects at once, copy and paste between scenes, vertex and surface snapping with align to normal, a movable pivot, a measuring tool, replacing the selected objects, layers, top, front and side views beside the 3D view.
- [ ] **RD4. Light**: spot lights with cookies and shadows placed here and exported from Blender (decided; the renderer has them, the tool offers point lights only), a list of every light with its values, post settings per area, a time of day.
- [ ] **RD5. Terrain and foliage**: erosion, holes, stamps, more than 4 layers, terrain LOD in the tool; scatter by slope and height, aligned to the ground, several models per layer; meshes along a `path` for roads and fences.
- [ ] **RD6. Materials and assets**: a material chosen per object, subgraphs, instances with their own parameters, copy, comments and groups in the graph, a material library; import settings per texture and model; folders, tags, rename and delete in the asset browser (references: engine ROADMAP CON2).
- [ ] **RD7. Animation view**: scrubbing, speed and single frames, events and attach points on the clip, a preview of blend spaces and the state table; several skins per model and more than 64 joints. Morph targets are the engine's G20.
- [ ] **RD8. Baking**: the navmesh baked and shown here (engine planned #16), collision shapes made and shown, lightmaps and ambient occlusion (row first: AO is baked in Blender now), each with progress and cancel.
- [ ] **RD9. Blockout** (decided): cylinder, ramp and stairs for testing a level's layout, exported to Blender. No mesh editing and no cut-outs: modeling belongs to Blender (criterion 4).
- [ ] **RD10. Large scenes and teams**: scenes made of sub-scenes, a scene diff and merge that understand objects, a problems list for the whole project, an undo history panel (engine ROADMAP KIT1).
- [ ] **RD11. Measuring and capture**: a time per pass including effects, UI and light culling with a graph, a shader cost view, a RenderDoc capture button, pictures larger than the window, a turntable video.
- [ ] **RD12. Renderer and automation**: recovery from a lost device (now fatal), texture streaming, a temporal upscaler (row first; EASU is in the engine's "Opt-in rendering features", HDR output is G21); scene edits from the command line for scripts and agents (engine ROADMAP MCP2).
- [ ] **RD13. Cutscene timeline** (decided; after the shared timeline, engine ROADMAP KIT2): places the `event <seconds> <reaction>` lines of a `.cutscene` on a time axis against the camera clip: sounds, effects and subtitles. Cameras and animation keys stay in Blender; not a general sequencer.
