# Sample level

A small level made in MkRender from an empty scene, without editing a text file: painted and raised terrain, three models (one is a
skinned character; its file has no animation clips), lights and sky, a cutscene and a material instance. The models are the MealKit samples.

Open it with `MkRender --project samples/level samples/level/assets/scenes/level.scene`.

Not in it: a navigation mesh, which is baked by a built game, not by MkRender. The ground layers paint white because the layer
materials (from hero.glb) have no color textures.
