"""Builds Editor/Samples/Wilds, the open-world sample: a generated 10 km world to explore. Run from the repository root.

The world is generated when Play starts, so the project stores no terrain.
"""
import luxauthor as lux

NAMESPACE = "Wilds"
FOLDER = lux.EDITOR / "Samples" / "Wilds"
MAP_CENTRE = (0, 0, 40000)


def main():
    project = lux.Project(FOLDER, "Wilds", NAMESPACE)
    project.default_mesh("Sphere")
    marker = project.material("Marker", (1.0, 0.2, 0.1), roughness=0.5, emission=3.0)
    ids = lux.Ids(5400000000000000000)
    terrain = "    TerrainComponent:\n      Terrain: 0\n"
    canvas, info, help_text = ids(), ids(), ids()
    entities = [
        lux.entity(ids(), "Sun", rot=(-0.65, -0.55, 0), body=lux.sun(5)),
        lux.entity(ids(), "Sky", body=lux.sky(1.0)),
        lux.entity(ids(), "Ground", body=terrain),
        lux.entity(ids(), "MapModel", pos=MAP_CENTRE, body=terrain),
        lux.entity(ids(), "MapMarker", pos=MAP_CENTRE, scale=(4, 4, 4), body=lux.mesh_component("Sphere", marker)),
        lux.entity(ids(), "Explorer", script="Explorer", namespace=NAMESPACE, body=lux.camera(65, far=20000)),
        lux.entity(canvas, "HUD", children=(info, help_text), body=lux.canvas()),
        lux.entity(info, "InfoText", parent=canvas, body=lux.ui_text("", 32, (1, 1, 1, 0.9), (0, 1), (1, 1), (32, -72), (-32, -24), 0, 1)),
        lux.entity(help_text, "HelpText", parent=canvas, body=lux.ui_text(
            "WASD move   Shift drive   Arrows look   M map   C caves   N new world", 28, (1, 1, 1, 0.75), (0, 0), (1, 0), (0, 24), (0, 72), 1, 1)),
    ]
    scene = project.scene("World", entities)
    project.script_project(["Explorer.cs"])
    project.finish(scene)


if __name__ == "__main__":
    main()
