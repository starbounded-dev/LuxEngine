# Volumetric Clouds

A cloud you can place, fly around and fly through. Create one from the Scene Hierarchy's menu (**Cloud**) or with **Add Component → Volumetric Cloud**. The entity's transform places, turns and scales it. A selected cloud shows its bounds and ellipsoids in the viewport.

The sun is the scene's first directional light.

## Settings

Start from a **Preset** (Fair Weather, Towering, Stratocumulus, Wisp, Storm), then adjust. A preset keeps the seed and wind.

| Setting | What it does |
|---|---|
| **Seed** | The same seed and shape settings always give the same cloud |
| **Ellipsoids** | How many soft balls build the shape (up to 64). Fewer is faster |
| **Extents** | Half size of the bounds, in metres |
| **Fluid Simulation** | Grows the shape with a Navier-Stokes simulation: warm, moist air rises from the ellipsoids, condenses and curls into billows. It runs once after an edit, over a few seconds at most, then stays still. Off by default |
| **Growth**, **Turbulence** | How long the simulated cloud grows, and how strong its small whirls are |
| **Drop Core** | Drops balls near the centre to march faster |
| **Softness** | How far each ball fades at its edge |
| **Erosion** | How much noise eats into the shape |
| **Noise Scale** | Size of the noise pattern, in metres |
| **Wind** | Moves the noise, in metres per second. The entity stays put |
| **Density Scale** | Makes the whole cloud thicker or thinner |
| **Scattering** | Colour and strength per metre of the light the cloud redirects. This makes it white |
| **Absorption** | Light the cloud keeps. Near zero for clouds, higher for dark storm clouds |
| **Anisotropy** | Positive values give a bright rim when you look toward the sun |
| **Shadow Density** | Raster only. 1 matches the path tracer; lower values brighten the inside |

## Environment clouds

Clouds across the whole sky. Every scene has one **Environment Clouds** entity; it cannot be deleted or duplicated, and its clouds start off. Turn them on with a preset (Clear, Fair-weather Cumulus, Overcast, Storm) or the **Enabled** box, in the inspector or **Cloud Debug → Sky Layer**.

There are three layers, **Low**, **Middle** and **High**, each with its own switch and settings.

| Setting | What it does |
|---|---|
| **Base Altitude**, **Thickness** | Where the layer sits, in metres |
| **Coverage Min / Max** | How much of the sky the layer covers |
| **Cloud Type** | 0 is flat, 1 is tall |
| **Noise Scale**, **Detail Scale**, **Erosion** | Size and strength of the billows |
| **Stretch** | Above 1 draws streaks along the wind, as in cirrus |
| **Wind** | Drift, in metres per second |
| **Weather Scale** (whole sky) | Size of the patches of more and less cloud |
| **Seed** (whole sky) | Variation |

## From a script

`VolumetricCloudComponent` and `CloudLayerComponent` expose the settings above; changes show at once and are not saved to the scene.

```cs
var sky = Entity.Find("Environment Clouds")?.GetComponent<CloudLayerComponent>();
if (sky != null)
{
    var low = sky.Layer(CloudHeight.Low);
    low.CoverageMax = 0.9f;
}
```

## Quality and debugging

The **Atmosphere** category in the Scene Renderer's quality settings sets the march steps, multiple-scattering octaves, sunlight cache size and path tracer scatter limit. **View → Cloud Debug** shows debug views, march settings and the GPU time.

## Limits

Up to 16 clouds are drawn. Orthographic cameras and VR do not draw them. Raster reflections and refraction do not show them; the path tracer does. Clouds shadow both solid and glass surfaces from the sun. Height fog uses the distance of what is behind a cloud, so a cloud inside thick fog is fogged too much or too little.
