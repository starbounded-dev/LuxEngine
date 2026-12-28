#!/usr/bin/env python3
"""Checks the cloud part of run_path_trace_check.py on made-up images, without launching anything.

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
import run_path_trace_check as script  # noqa: E402


def images(break_label=None, broken=None):
    """A fake capture(): a cloud with transmittance ramping across the frame, and a furnace whose noise falls with samples."""
    rng = np.random.default_rng(1)
    ramp = np.tile(np.linspace(0.05, 0.99, 128), (96, 1))[..., None].repeat(3, axis=2)

    def capture(label, scene, options, config, frame):
        if label == break_label:
            return broken(ramp)
        if label.endswith("t1"):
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
                ("gi-check-cloud-n256", lambda ramp: np.full_like(ramp, np.nan)),
                ("gi-check-cloud-fog", lambda ramp: ramp - 0.5)):              # negative radiance
            with self.subTest(label), self.assertRaises(SystemExit):
                self.run_checks(images(label, broken))


if __name__ == "__main__":
    unittest.main()
