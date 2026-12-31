#!/usr/bin/env python3
"""Offline checks for the LuxPhoto fixtures. Does not launch LuxEngine or download models."""

import json
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_photo_project as photo  # noqa: E402


class PhotoFixtures(unittest.TestCase):
    def test_reproducible_cameras_and_exposure(self):
        views = ("Interior", "Noon", "Sunset", "Overcast", "Night", "Materials", "Foliage", "LongView")
        self.assertEqual(photo.VIEWS, views)
        exterior = set()
        for name in views:
            with self.subTest(name):
                text = photo.build_scene(name)
                self.assertEqual(text, photo.build_scene(name))
                self.assertIn("  ExposureMode: 1\n  ExposureEV100: 0\n  ExposureCompensation: 0\n", text)
                self.assertEqual(text.count("Primary: true"), 1)
                self.assertIn("PerspectiveFOV: 60\n", text)
                ids = re.findall(r"  - Entity: (\d+)", text)
                self.assertEqual(len(ids), len(set(ids)))
                self.assertNotIn("PathTracing", text)
                if name in ("Noon", "Sunset", "Overcast", "Night"):
                    camera = next(part for part in text.split("  - Entity: ") if "CameraComponent:" in part)
                    exterior.add(camera[camera.index("TransformComponent:"):])
                    self.assertIn("WaveSpeed: 0\n", text)
        self.assertEqual(len(exterior), 1)
        self.assertIn("Wind: [0, 0, 0]", photo.build_scene("Overcast"))
        self.assertEqual(photo.build_scene("Night").count("PointLightComponent:"), 48)
        self.assertIn("PathTracer=0", photo.OPTIONS.split(","))

    def test_material_coverage_and_references(self):
        materials = photo.materials()
        close = photo.build_scene("Materials")
        for material, field in (("Skin", "SubsurfaceColor"), ("Copper", "Metalness"), ("Glass", "Transmission"),
                                ("Floor", "NormalMap"), ("Rug", "SheenColor"), ("Wet", "Clearcoat")):
            self.assertIn(f"Materials/{material}.lmat", close)
            self.assertIn(f"  {field}: ", materials[material])
        # Nonuniform scale is intentional. It exposes transformed-normal mistakes on a curved surface.
        copper = next(part for part in close.split("  - Entity: ") if "Materials/Copper.lmat" in part)
        self.assertIn("Default/Sphere.gltf", copper)
        scale = json.loads(re.search(r"Scale: (.*)", copper).group(1))
        self.assertGreater(max(scale) / min(scale), 2)
        for text in materials.values():
            for texture in re.findall(r'Map: "(Textures/.+?)"', text):
                self.assertTrue((photo.SAMPLE / "Assets" / texture).is_file(), texture)
        for name in photo.VIEWS:
            text = photo.build_scene(name)
            for reference in re.findall(r"Materials/(.+?)\.lmat", text):
                self.assertIn(reference, materials)
            for model in re.findall(r"Meshes/Source/PolyHaven/([^/]+)/", text):
                self.assertIn(model, photo.MODELS)

    def test_changed_manifest_requires_review_before_fetch(self):
        with tempfile.TemporaryDirectory() as temporary, patch.object(photo, "CACHE", Path(temporary)):
            with patch.object(photo.provider, "fetch", return_value=b'{"gltf":{"1k":{"gltf":{}}},"Alpha":{"1k":{"png":{}}}}'):
                with self.assertRaisesRegex(ValueError, "Poly Haven changed"):
                    photo.prepare_models(Path(temporary) / "output")
                self.assertFalse((Path(temporary) / "output").exists())


if __name__ == "__main__":
    unittest.main()
