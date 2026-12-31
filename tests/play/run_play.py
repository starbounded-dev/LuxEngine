#!/usr/bin/env python3
"""Play-mode gameplay checks (docs/HARDENING_PLAN.md Phase 2).

Writes a throw-away Lux project (physics scene, a prefab and its instance, the C# checks in
tests/play/Scripts), builds the scripts with dotnet, then opens the Debug editor with
LUX_PLAY_SELFTEST: it plays the start scene for a fixed number of frames and closes. The scripts
log "PLAYTEST PASS <name>" or "PLAYTEST FAIL <name>: <reason>". Runs under both threading policies;
fails on a missing PASS, any FAIL, a managed exception or a graphics/validation failure.

    python tests/play/run_play.py [--config debug|release] [--policies Single,Multi] [--frames 900] [--msaa 2|4|8]

Also covers the M4 gameplay API (tests/play/Scripts/ApiTests.cs): time, transforms, active/enabled, finders, physics
queries, components, timers, application events and scene loading, which runs last and ends the main scene.

Needs the .NET 10 SDK and a built editor. Never touches the sample project or your preferences.
"""
import argparse
import base64
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/editor"))
from native_checks import require_clean_graphics_log  # noqa: E402

CHECKS = ["InputActions", "SaveGame", "FixedStep", "FixedBeforeStep", "FallAndLand", "Character", "SlopeClimb", "SlopeBlock",
          "Contacts", "Triggers", "Spawn", "Destroy", "Gizmos", "PrefabSync",
          "Clock", "Transform", "ActiveEnabled", "Find", "Queries", "Components", "Timers", "Application", "GameSettings", "Quitting", "SceneLoading",
          "Physics2DFixed", "Physics2DLanding", "Contacts2D", "Queries2D", "Triggers2D", "Joint2D", "SpriteAnimator", "SpriteAnimatorScript", "UIComponents", "UIEvents", "UIDisabled", "ParticleEmit", "ParticlePlay", "ParticleStop", "ParticleClear", "ParticleGraph", "Joint3D", "Localization",
          "NativeScript", "NegativeScale", "ColliderDisabled", "SwitchedOffBody",
          "CameraRays", "Duplicate", "WorldTransform", "BodySettings", "Shapes2D", "JointMotor", "GameplaySettings",
          "WaterSurface", "WaterFloat", "WaterSet"]
NAMESPACE = "PlayTest"
SCENE_HANDLE = 7300000000000000001
PREFAB_HANDLE = 7300000000000000002
MESH_HANDLE = 7300000000000000003
SECOND_SCENE_HANDLE = 7300000000000000004
EXTRA_SCENE_HANDLE = 7300000000000000005
SPRITE_TEXTURE_HANDLE = 7300000000000000010
FRAME_TEXTURE_HANDLE = 7300000000000000020
SPRITE_SHEET_HANDLE = 7300000000000000011


def fnv1a(text):
    """Lux::Hash::GenerateFNVHash: 32-bit FNV-1a over the text and a terminating zero byte."""
    value = 2166136261
    for byte in text.encode("utf-8") + bytes(1):
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


def vec(values):
    return "[" + ", ".join(f"{v:g}" for v in values) + "]"


def entity(eid, name, pos, rot=(0, 0, 0), parent=0, children=(), body="", script=None, fields="", prefab="", user_tag="", inactive=False, scale=(1, 1, 1)):
    lines = [f"  - Entity: {eid}", "    TagComponent:", f"      Tag: {name}"]
    if inactive:
        lines.append("      Active: false")
    if user_tag:
        lines.append(f"      UserTag: {user_tag}")
    lines.append(f"    Parent: {parent}")
    lines.append("    Children:" + ("" if children else "\n      []"))
    lines += [f"      - Handle: {child}" for child in children]
    lines += [prefab.rstrip("\n")] if prefab else []
    lines += ["    TransformComponent:", f"      Position: {vec(pos)}", f"      Rotation: {vec(rot)}", f"      Scale: {vec(scale)}"]
    if script:
        full = f"{NAMESPACE}.{script}"
        lines += ["    ScriptComponent:", "      Enabled: true", f"      ClassName: {full}", f"      ScriptID: {fnv1a(full)}"]
        if fields:
            lines.append(fields.rstrip("\n"))
    if body:
        lines.append(body.rstrip("\n"))
    return "\n".join(lines) + "\n"


def rigid(kind, trigger=False, gravity=True, layer=0):
    kinds = {"static": 0, "dynamic": 1, "kinematic": 2}
    return (f"    RigidBodyComponent:\n      BodyType: {kinds[kind]}\n      LayerID: {layer}\n      Mass: 1\n"
            f"      DisableGravity: {'false' if gravity else 'true'}\n      IsTrigger: {'true' if trigger else 'false'}\n")


def box(half):
    return f"    BoxColliderComponent:\n      HalfSize: {vec(half)}\n      Offset: [0, 0, 0]\n      Friction: 0.6\n      Restitution: 0\n"


def character():
    return ("    CharacterControllerComponent:\n      SlopeLimitDeg: 45\n      StepOffset: 0.5\n      DisableGravity: false\n"
            "    CapsuleColliderComponent:\n      Radius: 0.3\n      HalfHeight: 0.5\n      Offset: [0, 0, 0]\n")


def prefab_link(entity_id, tracked=False, removed=()):
    text = f"    PrefabComponent:\n      Prefab: {PREFAB_HANDLE}\n      Entity: {entity_id}\n"
    if tracked:
        text += "      Tracked: true\n"
    if removed:
        text += "      Removed:\n" + "".join(f"        - {r}\n" for r in removed)
    return text


def write_png(path, width, height, rows):
    """An 8-bit RGBA PNG from rows of (r, g, b, a) tuples; the 2D checks need a texture with no image tools."""
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)
    raw = b"".join(b"\0" + b"".join(bytes(pixel) for pixel in row) for row in rows)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def write_two_material_cube(path):
    """A unit cube as two glTF primitives with two materials (red top half of the faces, blue the rest), so the
    static mesh checks have a mesh with two material slots."""
    faces = [((1, 0, 0), (0, 1, 0)), ((-1, 0, 0), (0, 1, 0)), ((0, 1, 0), (0, 0, 1)),
             ((0, -1, 0), (0, 0, 1)), ((0, 0, 1), (1, 0, 0)), ((0, 0, -1), (1, 0, 0))]
    positions, normals, indices = [], [], [[], []]
    for number, (n, u) in enumerate(faces):
        v = (n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0])
        base = len(positions)
        for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            positions.append(tuple(0.5 * (n[i] + su * u[i] + sv * v[i]) for i in range(3)))
            normals.append(n)
        indices[0 if number < 3 else 1] += [base, base + 1, base + 2, base, base + 2, base + 3]
    blob = b"".join(struct.pack("<3f", *p) for p in positions)
    normal_offset = len(blob)
    blob += b"".join(struct.pack("<3f", *n) for n in normals)
    offsets = []
    for group in indices:
        offsets.append(len(blob))
        blob += b"".join(struct.pack("<H", i) for i in group)
        while len(blob) % 4:
            blob += b"\0"
    gltf = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": "TwoMaterialCube", "mesh": 0}],
        "meshes": [{"name": "TwoMaterialCube", "primitives": [
            {"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2, "material": 0},
            {"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 3, "material": 1}]}],
        "materials": [
            {"name": "Red", "pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1], "metallicFactor": 0.0, "roughnessFactor": 0.5}},
            {"name": "Blue", "pbrMetallicRoughness": {"baseColorFactor": [0, 0, 1, 1], "metallicFactor": 0.0, "roughnessFactor": 0.5}}],
        "buffers": [{"byteLength": len(blob), "uri": "data:application/octet-stream;base64," + base64.b64encode(blob).decode()}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": normal_offset},
            {"buffer": 0, "byteOffset": normal_offset, "byteLength": offsets[0] - normal_offset},
            {"buffer": 0, "byteOffset": offsets[0], "byteLength": len(indices[0]) * 2},
            {"buffer": 0, "byteOffset": offsets[1], "byteLength": len(indices[1]) * 2}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": len(positions), "type": "VEC3", "min": [-0.5] * 3, "max": [0.5] * 3},
            {"bufferView": 1, "componentType": 5126, "count": len(normals), "type": "VEC3"},
            {"bufferView": 2, "componentType": 5123, "count": len(indices[0]), "type": "SCALAR"},
            {"bufferView": 3, "componentType": 5123, "count": len(indices[1]), "type": "SCALAR"}],
    }
    path.write_text(json.dumps(gltf, indent=1) + "\n", encoding="utf-8", newline="\n")


def write_project(project, keep=None, runtime_config="dist", simulation_thread=False, msaa=None):
    assets = project / "Assets"
    (assets / "Scenes").mkdir(parents=True)
    (assets / "Prefabs").mkdir()
    (project / "PlayTest.luxproj").write_text(
        "Project:\n  Name: PlayTest\n  AssetDirectory: Assets\n  AssetRegistry: Assets/AssetRegistry.lzr\n"
        f"  ScriptModulePath: Scripts/Binaries/PlayTest.dll\n  DefaultNamespace: {NAMESPACE}\n"
        f"  StartScene: {SCENE_HANDLE}\n  AutomaticallyReloadAssembly: false\n  AutoSave: false\n" + ("  SimulationThread: true\n" if simulation_thread else "") +
        (f"  SceneRenderer:\n    Rendering:\n      MSAASamples: {msaa}\n" if msaa else "") +
        # Two physics layers (bit 0 and bit 1 of a query layer mask) that collide with each other and themselves.
        "  Physics:\n    Layers:\n      - Name: Default\n        CollidesWithSelf: true\n        CollidesWith:\n          - Name: Props\n"
        "      - Name: Props\n        CollidesWithSelf: true\n        CollidesWith:\n          - Name: Default\n"
        "  InputActions:\n    - Name: Jump\n      Bindings:\n        - Key:Space\n        - Button:South\n"
        f"  RuntimeExport:\n    GameName: PlayTest\n    WindowWidth: 1280\n    WindowHeight: 720\n    Fullscreen: false\n"
        f"    VSync: true\n    TargetConfig: {runtime_config.capitalize()}\n", encoding="utf-8")
    (assets / "AssetRegistry.lzr").write_text(
        f"Assets:\n  - Handle: {SCENE_HANDLE}\n    FilePath: Scenes/PlayTest.luxscene\n    Type: Scene\n"
        f"  - Handle: {PREFAB_HANDLE}\n    FilePath: Prefabs/Crate.lprefab\n    Type: Prefab\n"
        f"  - Handle: {MESH_HANDLE}\n    FilePath: Meshes/TwoMaterials.gltf\n    Type: MeshSource\n"
        f"  - Handle: {SECOND_SCENE_HANDLE}\n    FilePath: Scenes/Second.luxscene\n    Type: Scene\n"
        f"  - Handle: {EXTRA_SCENE_HANDLE}\n    FilePath: Scenes/Extra.luxscene\n    Type: Scene\n"
        f"  - Handle: {SPRITE_TEXTURE_HANDLE}\n    FilePath: Sprites/Blink.png\n    Type: Texture\n"
        f"  - Handle: {SPRITE_SHEET_HANDLE}\n    FilePath: Sprites/Blink.lsheet\n    Type: SpriteSheet\n"
        f"  - Handle: {FRAME_TEXTURE_HANDLE}\n    FilePath: Sprites/Frame.png\n    Type: Texture\n"
        "  - Handle: 8100000000000000001\n    FilePath: Silent.lpgraph\n    Type: ParticleGraph\n"
        "  - Handle: 8100000000000000002\n    FilePath: Words.lstrings\n    Type: StringTable\n", encoding="utf-8")
    # LocalizationCheck reads it: a quoted comma, an empty cell that falls back to the first language.
    (assets / "Words.lstrings").write_text(
        'key,en,fr\ntest.hello,"Hello, world","Bonjour, ""le"" monde"\ntest.coins,{0} coins,{0} pièces\ntest.untranslated,English only,\n', encoding="utf-8")
    # A particle graph that multiplies the spawn rate by 0: ParticleCheck sees it applied, in the exported player too.
    (assets / "Silent.lpgraph").write_text(
        "ParticleGraph:\n  Nodes:\n    - ID: 1\n      Type: Output\n    - ID: 2\n      Type: Number\n      Value: [0, 0, 0, 0]\n"
        "  Links:\n    - [3, 2, 1, 0]\n", encoding="utf-8")
    (assets / "Meshes").mkdir()
    write_two_material_cube(assets / "Meshes/TwoMaterials.gltf")

    # A 32 x 16 texture of two 16 x 16 frames (red, then green) and a sheet with two clips over it.
    (assets / "Sprites").mkdir()
    def frame_pixel(x, y, size=24, border=6):
        left, right, top, bottom = x < border, x >= size - border, y < border, y >= size - border
        if left and top:
            return (255, 0, 0, 255)      # top left: red
        if right and top:
            return (0, 255, 0, 255)      # top right: green
        if left and bottom:
            return (0, 0, 255, 255)      # bottom left: blue
        if right and bottom:
            return (255, 255, 0, 255)    # bottom right: yellow
        return (200, 200, 200, 255) if left or right or top or bottom else (40, 40, 60, 255)
    write_png(assets / "Sprites/Frame.png", 24, 24, [[frame_pixel(x, y) for x in range(24)] for y in range(24)])
    write_png(assets / "Sprites/Blink.png", 32, 16, [[(255, 0, 0, 255)] * 16 + [(0, 255, 0, 255)] * 16 for _ in range(16)])
    (assets / "Sprites/Blink.lsheet").write_text(
        f"SpriteSheet:\n  Version: 1\n  Texture: {SPRITE_TEXTURE_HANDLE}\n  PixelsPerUnit: 16\n  CellSize: [16, 16]\n  Spacing: [0, 0]\n  Margin: [0, 0]\n"
        "  Frames:\n    - Name: red\n      Rect: [0, 0, 16, 16]\n      Pivot: [0.5, 0.5]\n    - Name: green\n      Rect: [16, 0, 16, 16]\n      Pivot: [0.5, 0.5]\n"
        "  Clips:\n    - Name: blink\n      FramesPerSecond: 10\n      Wrap: Loop\n      Frames: [0, 1]\n"
        "    - Name: still\n      FramesPerSecond: 10\n      Wrap: Once\n      Frames: [1]\n", encoding="utf-8")

    # The prefab: a dynamic crate with three children. OldChild existed when the scene instance was
    # saved, PrefabAdded was added later, Removed is recorded as deleted in the instance.
    crate, old, added, removed = 7310000000000000001, 7310000000000000002, 7310000000000000003, 7310000000000000004
    prefab = "Scene: Crate\nEntities:\n"
    prefab += entity(crate, "Crate", (0, 0, 0), children=(old, added, removed), body=rigid("dynamic") + box((0.5, 0.5, 0.5)),
                     script="CrateScript", prefab=prefab_link(crate))
    for eid, name in ((old, "OldChild"), (added, "PrefabAdded"), (removed, "Removed")):
        prefab += entity(eid, name, (0, 1, 0), parent=crate, prefab=prefab_link(eid))
    (assets / "Prefabs/Crate.lprefab").write_text(prefab, encoding="utf-8")

    ids = iter(range(7320000000000000001, 7320000000000001000))
    e = []
    e.append(entity(next(ids), "Floor", (0, -0.5, 0), body=rigid("static") + box((60, 0.5, 60))))
    e.append(entity(next(ids), "FixedProbe", (-20, 5, -20), body=rigid("dynamic", gravity=False) + box((0.5, 0.5, 0.5)), script="FixedStep"))
    e.append(entity(next(ids), "Faller", (-10, 5, -20), body=rigid("dynamic") + box((0.5, 0.5, 0.5)), script="FallAndLand"))
    e.append(entity(next(ids), "Mover", (0, 3, -20), body=rigid("dynamic", gravity=False) + box((0.5, 0.5, 0.5)), script="ContactMover"))
    e.append(entity(next(ids), "Target", (3, 3, -20), body=rigid("static") + box((0.5, 0.5, 0.5)), script="ContactTarget"))
    e.append(entity(next(ids), "TriggerZone", (10, 3, -20), body=rigid("static", trigger=True) + box((1, 1, 1)), script="TriggerZone"))
    e.append(entity(next(ids), "TriggerRunner", (6, 3, -20), body=rigid("dynamic", gravity=False) + box((0.25, 0.25, 0.25)), script="TriggerRunner"))
    # The character walks +X from x=-20 through a second zone with the same script.
    e.append(entity(next(ids), "Hero", (-20, 1.5, 0), body=character(), script="Hero"))
    e.append(entity(next(ids), "HeroTriggerZone", (-17, 1, 0), body=rigid("static", trigger=True) + box((0.5, 1, 1)), script="TriggerZone"))
    # Ramps: 8 m boards rotated about Z, lower end at the floor near x=-17.
    for name, z, degrees in (("Climber30", 10, 30), ("Climber60", 20, 60)):
        angle = math.radians(degrees)
        half_length, half_thick = 4.0, 0.2
        cx = -17 + half_length * math.cos(angle)
        cy = half_length * math.sin(angle) - half_thick * math.cos(angle)
        e.append(entity(next(ids), f"Ramp{degrees}", (cx, cy, z), rot=(0, 0, angle), body=rigid("static") + box((half_length, half_thick, 2))))
        e.append(entity(next(ids), name, (-20, 1.5, z), body=character(), script="Climber"))
    spawner_fields = (f"      StoredFields:\n        - ID: {fnv1a(f'{NAMESPACE}.Spawner.Crate')}\n          Name: Crate\n"
                      f"          Type: Prefab\n          Data: {PREFAB_HANDLE}\n")
    e.append(entity(next(ids), "Spawner", (20, 0, 10), script="Spawner", fields=spawner_fields))
    e.append(entity(next(ids), "SelfDestruct", (0, 1, 10), script="SelfDestruct"))
    e.append(entity(next(ids), "DestroyWatcher", (0, 1, 12), script="DestroyWatcher"))
    e.append(entity(next(ids), "GizmoDrawer", (5, 1, 10), script="GizmoDrawer"))
    e.append(entity(next(ids), "PrefabSyncCheck", (10, 1, 10), script="PrefabSyncCheck"))
    # M4 C# API checks (tests/play/Scripts/ApiTests.cs).
    e.append(entity(next(ids), "ClockCheck", (0, 1, -40), script="ClockCheck"))
    parent, child = next(ids), next(ids)
    e.append(entity(parent, "TransformParent", (10, 1, -40), rot=(0, math.pi / 2, 0), children=(child,)))
    e.append(entity(child, "TransformChild", (0, 0, -2), parent=parent, script="TransformCheck"))
    target, target_child = next(ids), next(ids)
    e.append(entity(target, "ToggleTarget", (0, 1, -42), children=(target_child,), script="ToggleCounter"))
    e.append(entity(target_child, "ToggleChild", (0, 0, 0), parent=target, script="ToggleCounter"))
    e.append(entity(next(ids), "SwitchSprite", (0, 1, -44), body="    SpriteRendererComponent:\n      Color: [1, 1, 1, 1]\n"))
    e.append(entity(next(ids), "ActiveCheck", (0, 1, -46), script="ActiveCheck"))
    # Finders: two entities with one name, a tag on four of them (one switched off, with a child), two sprites.
    sprite_body = "    SpriteRendererComponent:\n      Color: [1, 1, 1, 1]\n"
    e.append(entity(next(ids), "TwinFind", (1, 1, -50)))
    e.append(entity(next(ids), "TwinFind", (2, 1, -50)))
    e.append(entity(next(ids), "TagCoinA", (0, 1, -52), user_tag="coin"))
    e.append(entity(next(ids), "TagCoinB", (0, 1, -53), user_tag="coin"))
    e.append(entity(next(ids), "TagGem", (0, 1, -54), user_tag="gem"))
    off, off_child = next(ids), next(ids)
    e.append(entity(off, "TagOff", (0, 1, -55), user_tag="coin", inactive=True, children=(off_child,)))
    e.append(entity(off_child, "TagOffChild", (0, 0, 0), parent=off, user_tag="coin"))
    e.append(entity(next(ids), "SpriteTwo", (0, 1, -56), body=sprite_body))
    e.append(entity(next(ids), "FindCheck", (0, 1, -58), script="FindCheck"))
    # Physics queries: a wall, a trigger in front of it and a prop (second layer) behind it, along +X at z=-70.
    e.append(entity(next(ids), "QueryWall", (60, 1, -70), body=rigid("static") + box((0.5, 1, 3))))
    e.append(entity(next(ids), "QueryTrigger", (58, 1, -70), body=rigid("static", trigger=True) + box((0.25, 1, 3))))
    e.append(entity(next(ids), "QueryProp", (64, 1, -70), body=rigid("static", layer=1) + box((0.5, 1, 3))))
    e.append(entity(next(ids), "QueryCheck", (50, 1, -75), script="QueryCheck"))
    # Components: one entity holding every light kind, a camera and a music director, and two cubes sharing a two-material mesh.
    rig_body = ("    CameraComponent:\n      Camera:\n        ProjectionType: 0\n        PerspectiveFOV: 50\n        PerspectiveNear: 0.1\n        PerspectiveFar: 500\n"
                "      Primary: false\n      FixedAspectRatio: false\n"
                "    DirectionalLightComponent:\n      Intensity: 1\n      CastShadows: false\n"
                "    PointLightComponent:\n      Intensity: 2\n      Radius: 6\n      CastShadows: false\n"
                "    SpotLightComponent:\n      Intensity: 3\n      Range: 8\n      Angle: 40\n"
                "    AreaLightComponent:\n      Intensity: 4\n      Width: 2\n      Height: 1\n      Range: 5\n"
                "    SkyLightComponent:\n      Intensity: 1\n      Rotation: 10\n      DynamicSky: true\n      AtmosphericSunlight: true\n"
                "    MusicDirectorComponent:\n      PlayOnAwake: false\n      InitialState: Calm\n      Intensity: 0.25\n")
    e.append(entity(next(ids), "ComponentRig", (0, 1, -80), body=rig_body, script="ComponentCheck"))
    mesh_body = f"    StaticMeshComponent:\n      AssetID: {MESH_HANDLE}\n"
    e.append(entity(next(ids), "MeshProbeA", (-4, 1, -80), body=mesh_body))
    e.append(entity(next(ids), "MeshProbeB", (-6, 1, -80), body=mesh_body))
    # Timers and coroutines: one script starts them all.
    e.append(entity(next(ids), "TimerCheck", (0, 1, -86), script="TimerCheck"))
    # Application events: pauses the game and unpauses it from a real-time timer; also watches Quitting.
    e.append(entity(next(ids), "InputActionsCheck", (0, 1, -94), script="InputActionsCheck"))
    e.append(entity(next(ids), "SaveGameCheck", (0, 1, -96), script="SaveGameCheck"))
    e.append(entity(next(ids), "ApplicationCheck", (0, 1, -88), script="ApplicationCheck"))
    # Player options: changes them, reads them back, saves, and switches to fullscreen and back.
    e.append(entity(next(ids), "GameSettingsCheck", (0, 1, -89), script="GameSettingsCheck"))
    # Scene loading: runs last. The Witness counts OnDestroy when the main scene ends; the check keeps going in the second scene.
    e.append(entity(next(ids), "Witness", (0, 1, -90), script="SceneWitness"))
    scene_fields = "      StoredFields:\n" + "".join(
        f"        - ID: {fnv1a(f'{NAMESPACE}.SceneLoadCheck.{name}')}\n          Name: {name}\n          Type: Scene\n          Data: {handle}\n"
        for name, handle in (("Second", SECOND_SCENE_HANDLE), ("Extra", EXTRA_SCENE_HANDLE)))
    e.append(entity(next(ids), "SceneLoadCheck", (0, 1, -92), script="SceneLoadCheck", fields=scene_fields))
    # 2D (tests/play/Scripts/Physics2DTests.cs), far from everything else at z = 100: a floor, a ball that lands on it, a
    # trigger with something falling through it, a pendulum on a distance joint, and an animated sprite.
    body2d = lambda kind: f"    RigidBody2DComponent:\n      BodyType: {kind}\n"
    e.append(entity(next(ids), "Ground2D", (0, -5, 100), body=body2d(0) + "    EdgeCollider2DComponent:\n      Points:\n        - [-20, 0]\n        - [20, 0]\n", script="Ground2D"))
    e.append(entity(next(ids), "Ball2D", (0, 2, 100), body=body2d(1) + "    CircleCollider2DComponent:\n      Radius: 0.5\n", script="Ball2D"))
    e.append(entity(next(ids), "Zone2D", (6, -2, 100), body=body2d(0) + "    BoxCollider2DComponent:\n      Size: [0.5, 0.5]\n      IsTrigger: true\n", script="Zone2D"))
    e.append(entity(next(ids), "Faller2D", (6, 3, 100), body=body2d(1) + "    CircleCollider2DComponent:\n      Radius: 0.3\n"))
    e.append(entity(next(ids), "Pendulum2D", (10, 5, 100), script="Pendulum2D",
                    body=body2d(1) + "    CircleCollider2DComponent:\n      Radius: 0.2\n"
                    "    Joint2DComponent:\n      JointType: 0\n      ConnectedEntity: 0\n      ConnectedAnchor: [8, 5]\n      AutoLength: true\n"))
    e.append(entity(next(ids), "Animated2D", (0, 0, 110), script="SpriteAnimatorCheck",
                    body=f"    SpriteRendererComponent:\n      Color: [1, 1, 1, 1]\n      Sheet: {SPRITE_SHEET_HANDLE}\n      SpriteIndex: 0\n"
                    "    SpriteAnimatorComponent:\n      Clip: blink\n      Playing: true\n      Speed: 1\n"))
    # A 3D hinge to the world: its script starts the motor and reads it back.
    e.append(entity(next(ids), "Hinge3D", (0, 5, 140), script="Hinge3D", body=rigid("dynamic") + box((0.5, 0.5, 0.5)) + "    JointComponent:\n      JointType: 1\n"))
    # Particles (tests/play/Scripts/ParticleTests.cs): a 2D system that does not play on awake.
    e.append(entity(next(ids), "ParticleCheck", (0, 1, 120), script="ParticleCheck",
                    body="    ParticleSystemComponent:\n      PlayOnAwake: false\n      Looping: true\n      Rate: 20\n      MaxParticles: 500\n"
                    "      Lifetime: [30, 30]\n      Speed: [0, 0]\n      Gravity: [0, 0, 0]\n      RenderMode: 1\n"))
    # Nothing to assert: they draw for the whole run, so a validation error in the 3D or the additive 2D particle pass fails it.
    e.append(entity(next(ids), "Sparks3D", (0, 2, 0), body="    ParticleSystemComponent:\n      Rate: 50\n      Collision: true\n"))
    e.append(entity(next(ids), "Graphed", (4, 2, 0), body="    ParticleSystemComponent:\n      Rate: 50\n      Graph: Silent.lpgraph\n"))
    e.append(entity(next(ids), "Sparks2D", (2, 2, 0), body="    ParticleSystemComponent:\n      Rate: 50\n      Blend: 1\n      RenderMode: 1\n"))
    # GapTests.cs, past the floor's edge at x = 80..110, so a ball with nothing under it keeps falling.
    ball = rigid("dynamic") + box((0.25, 0.25, 0.25))
    for name, x, extra, scale in (("NegBox", 80, box((1, 0.5, 1)), (-2, -1, -2)),
                                  ("NegMesh", 90, f"    StaticMeshComponent:\n      AssetID: {MESH_HANDLE}\n    MeshColliderComponent:\n      ColliderAsset: 0\n", (-3, 1, 3)),
                                  ("OffBox", 100, box((1, 0.5, 1)).replace("HalfSize", "Enabled: false\n      HalfSize"), (1, 1, 1)),
                                  ("SwitchBox", 110, box((1, 0.5, 1)), (1, 1, 1))):
        e.append(entity(next(ids), name, (x, 0, -100), body=rigid("static") + extra, scale=scale))
        e.append(entity(next(ids), {"SwitchBox": "SwitchBall"}.get(name, name + "Ball"), (x, 2, -100), body=ball))
    e.append(entity(next(ids), "Spinner", (0, 1, -100), body="    NativeScriptComponent:\n      ScriptName: Spinner\n"))
    e.append(entity(next(ids), "GapCheck", (0, 1, -102), script="GapCheck"))
    # Ends the exported game once every check reported; ignored in the editor.
    # Gameplay API checks (tests/play/Scripts/GameplayTests.cs).
    camera_body = ("    CameraComponent:\n      Camera:\n        ProjectionType: 0\n        PerspectiveFOV: 60\n        PerspectiveNear: 0.1\n"
                   "        PerspectiveFar: 500\n      Primary: false\n      FixedAspectRatio: false\n")
    e.append(entity(next(ids), "CameraRays", (0, 1, -100), body=camera_body, script="CameraRayCheck"))
    e.append(entity(next(ids), "DupSource", (0, 20, -104), body=rigid("dynamic") + box((0.5, 0.5, 0.5)), script="DuplicateTarget"))
    e.append(entity(next(ids), "DuplicateCheck", (5, 1, -104), script="DuplicateCheck"))
    e.append(entity(next(ids), "BodySettings", (0, 10, -108), body=rigid("dynamic") + box((0.5, 0.5, 0.5)), script="BodySettingsCheck"))
    e.append(entity(next(ids), "Shapes2D", (30, 0, 100), script="Shapes2DCheck", body=body2d(0) + "    PolygonCollider2DComponent:\n      Density: 1\n"))
    e.append(entity(next(ids), "Motor2D", (36, 0, 100), body=body2d(1) + "    CircleCollider2DComponent:\n      Radius: 0.5\n"
                    "    Joint2DComponent:\n      JointType: 1\n      ConnectedEntity: 0\n      ConnectedAnchor: [36, 0]\n      MaxMotorForce: 1000\n"))
    e.append(entity(next(ids), "Settings", (0, 1, -112), script="SettingsCheck"))
    e.append(entity(next(ids), "Water", (100, 0, -120), script="WaterCheck", body="    WaterComponent:\n      Size: [20, 20]\n      WaveHeight: 0\n"))
    e.append(entity(next(ids), "Floater", (100, 1.5, -120), body=rigid("dynamic") + box((0.5, 0.5, 0.5))))
    e.append(entity(next(ids), "Finisher", (0, 1, 30), script="Finisher"))
    # The instance, as saved before the prefab gained PrefabAdded.
    instance, instance_old, instance_own = next(ids), next(ids), next(ids)
    e.append(entity(instance, "Crate", (30, 0.5, 0), children=(instance_old, instance_own), body=rigid("dynamic") + box((0.5, 0.5, 0.5)),
                    script="CrateScript", prefab=prefab_link(crate, tracked=True, removed=(removed,))))
    e.append(entity(instance_old, "OldChild", (0, 1, 0), parent=instance, prefab=prefab_link(old)))
    e.append(entity(instance_own, "InstanceAdded", (0, 1, 0), parent=instance))
    # Game UI (M3): a canvas with a panel, a 9-slice frame and one of each widget, so every Play run draws a user interface.
    def image(color, texture=0, border=None):
        return (f"    UIImageComponent:\n      Color: {color}\n      Texture: {texture}\n"
                + (f"      SliceBorder: {border}\n      SliceScale: 4\n" if border else ""))

    def text(content, size=40, align=1, vertical=1):
        return f"    UITextComponent:\n      Text: \"{content}\"\n      Font: 0\n      Color: [1, 1, 1, 1]\n      Size: {size}\n      AlignH: {align}\n      AlignV: {vertical}\n      Wrap: false\n"

    def widget(kind, extra=""):
        return f"    UIWidgetComponent:\n      Kind: {kind}\n" + extra

    canvas_id = next(ids)
    ui_ids = [next(ids) for _ in range(12)]
    (panel, label, frame, button, toggle, slider, progress, field, scroller, row0, row1, row2) = ui_ids
    rows = (row0, row1, row2)

    def element(eid, name, parent, children, rect, parts, layout=""):
        body = ("    UIElementComponent:\n      AnchorMin: [0.5, 0.5]\n      AnchorMax: [0.5, 0.5]\n"
                f"      OffsetMin: [{rect[0]}, {rect[1]}]\n      OffsetMax: [{rect[2]}, {rect[3]}]\n" + layout + parts)
        return entity(eid, name, (0, 0, 0), parent=parent, children=children, body=body)

    e.append(entity(canvas_id, "UICanvas", (0, 0, 0), children=(panel, frame, button, toggle, slider, progress, field, scroller),
                    body="    UICanvasComponent:\n      ScaleMode: 1\n      ReferenceResolution: [1920, 1080]\n"))
    e.append(element(panel, "UIPanel", canvas_id, (label,), (-300, -150, 300, 150), image("[0.1, 0.3, 0.6, 0.9]")))
    e.append(entity(label, "UILabel", (0, 0, 0), parent=panel,
                    body="    UIElementComponent:\n      AnchorMin: [0, 0]\n      AnchorMax: [1, 1]\n      OffsetMin: [20, 20]\n      OffsetMax: [-20, -20]\n"
                         "    UITextComponent:\n      Text: \"Game UI\\nsecond line\"\n      Font: 0\n      Color: [1, 1, 1, 1]\n      Size: 64\n      AlignH: 1\n      AlignV: 1\n"))
    e.append(element(frame, "UIFrame", canvas_id, (), (350, -150, 650, 150), image("[1, 1, 1, 1]", FRAME_TEXTURE_HANDLE, "[6, 6, 6, 6]")))
    e.append(element(button, "UIButton", canvas_id, (), (-900, 100, -600, 180), image("[0.2, 0.35, 0.6, 1]") + widget(0) + text("Play")))
    e.append(element(toggle, "UIToggle", canvas_id, (), (-900, 0, -860, 40), image("[0.15, 0.15, 0.2, 1]") + widget(1, "      Checked: true\n")))
    e.append(element(slider, "UISlider", canvas_id, (), (-900, -100, -600, -76), image("[0.15, 0.15, 0.2, 1]") + widget(2, "      Value: 0.6\n")))
    e.append(element(progress, "UIProgress", canvas_id, (), (-900, -200, -600, -184), image("[0.15, 0.15, 0.2, 1]") + widget(3, "      Value: 0.4\n")))
    e.append(element(field, "UIField", canvas_id, (), (-900, -300, -600, -250), image("[0.12, 0.12, 0.16, 1]") + widget(4, "      Placeholder: Name\n") + text("Hello", 36, 0)))
    e.append(element(scroller, "UIScroller", canvas_id, rows, (350, -450, 650, -200), image("[0.08, 0.08, 0.1, 0.9]") + widget(5, "      ScrollOffset: 20\n"),
                     layout="      LayoutKind: 2\n      LayoutPadding: [8, 8, 8, 8]\n      LayoutSpacing: 8\n"))
    for index, row in enumerate(rows):
        e.append(entity(row, f"UIRow{index}", (0, 0, 0), parent=scroller,
                        body="    UIElementComponent:\n      AnchorMin: [0, 0]\n      AnchorMax: [0, 0]\n      OffsetMin: [0, 0]\n      OffsetMax: [280, 70]\n"
                             + image("[0.3, 0.3, 0.4, 1]") + widget(0) + text(f"Row {index}", 36)))
    e.append(entity(next(ids), "UIChecker", (0, 0, 0), script="UiCheck"))
    e.append(entity(next(ids), "LocalizationCheck", (0, 1, -48), script="LocalizationCheck"))
    if keep:
        # Bisecting: only the named top-level entities (children follow their parent), and the floor.
        def field(text, key):
            return text.split(key, 1)[1].split("\n", 1)[0].strip()
        kept, parents = [], set()
        for text in e:
            if field(text, "Tag: ") in keep | {"Floor", "Finisher"} or field(text, "Parent: ") in parents:
                kept.append(text)
                parents.add(field(text, "Entity: "))
        e = kept
    (assets / "Scenes/PlayTest.luxscene").write_text("Scene: PlayTest\nEntities:\n" + "".join(e), encoding="utf-8")

    # The scene a script loads in place of this one, and a small one it adds on top (and takes off again).
    (assets / "Scenes/Second.luxscene").write_text("Scene: Second\nEntities:\n"
        + entity(7330000000000000001, "SecondMarker", (0, 1, 0), script="SecondSceneProbe")
        + entity(7330000000000000002, "Finisher", (0, 1, 30), script="Finisher"), encoding="utf-8")
    (assets / "Scenes/Extra.luxscene").write_text("Scene: Extra\nEntities:\n"
        + entity(7340000000000000001, "AddedParent", (0, 1, 5), children=(7340000000000000002,), script="AddedProbe")
        + entity(7340000000000000002, "AddedChild", (0, 1, 0), parent=7340000000000000001), encoding="utf-8")


def build_scripts(project, work):
    """Builds tests/play/Scripts into the project's ScriptModulePath, as the editor would load it."""
    build = work / "scripts"
    build.mkdir()
    (build / "NuGet.Config").write_text('<configuration><packageSources><clear /></packageSources></configuration>')
    output = project / "Assets/Scripts/Binaries"
    (build / "PlayTest.csproj").write_text(f'''<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework><OutputType>Library</OutputType><AssemblyName>PlayTest</AssemblyName>
    <AllowUnsafeBlocks>true</AllowUnsafeBlocks><EnableDefaultCompileItems>false</EnableDefaultCompileItems>
    <Nullable>disable</Nullable><OutDir>{escape(str(output))}/</OutDir>
    <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>
  </PropertyGroup>
  <ItemGroup>
    <Compile Include="{escape(str(ROOT / 'tests/play/Scripts'))}/**/*.cs" />
    <Reference Include="ScriptCore"><HintPath>{escape(str(ROOT / 'Editor/Resources/Scripts/ScriptCore.dll'))}</HintPath><Private>false</Private></Reference>
    <Reference Include="Coral.Managed"><HintPath>{escape(str(ROOT / 'Editor/DotNet/Coral.Managed.dll'))}</HintPath><Private>false</Private></Reference>
  </ItemGroup>
</Project>''')
    subprocess.run(["dotnet", "build", str(build / "PlayTest.csproj"), "-c", "Debug", "--nologo", "--verbosity", "quiet"], cwd=build, check=True)
    if not (output / "PlayTest.dll").is_file():
        raise RuntimeError(f"dotnet produced no {output / 'PlayTest.dll'}")


def check_log(text):
    passed = {line.split("PLAYTEST PASS ", 1)[1].strip() for line in text.splitlines() if "PLAYTEST PASS " in line}
    failures = [line.split("PLAYTEST FAIL ", 1)[1].strip() for line in text.splitlines() if "PLAYTEST FAIL " in line]
    exceptions = [line.strip() for line in text.splitlines() if ("Exception" in line and ("Scripting" in line or "at PlayTest." in line)) or "Failed to find field" in line]
    missing = [name for name in CHECKS if name not in passed]
    return passed, failures, exceptions, missing


def run_editor(editor, project, root, policy, args):
    """Plays the project in the editor through LUX_PLAY_SELFTEST. Returns (exit code, log path, played)."""
    user = root / "user"
    (user / "UserPreferences.yaml").write_text(
        f"UserPrefs:\n  ShowSplashScreen: false\n  StartupProject: {(project / 'PlayTest.luxproj').as_posix()}\n  RecentProjects: []\n", encoding="utf-8")
    env = dict(os.environ, LUX_USER_DATA_DIR=str(user), LUX_PLAY_SELFTEST=str(args.frames),
               LUX_THREADING_POLICY=policy, LUX_NO_WATCHDOG="1")
    log = root / "editor.log"
    with log.open("w", encoding="utf-8") as stream:
        result = subprocess.run([str(editor)], cwd=ROOT / "Editor", env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=args.timeout)
    text = log.read_text(encoding="utf-8", errors="replace")
    return result.returncode, log, "[PlayTest] playing" in text and "[PlayTest] done" in text


def check_export_contents(package, runtime_config):
    """docs/SHADER_PACK_PLAN.md Phase 2: a game carries its own stamped pack and nothing it cannot use."""
    stamp = package / "Data/Assets/ShaderPack.lsp.stamp"
    if not stamp.is_file() or "Kind: Export" not in stamp.read_text(encoding="utf-8") or "EngineVersion:" not in stamp.read_text(encoding="utf-8"):
        raise RuntimeError(f"{stamp} is missing or not an export stamp with an engine version")
    unwanted = [package / "Data/Resources/ShaderPack.lsp", *package.glob("assimp*.dll")]
    if runtime_config == "dist":
        unwanted += [package / "Data/Resources/Shaders", *package.glob("shaderc*.dll"), *package.glob("dxcompiler*.dll")]
    present = [path.relative_to(package).as_posix() for path in unwanted if path.exists()]
    if present:
        raise RuntimeError(f"the {runtime_config} export ships what its player cannot use: {', '.join(present)}")


def run_exported(project, root, policy, args):
    """Exports the project through the editor's normal pipeline (golden_run --export-dir), then runs the
    packaged player. Finisher calls Application.Quit once the checks reported. Returns (exit code, log, played)."""
    user = root / "user"
    (user / "UserPreferences.yaml").write_text("UserPrefs:\n  ShowSplashScreen: false\n  RecentProjects: []\n", encoding="utf-8")
    label = f"play-export-{time.time_ns()}"
    export_dir = root / "export"
    command = [sys.executable, str(ROOT / "tests/rendering/golden_run.py"), "--config", args.config,
               "--project", str(project / "PlayTest.luxproj"), "--label", label, "--scenes", "PlayTest",
               "--frame", "2", "--perf-frames", "1", "--perf-warmup", "0", "--timeout", str(args.timeout),
               "--export-dir", str(export_dir)]
    subprocess.run(command, cwd=ROOT, env=dict(os.environ, LUX_USER_DATA_DIR=str(user)), check=True)
    metadata = (ROOT / "bin/golden" / label / "PlayTest.export.yaml").read_text(encoding="utf-8")
    fields = dict(line.split(": ", 1) for line in metadata.splitlines() if ": " in line)
    package, executable = Path(fields["Root"].strip().strip("'\"")), Path(fields["Executable"].strip().strip("'\""))
    check_export_contents(package, args.runtime_config)
    env = {k: v for k, v in os.environ.items() if not k.startswith("LUX_GOLDEN_")}
    env.update(LUX_THREADING_POLICY=policy, LUX_NO_WATCHDOG="1", LUX_USER_DATA_DIR=str(user))
    started = time.time()
    with (root / "player.stdout.log").open("w", encoding="utf-8") as stream:
        result = subprocess.run([str(executable), "--project=" + str(package)], cwd=package, env=env,
                                stdout=stream, stderr=subprocess.STDOUT, timeout=args.timeout)
    # Shipped games log next to the game, not to stdout (Dist has no console sink): engine lines in
    # LUX_<session>.log, script Log.* lines in APP_<session>.log. Both, engine first.
    log = root / "player.log"
    text = ""
    engine_logs = sorted((package / "Data/logs").glob("LUX_*.log"), key=lambda p: p.stat().st_mtime)
    if engine_logs and engine_logs[-1].stat().st_mtime >= started - 2:
        session = engine_logs[-1].name[len("LUX_"):]
        for name in ("LUX_" + session, "APP_" + session):
            if (package / "Data/logs" / name).is_file():
                text += (package / "Data/logs" / name).read_text(encoding="utf-8", errors="replace")
    log.write_text(text, encoding="utf-8")
    return result.returncode, log, "PLAYTEST END" in text


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--config", default="debug", choices=["debug", "release"])
    parser.add_argument("--policies", default="Single,Multi")
    parser.add_argument("--frames", type=int, default=0, help="frames of Play (default 900 Debug, 6000 Release); the slowest check ends at 7 s of physics")
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--only", default="", help="bisecting: keep only these top-level entities (comma list)")
    parser.add_argument("--export", action="store_true", help="export the project and run the checks in the packaged player")
    parser.add_argument("--msaa", type=int, choices=(2, 4, 8), help="require the requested hardware coverage mode and all three passes in the editor")
    parser.add_argument("--simulation-thread", action="store_true", help="turn the project setting on (only Multi overlaps)")
    parser.add_argument("--runtime-config", default="dist", choices=["debug", "release", "dist"], help="player configuration for --export")
    args = parser.parse_args()
    if args.msaa and args.export:
        parser.error("--msaa checks the editor's render passes and cannot be combined with --export")
    # shortcut: a frame budget scales with frame rate (Release runs ~500 fps); count Play time in the editor hook if a faster GPU outruns 6000.
    args.frames = args.frames or (6000 if args.config == "release" else 900)

    platform = "windows" if os.name == "nt" else "linux"
    editor = ROOT / f"bin/{args.config.capitalize()}-{platform}-x86_64/Editor" / ("Editor.exe" if os.name == "nt" else "Editor")
    editor = Path(os.environ.get("LUX_TEST_EDITOR", editor))
    if not editor.is_file():
        raise RuntimeError(f"No editor at {editor}; build it first")

    output = ROOT / "bin/play-tests" / str(time.time_ns())
    ok = True
    for policy in [p for p in args.policies.split(",") if p]:
        root = output / policy
        project, user = root / "project", root / "user"
        user.mkdir(parents=True)
        write_project(project, set(filter(None, args.only.split(","))), args.runtime_config, args.simulation_thread, args.msaa)
        build_scripts(project, root)
        user.mkdir(parents=True, exist_ok=True)
        if args.export:
            # Stands in for a game made before .NET 10: the export must migrate it before building (ScriptBuilder).
            scripts = project / "Assets/Scripts"
            shutil.copy2(root / "scripts/NuGet.Config", scripts / "NuGet.Config")
            (scripts / "PlayTest.csproj").write_text((root / "scripts/PlayTest.csproj").read_text().replace(
                "<TargetFramework>net10.0<", "<TargetFramework>net9.0<"))
            code, log, played = run_exported(project, root, policy, args)
        else:
            code, log, played = run_editor(editor, project, root, policy, args)

        passed, failures, exceptions, missing = check_log(log.read_text(encoding="utf-8", errors="replace"))
        problems = []
        if args.msaa and f"[PlayTest] Visibility MSAA {args.msaa}x active" not in log.read_text(encoding="utf-8", errors="replace"):
            problems.append(f"expected {args.msaa}x visibility MSAA, including depth, resolve, copy and render graph checks")
        if code:
            problems.append(f"{'player' if args.export else 'editor'} exit code {code}")
        if not played:
            problems.append("the player never reported PLAYTEST END" if args.export else "the editor never played the scene (no [PlayTest] playing/done lines)")
        problems += [f"FAIL {f}" for f in failures]
        problems += [f"script error: {x}" for x in exceptions[:5]]
        problems += [f"no result from {name}" for name in missing]
        if args.export and not any("Migrated PlayTest.csproj from net9.0 to net10.0" in p.read_text(encoding="utf-8", errors="replace")
                                   for p in (root / "user/logs").glob("LUX_*.log")):
            problems.append("the export did not migrate the net9.0 script project to net10.0")
        try:
            require_clean_graphics_log(log)
        except RuntimeError as error:
            problems.append(str(error))

        print(f"{policy} ({'exported ' + args.runtime_config + ' player' if args.export else args.config + ' editor'}): {len(passed)}/{len(CHECKS)} passed", flush=True)
        for name in CHECKS:
            print(f"  {'PASS' if name in passed else 'FAIL'}  {name}")
        for problem in problems:
            print(f"  ! {problem}")
        ok = ok and not problems
    print("Evidence:", output)
    print("PASS: every Play check passed under every policy" if ok else "FAIL: see above")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
