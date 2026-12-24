# Examples

The maintained showcases are FeatureGame, IslandGame, and SponzaGI. Build the launchers
from the repository root, then run them from this directory so `Resource/` and
project paths resolve correctly.

```bash
cmake -S engine -B build
cmake --build build --target fury furye furye-cli -j2
cd examples
```

## FeatureGame

```bash
./fury FeatureGame.lua hdr=0
./fury FeatureGame.lua hdr=1
```

FeatureGame loads `Projects/city/city.bin`: the merged Kenney city on an
island, mini and cube-human skeletal animation, node-animated cube pets,
fire and smoke particles, directional CSM and shadowed street lights, PBR,
and a small RmlUi overlay. Both HDR modes use the same scene and camera. The
`FEATUREGAME_HDR=0|1` environment variable is an alternative to the argument.

Rebuild the scene from canonical sources with:

```bash
./fury merge Projects/city/city.merge.json Projects/city/city_static.bin
./fury exec Projects/city/city_static.bin Projects/city/setup_city_scene.lua
```

## IslandGame

```bash
./fury IslandGame.lua
```

IslandGame loads `Projects/ocean/ocean_island.bin`: island terrain and
collision, PalmTree2 vegetation, infinite ocean, sky, and a beach spawn. It
provides the main menu, options, pause menu, HUD, and first-person player.
Settings normally persist to `Projects/ocean/game_settings.cfg`; automation
sets `FURY_GAME_SETTINGS` to an isolated path instead.

Rebuild the island chain with:

```bash
./fury exec Projects/ocean/ocean_base.bin Projects/ocean/setup_ocean_island.lua
./fury Projects/ocean/populate_island_grass.lua /tmp/ocean_island_grass.bin
cp /tmp/ocean_island_grass.bin Projects/ocean/ocean_island.bin
./fury exec Projects/ocean/ocean_island.bin Projects/ocean/setup_ocean_island_trees.lua
```

`Projects/ocean/populate_island_grass.lua` writes the intermediate grass scene
promoted by the rebuild chain; it never overwrites its input directly.

## SponzaGI

```bash
./fury Projects/sponza_gi/SponzaGI.lua open on noon --rhi=metal
```

SponzaGI loads `Projects/sponza_gi/sponza_gi.bin` and its baked adaptive probe
volume for diffuse GI and sky occlusion on the canonical Sponza architecture.
It provides open, covered, seam, thin-wall, and static/dynamic receiver cameras,
plus probe on/off and noon/sunset scenarios. See `Projects/sponza_gi/README.md`
for scene generation, headless bake, captures, memory statistics, and packaging.

## City

```bash
./fury merge Projects/city/city.merge.json Projects/city/city_static.bin
./fury exec Projects/city/city_static.bin Projects/city/setup_city_scene.lua
./fury Projects/city/city.bin
```

City is a self-contained showcase assembled from Kenney CC0 modular kits
(city-kit roads, commercial, and industrial, mini characters, and cube pets).
The first command bakes the manifest into `city_static.bin`: one merged
static mesh per group (Roads, Pavement, BuildingsCommercial,
BuildingsIndustrial, StreetProps), with materials shared across groups,
textures copied next to the output, and cluster LOD payloads written for
every merged mesh. The second command assembles the showcase scene
`city.bin` on top of it: splat-mapped island terrain with an infinite
ocean, a static 08:00 SkyAtmosphere with clouds and a shadowed sun, nine
shadowed street point lights, a factory smoke plume, two mini skinned
humans, a 45-joint cube human driven by separately imported animation
files, and node-animated cube pets, all with idle defaults.

Regenerate the merge manifest, island heightfield, and splat textures
from kit sources with, from the repository root:

```bash
python examples/Projects/city/generate_city_assets.py --kits /path/to/kits
```

`--kits` only needs the downloaded Kenney kit folders when refreshing
the committed `Parts/` copies. `fury merge` is documented in
`docs/CLI.md`.

## Editor and retained samples

- `./furye Editor.lua` opens the editor; `./fury Player.lua` is the generic
  player launcher used by play mode.
- `Projects/city/` owns the merged city, its source parts, character rigs,
  island terrain, and smoke particle fragment.
- `Projects/ocean/ocean_base.bin`, `ocean_infinite.bin`, and `ocean_lake.bin`
  retain the smaller ocean authoring stages.
- `Projects/samples/` contains the canonical tank, glass, and Sponza source
  assets. Do not duplicate these models into consuming projects.
- `GenLod.lua` attaches generated LOD chains to a loaded scene and optionally
  saves a new scene.

Shared RmlUi styling and fonts live under `Resource/Ui/`; vegetation, ocean,
pipeline, shader, and other engine resources remain under `Resource/`. Shared
scene references use the `Engine/` prefix so saving a project does not copy
those assets into the project directory.

See `tests/README.md` for headless, editor UI, and deterministic rendering
checks for both showcases.
