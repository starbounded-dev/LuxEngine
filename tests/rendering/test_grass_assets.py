"""Validate grass presets and the blade and plant maps distributed with the editor."""
import json
from pathlib import Path
import re
import struct
import unittest

SAMPLES = Path(__file__).resolve().parents[2] / "Editor/Samples/GrassPlants"


class GrassAssets(unittest.TestCase):
    def check_map(self, name, width, height):
        data = (SAMPLES / name).read_bytes()
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n", name)
        self.assertEqual(struct.unpack_from(">IIBB", data, 16), (width, height, 8, 6), name)

    def test_detail_maps(self):
        presets = sorted(SAMPLES.glob("*.lgrass"))
        self.assertTrue(presets)
        for preset in presets:
            with self.subTest(preset=preset.name):
                text = preset.read_text(encoding="utf8")
                detail = re.search(r"^  BladeDetail: Grass/(\S+)$", text, re.M)
                self.assertIsNotNone(detail)
                self.check_map(detail[1], 64, 128)
                mesh = re.search(r"^  Mesh: (\S+)$", text, re.M)
                if mesh:
                    self.assertTrue(mesh[1].startswith("Meshes/Source/Plants/"))
                    self.assertTrue((SAMPLES / Path(mesh[1]).name).is_file())

    def test_plant_materials(self):
        for path in SAMPLES.glob("*.gltf"):
            with self.subTest(mesh=path.name):
                model = json.loads(path.read_text(encoding="utf8"))
                self.assertLessEqual(len(model["meshes"]), 4)
                for buffer in model["buffers"]:
                    self.assertEqual((SAMPLES / buffer["uri"]).stat().st_size, buffer["byteLength"])
                for material in model["materials"]:
                    self.assertEqual(material["alphaMode"], "MASK")
                    surface = material["pbrMetallicRoughness"]
                    for parameter, suffix in ((surface["baseColorTexture"], ".png"),
                                              (material["normalTexture"], "_Normal.png"),
                                              (surface["metallicRoughnessTexture"], "_ORM.png")):
                        texture = model["textures"][parameter["index"]]
                        name = model["images"][texture["source"]]["uri"]
                        self.assertEqual(name, material["name"] + suffix)
                        self.check_map(name, 512, 512)


if __name__ == "__main__":
    unittest.main()
