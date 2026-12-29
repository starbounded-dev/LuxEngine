#!/usr/bin/env python3
"""Checks run_cloud_compare.py and the cloud part of run_path_trace_check.py on made-up images, without launching anything.

    python tests/rendering/test_cloud_checks.py
"""

import contextlib
import io
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_cloud_compare as compare_script  # noqa: E402
import run_path_trace_check as script  # noqa: E402


def images(break_label=None, broken=None):
    """A fake capture(): a cloud with transmittance ramping across the frame, and a furnace whose noise falls with samples."""
    rng = np.random.default_rng(1)
    ramp = np.tile(np.linspace(0.05, 0.99, 128), (96, 1))[..., None].repeat(3, axis=2)

    def capture(label, scene, options, config, frame):
        if label == break_label:
            return broken(ramp)
        if label.endswith(("t1", "cut", "sky")):
            return ramp.copy()
        if label.endswith("t2"):
            return ramp ** 2
        sigma = 0.04 if label.endswith("n16") else 0.01
        return 1.0 + rng.normal(0.0, sigma, ramp.shape)
    return capture


class CloudChecks(unittest.TestCase):
    def run_checks(self, capture):
        original, script.capture = script.capture, capture
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                script.cloud_checks(SimpleNamespace(config="release"), [])
        finally:
            script.capture = original

    def test_correct_images_pass(self):
        self.run_checks(images())

    def test_each_wrong_image_fails(self):
        for label, broken in (
                ("gi-check-cloud-t1", lambda ramp: np.ones_like(ramp)),        # no cloud in the frame
                ("gi-check-cloud-t2", lambda ramp: ramp.copy()),               # absorption ignored
                ("gi-check-cloud-furnace", lambda ramp: ramp.copy()),          # cloud visible in the furnace
                ("gi-check-cloud-cut", lambda ramp: np.ones_like(ramp)),       # no cloud in the furnace
                ("gi-check-cloud-sky", lambda ramp: np.ones_like(ramp)),       # no sky layers without geometry
                ("gi-check-cloud-n256", lambda ramp: np.full_like(ramp, np.nan)),
                ("gi-check-cloud-fog", lambda ramp: ramp - 0.5)):              # negative radiance
            with self.subTest(label), self.assertRaises(SystemExit):
                self.run_checks(images(label, broken))


class CloudCompare(unittest.TestCase):
    def test_ratios_of_cloud_and_shadow(self):
        empty = np.full((100, 40, 3), 0.5)
        traced, raster = empty.copy(), empty.copy()
        traced[10:30], raster[10:30] = 0.8, 0.8   # a matching cloud
        traced[80:90], raster[80:90] = 0.2, 0.3   # a raster shadow that is too light
        cloud, shadow, cloud_pixels, shadow_pixels = compare_script.compare(raster, empty, traced, empty)
        self.assertAlmostEqual(cloud, 1.0)
        self.assertGreater(shadow, 1.8)
        self.assertEqual((cloud_pixels, shadow_pixels), (800, 400))

    def test_scene_variant_turns_the_sun_and_drops_clouds(self):
        source = (compare_script.SCENES / "CloudShowcase.luxscene").read_text(encoding="utf-8")
        text = compare_script.variant(source, -0.5, 1.0, False)
        self.assertNotIn("VolumetricCloudComponent", text)
        self.assertIn("Rotation: [-0.5, 1.0, 0]", text)
        self.assertIn("Tag: Ground", text)
        self.assertEqual(compare_script.variant(source, -0.5, 1.0, True).count("VolumetricCloudComponent"), 3)


if __name__ == "__main__":
    unittest.main()
