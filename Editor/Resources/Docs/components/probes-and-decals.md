# Reflection Probes and Decals

Create both from the Scene Hierarchy's menu, or with **Add Component**. A selected probe or decal shows its box in the viewport.

## Reflection Probe

A probe is a box that reflects, and lights, what is inside it instead of the sky. Use one per room or hall: it gives shiny surfaces the right reflections and stops a closed room from looking washed out by the sky.

1. Add a **Reflection Probe** and place it in the middle of the room. The picture is taken from its centre, so keep the centre out of walls and furniture.
2. Set **Size** so the box matches the walls. Reflections are projected onto that box. The box turns with the entity; its scale is ignored.
3. Press **Bake**, then save the scene. Select several probes to bake them together.

Bake again after you move lights or walls. A bake writes `Assets/Probes/<id>.hdr`, which is exported with the game.

| Setting | What it does |
|---|---|
| **Size** | The box, in metres |
| **Blend Distance** | How far inside the box the probe fades in |
| **Intensity** | Brightness of the probe's light |

Where boxes overlap, the smaller one wins. The 8 probes nearest the camera are used. Ray-traced reflections and the path tracer do not use probes.

## Decal

A decal projects a material onto the surfaces inside its box, along the entity's -Z: stains, signs, road markings, cracks.

1. Add a **Decal** and give it a **Material**. The material's colour texture alpha (and opacity) decides where it shows.
2. Point it at a surface. A new decal from the menu faces down.
3. Set **Size**: width, height and depth of the projection.

| Setting | What it does |
|---|---|
| **Opacity** | Fades the whole decal |
| **Normal Strength** | How much of the material's normal map is applied |
| **Affect Surface** | Also replace roughness and metalness |
| **Angle Limit** | Surfaces turned further away than this are left alone |
| **Sort Order** | Higher draws on top |

Decals show on opaque surfaces, not on transparent ones or in the path tracer. A scene can show 128 of them.
