# TerrainComponent

`public class TerrainComponent : Component`

The ground: a heightmap, sculpted in the editor or generated from a seed.

## Methods

```
public void AddTrack(float x, float z, float yaw, bool tyre)
```

Leaves a footprint, or a piece of tyre track, on the generated world. Marks are not saved with the scene: keep them in a save game and add them again after `Generate`.

```
public bool CutTree(float x, float z)
```

Fells the generated tree nearest the point, within 4 m. False if none stands there.

```
public void Generate(uint seed, uint resolution = 2049, float size = 10000f, float heightScale = 1f, float terrace = 0f)
```

Replaces this terrain with the world of `seed`. The same seed gives the same world. Takes several seconds unless [`TerrainComponent.Prepare`](TerrainComponent) said the world is ready. A terrain saved in the project is left as it is.

- `seed`: Which world.
- `resolution`: Height samples along one side, 64 n + 1, at most 2049.
- `size`: Metres along one side.
- `heightScale`: 1 for real heights; smaller for a model such as a map.
- `terrace`: Rounds heights to steps this tall, in metres; 0 leaves them smooth.

```
public float GetHeight(float x, float z)
```

The height of the ground at a world position. The terrain may be moved, not turned or scaled.

```
public bool Prepare(uint seed)
```

Starts making the seed's world in the background and says whether it is ready. Call it every frame until it is, then [`TerrainComponent.Generate`](TerrainComponent), so the game does not freeze meanwhile.

```
public bool SetLayer(uint index, string albedoPath, string normalPath, Vector3 tint, float tileSize = 8f)
```

Textures one of the four ground layers of a generated terrain: 0 grass, 1 rock, 2 lake, 3 snow. Paths are under Assets and `tint` multiplies the colour. Returns false, changing nothing, when the albedo file is not there.

```
public bool TryGetCave(uint seed, uint cave, ref Vector3 mouth, ref Vector3 direction)
```

The mouth of the seed's cave and the direction into it. For a terrain at the origin.

```
public bool TryGetCaveFloor(float x, float z, ref float floor)
```

The floor of the cave passage at a world position, if one runs under it.

```
public bool TryGetLake(uint seed, uint index, ref Vector3 centre, ref Vector2 size)
```

One of the five biggest lakes of a seed's world, largest first, for a water body over it: the centre of its rectangle at the surface height, and its size. For a terrain at the origin. False past the last lake.

```
public bool TryGetRiverPoint(uint seed, uint river, uint index, ref Vector3 point)
```

A point of one of the seed's rivers, from its source down, y at the water's surface: the child points of a river water body, 18 wide. For a terrain at the origin. False past the last point or river.

```
public bool TryGetRoadPoint(uint seed, uint road, float fraction, ref Vector3 point, ref Vector3 direction)
```

A point a fraction (0 to 1) of the way along the seed's road, and the direction it runs there. The first roads are highways. For a terrain at the origin. False past the last road.

[All types](index)
