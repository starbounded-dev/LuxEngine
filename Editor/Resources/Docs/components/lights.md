# Lights

Create lights from **Create 3D → Lights** in the Scene Hierarchy's menu. Every light has a colour (**Radiance**, or **Use Color Temperature** with a **Temperature (K)**), an **Intensity**, and a header checkbox that switches it off, shadows included.

| Light | What it is | Shape and range |
|---|---|---|
| **Directional Light** | The sun: parallel light from one direction | Follows the entity's rotation; reaches everywhere |
| **Point Light** | A bulb shining in every direction | **Radius**: the light fades to nothing there |
| **Spot Light** | A cone, like a torch | **Angle** and **Range**; points along the entity's -Z |
| **Area Light** | A light with a surface: rectangle, disk, sphere or tube | Soft, realistic highlights; **Range** limits its reach |
| **Sky Light** | Light and reflections from the sky | A generated sky (**Dynamic Sky**) or an HDR environment map; **Rotation** turns it |

Start a scene with a Directional Light and a Sky Light; most outdoor scenes need nothing else.

## Sky

A Sky Light starts with **Dynamic Sky** on: a physical clear sky with a sun disc. With **Sun Follows Light**, the sun sits where the scene's first Directional Light comes from, so turning that light changes the time of day. Turn it off to set the sun's angles on the Sky Light. **Turbidity** is the haze: 2 is a clear day, 10 is thick.

## Units

**Intensity** can be a plain multiplier (**Unitless**) or a physical unit: **Lux** for the sun, **Lumens** or **Candela** for point, spot and area lights. Physical units make lights from real-world references look right next to each other.

## Atmospheric Sunlight

Enable **Atmospheric Sunlight** under **Dynamic Sky** with **Sun Follows Light** on. The first Directional Light supplies sunlight above the atmosphere. A low sun warms and dims automatically. Start with white radiance, **Sun Size (degrees)** at 0.53, **Turbidity** at 2 and Sky Light **Intensity** at 1. For unitless lighting, 16.76 on the sun gives the reference sky brightness. For lux, set the camera exposure accordingly.

The sky intensity scales scattered lighting. Use a neutral light to avoid tinting sunset twice. The link turns off with a manual sky direction, an environment map or a moon. Existing scenes keep independent lighting. C# can set `SkyLightComponent.AtmosphericSunlight`.

## Shadows

- **Cast Shadows** turns a light's shadows on. Directional lights cast shadows by default; spot, area and point lights cost more, so turn them on where they matter.
- **Soft Shadows** blurs the shadow edge, more the farther it is from what casts it, as real shadows do. The amount comes from **Sun Size (degrees)** on a Directional Light (the real sun is about 0.5) and **Light Size** on other lights.
- **Shadow Distance** limits how far from the camera a directional light's shadows reach; shorter is sharper.

Overall shadow quality (cascades, filtering, resolution) is set in the **Shadows** section of the **Scene Renderer** panel.
