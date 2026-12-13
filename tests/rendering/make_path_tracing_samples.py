#!/usr/bin/env python3
"""Regenerate the five authored path-tracing examples in LuxSampleProject."""

import math

import make_rt_scenes as fixtures


GI = "Materials/GI/"
FEATURES = "Materials/RenderFeatures/"
WHITE = GI + "GI_White.lmat"
DARK = FEATURES + "RF_Stand.lmat"
DOWN = (-math.pi / 2, 0, 0)


def vector(values):
    return "[" + ", ".join(f"{value:.6g}" for value in values) + "]"


def mesh(tag, pos, scale, material=WHITE, *, shape="Cube", rotation=(0, 0, 0)):
    return fixtures.entity(tag, pos, scale, rotation, body=f"""    StaticMeshComponent:
      AssetID: Meshes/Source/Default/{shape}.gltf
      MaterialTable:
        0: {material}
      Visible: true
""")


def camera(pos, pitch, *, ortho_size=None):
    return fixtures.entity("Sample Camera", pos, rot=(pitch, 0, 0), body=f"""    CameraComponent:
      Camera:
        ProjectionType: {1 if ortho_size else 0}
        PerspectiveFOV: 45
        PerspectiveNear: 0.1
        PerspectiveFar: 120
        OrthographicSize: {ortho_size or 10}
        OrthographicNear: 0.1
        OrthographicFar: 120
      Primary: true
      FixedAspectRatio: false
""")


def sky(environment, intensity):
    return fixtures.entity("Sky", (0, 0, 0), body=f"""    SkyLightComponent:
      EnvironmentMap: Environment/{environment}.hdr
      Intensity: {intensity}
      Lod: 0
      DynamicSky: false
""")


def body(dynamic, *, velocity=(0, 0, 0), sphere=False):
    # Collider dimensions are local. The scene transform supplies the rendered scale.
    collider = "SphereColliderComponent:\n      Radius: 0.5" if sphere else "BoxColliderComponent:\n      HalfSize: [0.5, 0.5, 0.5]"
    return f"""    RigidBodyComponent:
      BodyType: {1 if dynamic else 0}
      LayerID: 0
      Mass: 1
      InitialLinearVelocity: {vector(velocity)}
      CollisionDetection: {1 if dynamic else 0}
    {collider}
      Offset: [0, 0, 0]
      Density: 1
      Friction: 0.45
      Restitution: 0.55
"""


def bounce_studio():
    return [
        camera((0, 2.65, 11.0), -0.07),
        fixtures.nosky(),
        mesh("White bounce floor", (0, -0.06, 0), (10.4, 0.12, 10)),
        mesh("White bounce ceiling", (0, 4.62, 0), (10.4, 0.12, 10)),
        mesh("White back wall", (0, 2.3, -5), (10.4, 4.6, 0.12)),
        mesh("Red wall", (-5.15, 2.3, 0), (0.12, 4.6, 10), GI + "GI_Red.lmat"),
        mesh("Green wall", (5.15, 2.3, 0), (0.12, 4.6, 10), GI + "GI_Green.lmat"),
        mesh("Shadow baffle", (0.4, 3.4, -1.2), (0.25, 2.4, 4.25)),
        mesh("Neutral sphere for color bleed", (-2.5, 1.22, 0.2), (1.85, 1.85, 1.85), shape="Sphere"),
        mesh("Sphere plinth", (-2.5, 0.15, 0.2), (1.9, 0.3, 1.9), DARK, shape="Cylinder"),
        mesh("Clear-coated block", (1.85, 0.65, 0.1), (1.45, 1.3, 1.45), GI + "GI_Coat.lmat", rotation=(0, 0.35, 0)),
        mesh("Brushed metal sphere", (3.3, 0.66, -2.2), (1.32, 1.32, 1.32), GI + "GI_Brushed.lmat", shape="Sphere"),
        mesh("Cloth bench", (-0.8, 0.29, -3.4), (3.3, 0.58, 0.9), GI + "GI_Cloth.lmat"),
        mesh("Warm mesh emitter", (3, 3.35, -4.85), (2.6, 0.14, 0.12), GI + "GI_ReflectionEmitter.lmat"),
        fixtures.area("Large ceiling softbox", (-2.3, 4.49, -0.6), DOWN, 0, 13, width=2.8, height=2.1),
        fixtures.area("Small disk fill", (3, 4.45, 0.5), DOWN, 1, 5),
    ]


def optical_gallery():
    entities = [
        camera((0, 4.55, 10.0), -0.30, ortho_size=5.8),
        sky("venice_dawn_1_4k", 0.45),
        mesh("Satin reflection floor", (0, -0.08, 0), (13.0, 0.16, 10.0), FEATURES + "RF_Strip_Rough30.lmat"),
        mesh("White optical target", (0, 1.85, -3.2), (9.3, 3.7, 0.2)),
        fixtures.area("Window softbox", (-1.0, 5.25, 2.0), DOWN, 0, 11, width=4.0, height=1.6),
        fixtures.area("Rim strip", (2.1, 4.15, -1.0), DOWN, 0, 6, width=1.3, height=0.4),
    ]
    for i in range(15):
        entities.append(mesh(f"Target vertical {i + 1:02}", ((i - 7) * 0.6, 1.85, -3.085), (0.065, 3.65, 0.03), DARK))
    for i in range(5):
        entities.append(mesh(f"Target horizontal {i + 1:02}", (0, 0.45 + i * 0.7, -3.045), (9.2, 0.065, 0.03), DARK))

    exhibits = (
        ("Chrome sphere", "Sphere", -3.05, "RF_Chrome"),
        ("Clear solid glass", "Sphere", -1.03, "RF_GlassBall_Clear"),
        ("Frosted solid glass", "Sphere", 1.03, "RF_GlassBall_Frosted"),
        ("Absorbing glass block", "Cube", 3.05, "RF_Glass_Tinted"),
    )
    for name, shape, x, material in exhibits:
        rotation = (0, 0.30, 0) if shape == "Cube" else (0, 0, 0)
        entities.extend((
            mesh(f"{name} plinth", (x, 0.38, 0.4), (1.56, 0.76, 1.45), DARK),
            mesh(name, (x, 1.46, 0.4), (1.4, 1.4, 1.4), FEATURES + material + ".lmat", shape=shape, rotation=rotation),
        ))
    return entities


FOG = """  HeightFog:
    Enabled: true
    Density: 0.08
    ReferenceHeight: 0
    HeightFalloff: 0.24
    StartDistance: 3
    MaxDistance: 45
    Colour: [0.18, 0.28, 0.42]
"""


def fog_arcade():
    entities = [
        camera((0, 2.7, 9.2), -0.07),
        sky("pink_sunrise_4k", 0.55),
        mesh("Arcade floor", (0, -0.13, -13.0), (10.6, 0.26, 53.0), FEATURES + "RF_Ground.lmat"),
        fixtures.entity("Low sun", (0, 0, 0), rot=(-0.45, -0.65, 0), body="""    DirectionalLightComponent:
      Intensity: 2.1
      Radiance: [1, 0.72, 0.48]
      Unit: 0
      CastShadows: true
      SoftShadows: true
      LightSize: 0.4
      ShadowAmount: 1
      ShadowDistance: 75
"""),
    ]

    for i, z in enumerate((1.0, -5.0, -11.0, -17.0, -23.0, -29.0)):
        for side in (-1, 1):
            label = "left" if side < 0 else "right"
            entities.extend((
                mesh(f"Bay {i + 1} {label} pier", (side * 3.6, 2.2, z), (0.7, 4.4, 0.75)),
                mesh(f"Bay {i + 1} {label} base", (side * 3.6, 0.24, z), (1.0, 0.48, 1.08), DARK),
                mesh(f"Bay {i + 1} {label} marker", (side * 3.1, 1.9, z), (0.08, 0.35, 0.35), GI + "GI_ReflectionEmitter.lmat"),
            ))
        entities.append(mesh(f"Bay {i + 1} lintel", (0, 4.28, z), (7.8, 0.52, 0.8)))
        entities.append(mesh(f"Bay {i + 1} distance tile", (0, 0.015, z), (7.3, 0.03, 0.2), WHITE))
    return entities


def kinetic_light_grid():
    entities = [camera((0, 5.2, 11.0), -0.36), fixtures.nosky()]
    surfaces = ("RF_Chrome", "RF_Satin", "RF_Strip_Rough30", "RF_Wall")
    for row in range(3):
        for col in range(4):
            sphere = (row + col) % 2 == 0
            diameter = 0.82 - row * 0.06
            height = 0.75 + (row + 1) * 0.55 + 0.3 * (col % 3)
            name = f"Drop {row * 4 + col + 1:02}"
            entities.append(mesh(name, ((col - 1.5) * 2.0, height, 2.3 - row * 2.4), (diameter,) * 3,
                                 FEATURES + surfaces[col] + ".lmat", shape="Sphere" if sphere else "Cube")
                            + body(True, velocity=(0.25 * (col - 1.5), 0, 0.12 * (row - 1)), sphere=sphere))

    entities.extend((
        mesh("Physics floor", (0, -0.12, 0), (12, 0.24, 12), FEATURES + "RF_Strip_Rough30.lmat") + body(False),
        mesh("Far stage wall", (0, 1.8, -5.0), (11.3, 3.6, 0.24), DARK),
        mesh("Warm stage strip", (-2.55, 2.9, -4.85), (4.9, 0.075, 0.035), GI + "GI_ReflectionEmitter.lmat"),
        mesh("Cool stage strip", (2.55, 2.9, -4.85), (4.9, 0.075, 0.035), FEATURES + "RF_Emit_Cool.lmat"),
    ))
    colors = ((0.36, 0.70, 1), (1, 0.32, 0.12), (0.7, 0.32, 1), (0.20, 1, 0.65))
    for row in range(6):
        for col in range(6):
            index = row * 6 + col
            power = 0.4 * 2 ** ((index * 5 + row) % 7)
            entities.append(fixtures.point(f"Grid lamp {index + 1:02}", ((col - 2.5) * 1.7, 3.55, 3.0 - row * 1.5),
                                           colors[(col + row) % len(colors)], round(power, 2), 6))
    return entities


def bake_workshop():
    return [
        camera((0, 2.55, 11.1), -0.075),
        fixtures.nosky(),
        mesh("Atlas receiver floor", (0, -0.05, 0), (10.2, 0.1, 9.6)),
        mesh("Atlas receiver ceiling", (0, 4.33, 0), (10.2, 0.12, 9.6)),
        mesh("Atlas receiver back wall", (0, 2.15, -4.73), (10.2, 4.3, 0.12)),
        mesh("Rust bounce wall", (-5.1, 2.14, 0), (0.14, 4.28, 9.6), GI + "GI_Red.lmat"),
        mesh("Green bounce wall", (5.1, 2.14, 0), (0.14, 4.28, 9.6), GI + "GI_Green.lmat"),
        mesh("Left light baffle", (-1.75, 2.9, -1.8), (0.2, 2.8, 4.7)),
        mesh("Right light baffle", (1.75, 2.9, -1.8), (0.2, 2.8, 4.7)),
        mesh("Left receiver bench", (-2.98, 0.46, -2.3), (1.75, 0.92, 2.7)),
        mesh("Right receiver bench", (2.98, 0.46, -2.3), (1.75, 0.92, 2.7)),
        mesh("Centre receiver block", (0, 0.73, -2.8), (1.58, 1.46, 1.32), rotation=(0, 0.28, 0)),
        mesh("Near receiver block", (2.63, 0.36, 0.8), (1.32, 0.72, 1.25), rotation=(0, -0.28, 0)),
        fixtures.spot("Narrow key aimed at rust wall", (-3.25, 3.35, 2.0), (-0.22, 0.45, 0), 125, 30, shadows=True),
        fixtures.spot("Narrow key aimed at green wall", (3.25, 3.35, 2.0), (-0.22, -0.45, 0), 100, 30, shadows=True),
    ]


def main():
    samples = (
        ("PT_BounceStudio", bounce_studio, 0.65, (True, 6, 128), ""),
        ("PT_OpticalGallery", optical_gallery, 0.65, (True, 8, 256), ""),
        ("PT_FogArcade", fog_arcade, 1, (False, 4, 64), FOG),
        ("PT_KineticLightGrid", kinetic_light_grid, 0.85, (True, 4, 64), ""),
        ("PT_BakeWorkshop", bake_workshop, 1, None, ""),
    )
    for index, (name, build, exposure, tracing, settings) in enumerate(samples):
        # Reserve a separate ID range per scene so edits to one sample never affect another.
        fixtures.NEXT[0] = 17400000000000000 + index * 1000
        header = f"FormatVersion: 1\nScene: {name}\nPostProcess:\n  ExposureMode: 0\n  Exposure: {exposure}\n  Tonemap: 1\n"
        path_tracing = ""
        if tracing:
            enabled, bounces, target_samples = tracing
            path_tracing = f"PathTracing:\n  Enabled: {str(enabled).lower()}\n  MaxBounces: {bounces}\n  TargetSamples: {target_samples}\n"
        path = fixtures.SCENES / f"{name}.luxscene"
        path.write_text(header + settings + path_tracing + "Entities:\n" + "".join(build()), encoding="utf-8", newline="\n")
        print(f"Wrote {path.relative_to(fixtures.ROOT)}")


if __name__ == "__main__":
    main()
