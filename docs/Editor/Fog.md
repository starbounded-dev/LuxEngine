# Volumetric fog and weather

Turn it on per scene in the **Renderer** panel, card **Volumetric Fog**. It replaces the simple height fog.
Raster and ray-traced rendering only: the path tracer does not draw it, and it needs a perspective camera.

## Scene settings

| Setting | What it does |
|---|---|
| Density, Height Falloff, Reference Height | The height fog. Falloff 0 gives the same fog at every height |
| Albedo, Anisotropy, Back Scatter | The colour of the fog and how much it glows around the sun |
| Distance, Far Distance | Up to Distance the fog is a 160x88x64 grid; behind it a half-resolution march |
| Sun Shadows, Local Lights | Sun shafts, and point and spot lights in the fog |
| Noise Strength, Noise Scale, Wind | Moving variation in the density |
| Map Density and other "Fog Map" settings | Patches of ground mist, following the terrain if wanted |
| Rain Density, Rain Height | Fog under clouds |
| Terrain Shadows | Hills shade the fog |
| Sky Occlusion | Hills hide part of the sky light from the ground and the fog |
| Aerial Perspective | Distant geometry fades into the sky. 1 is real distances, 0 is off |
| Rainbow | A rainbow opposite the sun, as strong as the fog in front of it |
| Smoothing | How much of the last frame is kept. Lower it if fog trails behind moving lights |

## Components

- **Fog Volume**: a box or ball of extra fog (smoke, steam, a misty hollow). Additive, or replacing what is
  there to clear an interior. Up to 32 per scene.
- **Lightning**: strikes at random moments and lights the fog, the clouds and the scene. No shadows. **Bolt Length**
  draws a forked bolt below the entity while it strikes (needs volumetric fog).

**Night sky**, on the Sky Light: **Stars** (brightness) and **Moon Size** (degrees; the moon sits where the first
directional light comes from, so make that light weak and blue). Both are behind the clouds and light nothing.

Reflections of the sky show the height fog. Hills come from the Terrain component; terrain is taken as unrotated.

## Limits

No fog in the path tracer or ray-traced reflections; transparent objects and particles use only the near grid;
the fog map and placed volumes do not show in reflections; sky occlusion is a single map, not the light probes
of the Red Dead Redemption 2 talk it follows.

## Test scenes

`python tests/rendering/make_fog_project.py` writes a small project with one scene per feature.

`python tests/rendering/make_showcase_project.py` writes `bin/LuxShowcase`, a mountain valley that puts the
clouds, fog, lights and particles together (scenes `Valley`, `Valley_Rainbow`, `Valley_Night`, `Valley_Storm`).
It downloads about 120 MB of CC0 models and textures from Poly Haven once; the credits are written next to them.
