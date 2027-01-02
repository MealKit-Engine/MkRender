# Sample level

A small level made in MkRender from an empty scene, without editing a text file: painted and raised terrain, three models (one is an
animated character with idle, run and wave clips), lights and sky, a cutscene, a material instance and a navigation mesh. The models
are the MealKit samples.

Open it with `MkRender --project samples/level samples/level/assets/scenes/level.scene`.

The navigation mesh was baked with [View] > Bake navmesh, from the scene alone. The ground layers paint white because the layer
materials (from hero.glb) have no color textures.
