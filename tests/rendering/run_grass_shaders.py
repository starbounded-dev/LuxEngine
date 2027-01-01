"""Compile and validate all blade, plant, and grass shadow stages with the Vulkan SDK."""

import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "Editor/Resources/Shaders"
SDK = Path(os.environ["VULKAN_SDK"]) / "Bin"
STAGES = {"vert": "VERTEX", "frag": "FRAGMENT", "comp": "COMPUTE"}


def main():
    with tempfile.TemporaryDirectory(prefix="lux-grass-") as output:
        for shader in sorted(SHADERS.glob("Grass*.glsl")):
            for source in shader.read_text(encoding="utf8").split("#version")[1:]:
                stage = re.search(r"#pragma stage : (\w+)", source)[1]
                path = Path(output) / (shader.stem + "." + stage)
                binary = path.with_suffix(".spv")
                path.write_text("#version" + source.replace("#pragma stage : " + stage, ""))
                subprocess.run([
                    SDK / "glslc", "--target-env=vulkan1.2", "-O", "-D__GLSL__",
                    "-D__" + STAGES[stage] + "_STAGE__", "-I" + str(SHADERS / "Include/GLSL"),
                    "-I" + str(SHADERS / "Include/Common"), path, "-o", binary,
                ], check=True)
                subprocess.run([SDK / "spirv-val", "--target-env", "vulkan1.2", binary], check=True)
                print("PASS", path.name)


if __name__ == "__main__":
    main()
