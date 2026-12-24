"""Builds Editor/Samples/SoundTour, the 3D sound sample. Run from the repository root.

Two sounds move around the camera: a bell that circles, climbs, leaves and turns, and a car that passes by. The script in
Assets/Scripts/Source is written by hand and kept; this file writes the project, the sounds, the materials and the scene.
"""
import math
import pathlib
import random
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import luxauthor as lux  # noqa: E402

NAMESPACE = "SoundTour"
FOLDER = lux.EDITOR / "Samples" / "SoundTour"


def bell():
    """One second: four struck notes, each with a click of noise. The ear places wide-band sounds best."""
    noise = random.Random(7)
    samples = []
    for frequency in (660, 880, 990, 880):
        for i in range(lux.SOUND_RATE // 4):
            t = i / lux.SOUND_RATE
            tone = sum(math.sin(2 * math.pi * frequency * partial * t) / partial for partial in (1, 2.76, 5.4)) * math.exp(-t * 14)
            samples.append((tone * 0.12 + noise.uniform(-1, 1) * 0.16 * math.exp(-t * 60)) * min(1.0, i / 40))
    return samples


def engine():
    """One second of a 90 Hz engine: whole periods, so the loop has no seam, and a steady pitch the Doppler effect can bend."""
    return [0.06 * sum(math.sin(2 * math.pi * 90 * k * i / lux.SOUND_RATE) / math.sqrt(k) for k in range(1, 12)) for i in range(lux.SOUND_RATE)]


def main():
    project = lux.Project(FOLDER, "SoundTour", NAMESPACE)
    for mesh in ("Cube", "Sphere"):
        project.default_mesh(mesh)
    bell_sound = project.sound("Bell", bell(), loop=True, spatial=dict(MinDistance=2, MaxDistance=30))
    car_sound = project.sound("Car", engine(), loop=True, spatial=dict(MinDistance=2, MaxDistance=60))

    ground = project.material("Ground", (0.28, 0.32, 0.36), roughness=0.9)
    gold = project.material("Gold", (1.0, 0.72, 0.12), roughness=0.35, metalness=0.8, emission=1.0)
    red = project.material("Red", (0.8, 0.12, 0.1), roughness=0.4)

    ids = lux.Ids(5300000000000000000)
    entities = [
        lux.entity(ids(), "Sun", rot=(-0.9, 0.5, 0), body=lux.sun(5)),
        lux.entity(ids(), "Sky", body=lux.sky(0.5)),
        lux.entity(ids(), "Ground", pos=(0, -4.5, 0), scale=(140, 1, 140), body=lux.mesh_component("Cube", ground)),
        lux.entity(ids(), "Camera", pos=(0, 1.6, 0), body=lux.camera(75)),
    ]

    # The nose shows where the bell faces: -Z, the way its cone points.
    sphere, nose = ids(), ids()
    entities.append(lux.entity(sphere, "Bell", pos=(0, 1.6, -3), scale=(0.5, 0.5, 0.5), children=(nose,),
                               body=lux.mesh_component("Sphere", gold) + lux.audio_source(bell_sound)))
    entities.append(lux.entity(nose, "BellNose", pos=(0, 0, -0.7), scale=(0.25, 0.25, 0.8), parent=sphere, body=lux.mesh_component("Cube", red)))
    # The car's own settings, over its Sound's: Doppler, and louder from further away.
    entities.append(lux.entity(ids(), "Car", pos=(-50, 0.6, -5), scale=(3.6, 1.2, 1.6), body=lux.mesh_component("Cube", red)
                               + lux.audio_source(car_sound, play=False, spatial=dict(MinDistance=5, MaxDistance=60, Doppler=1))))

    canvas, title, where, help_text = ids(), ids(), ids(), ids()
    entities.append(lux.entity(canvas, "HUD", children=(title, where, help_text), body=lux.canvas()))
    entities.append(lux.entity(title, "TitleText", parent=canvas, body=lux.ui_text("", 48, (1, 1, 1, 1), (0, 1), (1, 1), (40, -190), (-40, -30), 1, 1)))
    entities.append(lux.entity(where, "WhereText", parent=canvas, body=lux.ui_text("", 44, (1, 0.85, 0.3, 1), (0, 0), (1, 0), (40, 100), (-40, 230), 1, 1)))
    entities.append(lux.entity(help_text, "HelpText", parent=canvas,
                               body=lux.ui_text("1 to 5 pick a stop   Space next   Q / E turn   H headphones", 34, (1, 1, 1, 0.8), (0, 0), (1, 0), (0, 24), (0, 80), 1, 1)))
    entities.append(lux.entity(ids(), "Tour", script="Tour", namespace=NAMESPACE))

    scene = project.scene("Tour", entities)
    project.script_project(["Tour.cs"])
    project.finish(scene)
    print(f"SoundTour: {len(entities)} entities, {len(project.assets)} assets")


if __name__ == "__main__":
    main()
