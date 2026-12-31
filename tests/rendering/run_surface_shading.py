#!/usr/bin/env python3
"""Check the renderer's sunlight, tangent frames and split-sum GLSL on the CPU with GLM.

    python tests/rendering/run_surface_shading.py
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "Editor/Resources/Shaders/Include/GLSL"
VENDOR = ROOT / "Core/vendor"

sys.path.insert(0, str(ROOT / "scripts"))
from run_with_msvc import msvc_env  # noqa: E402


def helpers():
    # The rest of PBR.glslh needs shader resources. Extract the arithmetic functions we exercise.
    source = (SHADERS / "QTangent.glslh").read_text(encoding="utf-8")
    pbr = (SHADERS / "PBR.glslh").read_text(encoding="utf-8")
    for name in ("LuxDielectricF0", "LuxSpecularIBLReflectance", "LuxDiscAlpha"):
        match = re.search(rf"^(?:vec3|float)\s+{name}\s*\(.*?^\}}", pbr, re.M | re.S)
        if not match:
            raise RuntimeError(f"Missing {name} in PBR.glslh")
        source += "\n" + match.group() + "\n"
    shadows = (SHADERS / "ShadowMapping.glslh").read_text(encoding="utf-8")
    for name in ("LuxShadowDepthGradient", "LuxShadowReceiverBias", "LuxShadowComparisonDepth",
                 "LuxShadowPlaneNormal", "LuxCascadeBlend"):
        match = re.search(rf"^(?:vec[23]|float)\s+{name}\s*\(.*?^\}}", shadows, re.M | re.S)
        if not match:
            raise RuntimeError(f"Missing {name} in ShadowMapping.glslh")
        source += "\n" + match.group() + "\n"
    resolve = (SHADERS.parents[1] / "PostProcessing/VisibilityResolve.glsl").read_text(encoding="utf-8")
    source += resolve[resolve.index("bool LuxVisibilityInterior"):resolve.index("float FetchDepth")]
    atmosphere = (SHADERS / "Atmosphere.glslh").read_text(encoding="utf-8")
    source += atmosphere[atmosphere.index("const float ATMOSPHERE_GROUND_RADIUS"):
                         atmosphere.index("vec2 AtmosphereMultiScatteringUV")]
    # GLSL decimal literals are floats. C++ would otherwise use doubles in GLM expressions.
    return re.sub(r"\b(\d+\.\d+(?:[eE][+-]?\d+)?|\d+[eE][+-]?\d+)\b", r"\1f", source)


CHECKS = r"""
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <glm/glm.hpp>
#include <Lux/Renderer/Sunlight.h>
#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

using namespace glm;
#include "helpers.h"

void Check(bool passed, const char* label)
{
	if (!passed)
	{
		std::fprintf(stderr, "FAIL: %s\n", label);
		std::exit(1);
	}
}

void CheckFrame(mat3 transform, const char* label)
{
	const vec3 n = normalize(vec3(1, 1, 1));
	const vec3 t = normalize(vec3(1, -1, 0));
	const vec3 expected = normalize(transpose(inverse(transform)) * n);
	for (float signUV : {-1.0f, 1.0f})
	{
		const mat3 frame = LuxWorldTangentFrame(transform, mat3(t, cross(n, t) * signUV, n));
		Check(length(normalize(frame[2]) - expected) < 1e-5f, label);
		Check(length(normalize(frame[0]) - normalize(transform * t)) < 1e-5f, label);
		Check(determinant(frame) * signUV * sign(determinant(transform)) > 0.0f, label);
	}
}

int main()
{
	using namespace Lux::PhysicalLight;
	Check(ATMOSPHERE_SUN_ILLUMINANCE == SkyReferenceIlluminance, "sky calibration");
	for (float turbidity : {1.0f, 2.0f, 6.0f, 20.0f})
	{
		for (int i = -100; i <= 100; ++i)
		{
			const float mu = i * 0.01f;
			const vec3 cpu = SunTransmittance(mu, turbidity, degrees(0.00935f));
			const vec3 gpuFormula = AtmosphereSunTransmittance(ATMOSPHERE_VIEW_HEIGHT, mu, AtmosphereHaze(turbidity));
			Check(length(cpu - gpuFormula) < 2e-5f, "CPU beam agrees with the atmosphere shader");
			Check(all(greaterThanEqual(cpu, vec3(0))) && all(lessThanEqual(cpu, vec3(1))), "passive atmosphere");
		}
	}
	const vec3 noon = SunTransmittance(1.0f, 2.0f, 0.53f);
	const vec3 sunset = SunTransmittance(sin(radians(5.0f)), 2.0f, 0.53f);
	Check(all(greaterThan(noon, sunset)) && sunset.r / sunset.b > noon.r / noon.b, "warmer, dimmer sunset");
	Check(all(lessThan(SunTransmittance(0.5f, 10.0f, 0.53f), SunTransmittance(0.5f, 2.0f, 0.53f))), "haze");
	Check(length(SunTransmittance(-0.1f, 2.0f, 0.53f)) == 0.0f, "planet occludes sun");
	Check(all(greaterThan(SunTransmittance(0.0f, 2.0f, 0.0f), vec3(0))), "point sun at the horizon");
	std::printf("PASS: 804 sky comparisons. Beam RGB at 90 degrees %.4f %.4f %.4f, 5 degrees %.4f %.4f %.4f\n",
		noon.r, noon.g, noon.b, sunset.r, sunset.g, sunset.b);

	// Check the effective GGX width against a numerical integration over the small-angle disc.
	for (float alpha : {0.0064f, 0.03f, 0.3f})
	{
		Check(abs(LuxDiscAlpha(alpha, 0.0f) - alpha) < 1e-7f, "delta light");
		const float slope = tan(radians(0.53f * 0.25f));
		const float effective = LuxDiscAlpha(alpha, slope * slope);
		double mean = 0.0;
		for (int i = 0; i < 1024; ++i)
		{
			const double r2 = slope * slope * (i + 0.5) / 1024.0;
			const double d = alpha * alpha + r2;
			mean += alpha * alpha / (d * d * 1024.0);
		}
		Check(std::abs(mean * effective * effective - 1.0) < 1e-5, "GGX solar disc peak");
	}
	std::puts("PASS: finite solar disc including zero angular size");

	const vec3 plane = normalize(vec3(2.0f, 3.0f, -1.0f));
	const vec2 grad = LuxShadowDepthGradient(plane, mat3(1.0f), 0.01f, 100.0f);
	Check(length(grad - vec2(0.0002f, -0.0003f)) < 1e-7f, "receiver slope and Y inversion");
	Check(length(grad - LuxShadowDepthGradient(-plane, mat3(1.0f), 0.01f, 100.0f)) < 1e-7f, "thin surface");
	const float bias = LuxShadowReceiverBias(0.01f, 100.0f);
	for (float x : {-24.0f, 0.0f, 24.0f})
	{
		for (float y : {-24.0f, 0.0f, 24.0f})
		{
			const float expected = 0.5f + x * 0.0002f - y * 0.0003f;
			const float compare = LuxShadowComparisonDepth(0.5f - bias, grad, vec2(x, y));
			Check(compare < expected - 0.0005f, "coplanar 2x2 footprint stays lit");
			Check(compare > expected - 0.001f, "10 cm blocker survives a wide kernel on a slope");
		}
	}
	Check(LuxCascadeBlend(9.0f, 10.0f, 2.0f) == 0.0f && LuxCascadeBlend(11.0f, 10.0f, 2.0f) == 1.0f,
		"cascade transition endpoints");
	Check(LuxCascadeBlend(10.0f, 10.0f, 2.0f) == 0.5f && LuxCascadeBlend(10.0f, 10.0f, 0.0f) == 0.0f,
		"cascade centre and disabled transition");
	Check(LuxShadowPlaneNormal(vec3(1,0,0), vec3(0,0,1), vec3(0,0,1)) == vec3(0,0,1), "silhouette fallback");
	std::puts("PASS: receiver-plane depth, thin surfaces, directional contact and cascade blending");

	Check(LuxVisibilityInterior(0.0f, vec4(0.0f)), "uniform background");
	Check(LuxVisibilityInterior(0.5f, vec4(0.43f, 0.51f, 0.49f, 0.57f)), "planar slope stays sharp");
	Check(!LuxVisibilityInterior(0.5f, vec4(0.5f, 0.5f, 0.5f, 0.0f)), "quarter-pixel edge");
	const float tolerance = LuxVisibilityTolerance(0.5f, vec4(0.5001f, 0.1f, 0.5002f, 0.0f));
	Check(tolerance > 0.0001f && tolerance < 0.0002f, "foreground slope ignores depth jumps");
	for (int count : {2, 4})
	{
		for (int i = 0; i <= count; ++i)
		{
			vec4 depth(0.5f);
			for (int k = 0; k < 4; ++k)
				if (k % count < i)
					depth[k] = 0.1f;
			const vec4 support = LuxVisibilityWeight(0.5f, depth, 0.1f, tolerance);
			Check(abs(dot(support, vec4(0.25f)) - static_cast<float>(i) / count) < 1e-5f, "2x and 4x coverage fractions");
			Check(length(LuxVisibilityWeight(0.5f, depth, 0.3f, tolerance)) == 0.0f, "unrelated layer cannot replace a sample");
			Check(length(LuxVisibilityWeight(0.5f, depth, 0.5f, tolerance)) == 0.0f, "do not blur the centre surface");
		}
	}
	Check(length(LuxVisibilityWeight(0.5f, vec4(0.50005f), 0.50005f, tolerance)) == 0.0f, "continuous slope");
	Check(length(LuxVisibilityWeight(0.5f, vec4(0.0f), 0.0f, tolerance) - vec4(1.0f)) < 1e-6f, "geometry to sky");
	Check(length(LuxVisibilityWeight(0.0f, vec4(0.5f), 0.5f, 1e-8f) - vec4(1.0f)) < 1e-6f, "sky to geometry");
	std::puts("PASS: 2x/4x visibility, sloped interiors, silhouettes and disjoint depth layers");

	CheckFrame(mat3(1.0f), "identity frame");
	CheckFrame(mat3(4,0,0, 0,1,0, 0,0,1), "stretched frame");
	CheckFrame(mat3(1,2,0, 0,1,0, 1,0,2), "sheared frame");
	CheckFrame(mat3(-2,0,0, 0,3,0, 0,0,1), "mirrored frame");
	const mat3 flat = LuxWorldTangentFrame(mat3(2,0,0, 0,3,0, 0,0,0), mat3(1.0f));
	Check(length(normalize(flat[2]) - vec3(0, 0, 1)) < 1e-5f, "flattened XY plane");
	std::puts("PASS: transformed normals, tangents and UV handedness");

	const vec3 f0 = LuxDielectricF0(0.5f);
	Check(length(f0 - vec3(0.04f)) < 1e-6f, "default dielectric F0");
	const vec3 metal(0.9f, 0.4f, 0.2f);
	Check(length(LuxSpecularIBLReflectance(metal, vec2(1, 0)) - metal) < 1e-6f, "normal incidence");
	Check(length(LuxSpecularIBLReflectance(metal, vec2(0, 1)) - vec3(1)) < 1e-6f, "grazing limit");

	Check(length(LuxSpecularIBLReflectance(metal, vec2(0.6f, 0.1f)) - vec3(0.64f, 0.34f, 0.22f)) < 1e-6f,
		"rough metal uses both scale and bias");

	// Renderer loads this LUT top-down. Its smooth row already integrates Schlick Fresnel.
	int width, height;
	auto* pixels = stbi_load("Editor/Resources/Renderer/BRDF_LUT.png", &width, &height, nullptr, 4);
	Check(pixels != nullptr, "read BRDF_LUT.png");
	for (int x = 0; x < width; ++x)
	{
		const float ndotv = (x + 0.5f) / width;
		const float bias = std::pow(1.0f - ndotv, 5.0f);
		const vec2 lut = vec2(pixels[4 * x], pixels[4 * x + 1]) / 255.0f;
		constexpr float k_ByteTolerance = 2.0f / 255.0f;
		Check(length(LuxSpecularIBLReflectance(f0, lut) - mix(f0, vec3(1), bias)) < k_ByteTolerance,
			"smooth dielectric reflects Fresnel once");
		Check(length(LuxSpecularIBLReflectance(vec3(1), lut) - vec3(1)) < k_ByteTolerance,
			"white furnace for a lossless mirror");
	}
	stbi_image_free(pixels);
	std::puts("PASS: dielectric and metal reflectance, grazing Fresnel and white furnace");
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="lux-surface-") as directory:
        out = Path(directory)
        (out / "helpers.h").write_text(helpers(), encoding="utf-8")
        source = out / "checks.cpp"
        source.write_text(CHECKS, encoding="utf-8")
        includes = [ROOT / "Core/Source", VENDOR / "glm", VENDOR / "stb/include"]
        if os.name == "nt":
            exe = out / "checks.exe"
            env = msvc_env()
            cl = shutil.which("cl", path=env.get("Path") or env.get("PATH"))
            if not cl:
                raise SystemExit("cl.exe missing from the MSVC environment")
            subprocess.run([cl, "/nologo", "/std:c++20", "/EHsc", "/utf-8",
                            *(f"/I{path}" for path in includes), source, f"/Fe:{exe}"],
                           check=True, cwd=out, env=env, creationflags=subprocess.BELOW_NORMAL_PRIORITY_CLASS)
        else:
            exe = out / "checks"
            subprocess.run(["c++", "-std=c++20", *(f"-I{path}" for path in includes), source, "-o", exe],
                           check=True, cwd=out)
        if exe.stat().st_mtime_ns < source.stat().st_mtime_ns:
            raise SystemExit("Surface test executable is stale")
        subprocess.run([exe], cwd=ROOT, check=True)


if __name__ == "__main__":
    main()
