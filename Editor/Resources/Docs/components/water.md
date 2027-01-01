# Water

Add a **Water** component to an entity. The surface sits at the entity's height and needs no mesh. Water is drawn
in raster and with ray-traced reflections; the path tracer does not draw it, and it needs a perspective camera.

## Shapes

- **Rectangle** and **Ellipse**: Size in metres along the entity's x and z. Rotate the entity to turn them.
- **River**: give the water entity child entities and move them. The river runs through them in order, follows
  their heights and flows towards the last child. A point's X scale widens or narrows the river there. Up to 32 water bodies and 96 lakes and river stretches are drawn.

## Body settings

| Setting | What it does |
|---|---|
| Deep Colour, Clarity | The colour of deep water, and how far down you can see |
| Wave Height, Wave Length, Wave Speed, Wind Direction | The waves |
| Roughness | From mirror to dull |
| Shore Foam, Crest Foam | Foam in shallow water; whitecaps and rapids |
| Caustics | Light patterns on the bed |
| Buoyancy, Density, Drag | Dynamic rigid bodies float, are slowed, are carried by a river and leave rings |

A body floats when its mass is less than Density times its volume (1000 kg per cubic metre by default).

## Quality

**Renderer** panel, card **Water**, saved per scene: March Steps, Reflection Steps, Ray Traced Reflections (used
while ray-traced reflections are on) and Water Light Shafts. In Play and Debug or Release players, F6 has a
**Water** tab with the same settings and the body settings.

## C#

```csharp
var water = entity.GetComponent<WaterComponent>();
water.WaveHeight = 0.6f;
if (WaterComponent.TryGetSurface(position, out float height, out Vector3 normal, out Vector3 flow)) { }
```

## Limits

No waterfalls, splash particles or breaking surf. The character controller ignores water. Transparent meshes and
particles below the surface are hidden by it.
