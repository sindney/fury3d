# City

Island city feature showcase built from Kenney CC0 kits. Kit source parts,
animations, textures, terrain, merged meshes, and particle assets live in this
directory. The scene also reuses the shared engine ocean, grass, and palm assets.
No original Kenney download is needed.

## Run

From `examples/`:

```bash
./fury FeatureGame.lua
./fury Player.lua Projects/city/city.bin
```

`FeatureGame` uses the city's `MainCamera` and the HDR overlay. `Player.lua`
provides the generic free-fly fallback.

## Rebuild

From `examples/`:

```bash
./fury merge Projects/city/city.merge.json Projects/city/city_static.bin
./fury exec Projects/city/city_static.bin Projects/city/setup_city_scene.lua
```

The merge command produces five static groups: `Roads`, `Pavement`,
`BuildingsCommercial`, `BuildingsIndustrial`, and `StreetProps`. The setup
script adds the island, infinite ocean, static 08:00 sky and clouds, shadowed
sun and street lights, factory smoke, instanced grass and palms, and animated
characters, then writes `city.bin` and `city.config.json`.

To regenerate the merge manifest and terrain from the copied parts:

```bash
python examples/Projects/city/generate_city_assets.py
```

Run that command from the repository root. Add `--kits /path/to/kits` only when
refreshing the files under `Parts/` from a Kenney download.

The factory smoke fragment can be rebuilt from the committed particle donor:

```bash
./fury exec Projects/city/Campfire.bin Projects/city/setup_city_smoke.lua
```

## Contents

- `city.merge.json`: 117 placed modular parts for the shared static merger.
- `city_static.bin`: merged roads, pavement, buildings, and street props.
- `city.bin`: complete showcase scene.
- `Parts/`: kit models and animation clips used by the scene and layout tests.
- `Terrain/`: organic coastline, varied beaches, flat city site, splat map, and layer textures.
- `city_terrain.py`: deterministic terrain and beach/splat generator.
- `FactorySmoke.bin`, `setup_city_smoke.lua`, `FactorySmoke.png`: industrial particle demonstration with lifetime alpha fade.
- `Campfire.bin`: source particle donor used only when rebuilding `FactorySmoke.bin`.
- `city_grass.lua`, `city_trees.lua`: deterministic instanced grass and palm scatter on the island outskirts.
- `ui/`: FeatureGame overlay.
- `Parts/LICENSES/`: CC0 license notices for all source kits.

Characters are `MiniMaleA`, `MiniFemaleB`, `CubeHuman`, `CubeDog`, and `CubeCat`.
The mini humans and cube human are skinned; the cube pets use node animation.
Every character has an Animator with its idle clip bound and playing in the saved
scene. The cube human also registers `walk` and `run` alongside `idle`.
