# Sunlight and surface reflections

## Set up daylight

1. Add a **Directional Light** and a **Sky Light**. On the Sky Light, enable **Dynamic Sky**, **Sun Follows Light** and **Atmospheric Sunlight**. The switch is saved in the scene. Scenes made before the switch was added keep their original lighting.
2. Start with a white Directional Light, colour temperature off, **Sun Size (degrees)** at 0.53, sky **Intensity** at 1 and **Turbidity** at 2. The light's intensity now describes the sunlight above the atmosphere. For the engine's unitless clear-sky reference, start at 16.76. For lux, use the corresponding physical exposure on the camera. Keep exposure fixed when comparing times of day.
3. Turn the directional light. As the sun approaches the horizon, the direct beam weakens and loses more blue than red. Higher turbidity increases the loss. The sky and indirect lighting follow the source intensity. The sky control remains a multiplier. A hand-painted orange light adds another tint.
4. Turn on **Cast Shadows** and **Soft Shadows**. With PCSS, a caster near a surface has a tighter shadow than a distant caster. Full ray-traced sun shadows use half **Sun Size** as their angular radius when linked. The separate ray-tracing radius applies when unlinked. The angular size also widens glossy highlights. A diameter of zero hides the disc and gives a directional point source.

An HDR environment map, a manually positioned sky sun, a positive **Moon Size** or a missing directional light disables the link. Turn off **Atmospheric Sunlight** for an independently lit sky, for existing weather scripts that already colour the sun, or for the artistic night glow. The physical mode removes that glow so the sun's power cannot brighten the night. Stars and the moon have their own controls.

## Check a material

Flatten a sphere along one axis. Move around it to check that the highlight follows the new surface. With **Metallic** at 0 and **Specular** at 0.5, the smooth surface reflects about 4% at normal incidence. The environment lookup already accounts for increasing reflection at grazing angles. Raise **Roughness** to broaden the reflection. A local reflection probe can supply objects outside the screen.

See the [test results and limitations](../PHOTOREALISM_PROGRESS.md) for the numerical checks.

## Visibility MSAA

In **Scene Renderer → Screen-Space Effects → Visibility MSAA**, try **2×** for jagged opaque silhouettes. Use **4×** or, where the graphics card has it, **8×** for finer coverage or **Off** to save a depth pass and memory. The project saves this setting. Older projects default to Off. Unsupported counts fall back to the next lower supported setting.

The GPU samples depth at multiple positions and shades once per pixel. The resolve blends nearby colours at matching depths before optional SMAA. A wire too thin to shade a single pixel can still disappear. This mode does not independently sample transparency, cutout texture detail or specular highlights. At 1080p the additional depth data takes about 15.8 MiB at 2× or 31.6 MiB at 4× before driver overhead.
