# LuxPhoto credits

The generator writes a local test project to `bin/LuxPhoto`. Generated assets and captures stay out of Git.

## Surface textures

These [ambientCG assets are CC0 1.0](https://docs.ambientcg.com/license/). LuxPhoto reuses the 1K JPG files under `Editor/LuxSampleProject/Assets/Textures`.

- [Bricks097](https://ambientcg.com/a/Bricks097) supplies the paving, brick and wet ground.
- [Carpet016](https://ambientcg.com/a/Carpet016) supplies the woven swatches and rug.
- [Metal049A](https://ambientcg.com/a/Metal049A) supplies iron fittings.
- [Plaster001](https://ambientcg.com/a/Plaster001) supplies the stucco walls.
- [WoodFloor043](https://ambientcg.com/a/WoodFloor043) supplies the wooden floor and trim.

## Models

The following glTF models and their accompanying maps use the [Poly Haven CC0 licence](https://polyhaven.com/license).
The generator downloads each model at 1K and caches the inputs under `bin/photo-inputs`.

- [Fern 02](https://polyhaven.com/a/fern_02) by Rob Tuytel and Rico Cilliers. The generator combines the alpha and colour maps and splits the four clumps.
- [Mid Century Lounge Chair](https://polyhaven.com/a/mid_century_lounge_chair) by Kuutti Siitonen.
- [Modern Coffee Table 01](https://polyhaven.com/a/modern_coffee_table_01) by Amin.
- [Marble Bust 01](https://polyhaven.com/a/marble_bust_01) by Rico Cilliers. The close-up applies a skin material to the sculpture to test subsurface shading. It has no scanned skin textures.
- [Outdoor Table Chair Set 01](https://polyhaven.com/a/outdoor_table_chair_set_01) by James Ray Cock.
- [Street Lamp 01](https://polyhaven.com/a/street_lamp_01) by Josh Dean. The night scene replaces the bulb material.
- [Planter Pot Clay](https://polyhaven.com/a/planter_pot_clay) by Amal Kumar.

LuxPhoto also uses LuxEngine's cube, cylinder, sphere, cone and torus from `Editor/LuxSampleProject/Assets/Meshes/Source/Default`. The remaining geometry, lighting and swatches are defined in `tests/rendering/make_photo_project.py` under the repository's Apache 2.0 licence.

## Reference photographs

These [CC0 photographs from Poly Haven](https://polyhaven.com/license) are visual references only. The review uses the tone-mapped panoramas. The test scenes do not use them for lighting or backgrounds.

| View | Photograph | Credit |
| --- | --- | --- |
| Interior | [Brown Photostudio 02](https://polyhaven.com/a/brown_photostudio_02) | Sergej Majboroda |
| Noon | [Quadrangle Sunny](https://polyhaven.com/a/quadrangle_sunny) | Savva Zakharov |
| Sunset | [Joburg Central Sunset](https://polyhaven.com/a/sunset_jhbcentral) | Dimitrios Savva, photography, and Greg Zaal, processing |
| Overcast | [Urban Courtyard 02](https://polyhaven.com/a/urban_courtyard_02) | Sergej Majboroda |
| Night | [Hansaplatz](https://polyhaven.com/a/hansaplatz) | Greg Zaal |
| Materials | [Artist Workshop](https://polyhaven.com/a/artist_workshop) | Oliksiy Yakovlyev |
| Foliage | [Forest Slope](https://polyhaven.com/a/forest_slope) | Andreas Mischok |
| LongView | [Versveldpas](https://polyhaven.com/a/versveldpas) | Greg Zaal |
