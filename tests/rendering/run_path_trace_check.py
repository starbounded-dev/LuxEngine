#!/usr/bin/env python3
"""GI1 automated checks for the path tracer, through the golden-capture harness (one editor launch each,
no manual interaction): the Cornell box shows colour bleeding, the white-furnace sphere disappears into its
uniform environment, and noise falls as samples grow.

    python tests/rendering/run_path_trace_check.py [--config release] [--keep]

Exits non-zero on the first failed assertion. Captures land in bin/golden/gi-check-*/ and are deleted
afterwards unless --keep (the M: drive is small).
"""

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from golden_compare import Capture  # noqa: E402


def capture(label, scene, options, config, frame):
    command = [sys.executable, str(ROOT / "tests/rendering/golden_run.py"), "--label", label, "--scenes", scene, "--config", config,
               "--options", options, "--frame", str(frame), "--perf-frames", "10", "--perf-warmup", "5", "--timeout", "600"]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    if result.returncode != 0 or " OK " not in result.stdout:
        print(result.stdout[-2000:], result.stderr[-1000:])
        raise SystemExit(f"capture {label} failed")
    cap = Capture(ROOT / "bin/golden" / label / f"{scene}.lximg")
    values = np.array(cap.values(), dtype=np.float64)
    image = values.reshape(cap.height, cap.width, cap.channels)[..., :3]
    return image / 255.0 if not cap.is_float() else image


def check(condition, message):
    print(("PASS: " if condition else "FAIL: ") + message)
    if not condition:
        raise SystemExit(1)


def noise(patch):
    """Std of the pixel minus its 5x5 local mean: high-frequency noise, ignoring smooth gradients."""
    from numpy.lib.stride_tricks import sliding_window_view
    gray = patch.mean(axis=2)
    local = sliding_window_view(gray, (5, 5)).mean(axis=(2, 3))
    centre = gray[2:-2, 2:-2]
    return float((centre - local).std())


def cloud_checks(args, labels):
    # Clouds. Captures are the linear accumulation (PTRawHDR) under a uniform sky of radiance 1, with nothing else in
    # front of the camera, so an absorbing cloud shows its own transmittance. PT_CloudAbsorbDouble is PT_CloudAbsorb with twice the
    # absorption strength: exp(-2 sigma d) = exp(-sigma d)^2 whatever the shape.
    def cloud(label, scene, samples, frame, extra=""):
        labels.append(label)
        return capture(label, scene, f"PathTracer=1,PathTracerFurnace=1,PTFurnaceL=1,PTRawHDR=1,PathTracerSamples={samples}{extra}",
                       args.config, frame)
    single = cloud("gi-check-cloud-t1", "PT_CloudAbsorb", 1024, 1100).mean(axis=2)
    double = cloud("gi-check-cloud-t2", "PT_CloudAbsorbDouble", 1024, 1100).mean(axis=2)
    inside = (single > 0.1) & (single < 0.9)
    check(inside.mean() > 0.05, f"the absorbing cloud covers part of the frame ({inside.mean():.3f})")
    error = float(double[inside].mean() / (single[inside] ** 2).mean())
    # Edge pixels average several path lengths, which raises E[T^2] slightly over E[T]^2.
    check(0.95 <= error <= 1.08, f"doubling the absorption squares the transmittance (ratio {error:.3f})")
    furnace = cloud("gi-check-cloud-furnace", "PT_CloudFurnace", 1024, 1100, ",PTCloudScatters=4096")
    worst = float(np.abs(furnace.mean(axis=2) - 1.0).mean())
    check(abs(float(furnace.mean()) - 1.0) < 0.01 and worst < 0.05,
          f"a non-absorbing cloud vanishes into a uniform sky (mean {float(furnace.mean()):.4f}, mean error {worst:.4f})")
    # The same sky with one scatter allowed: paths that need more are cut, so the cloud must show. Without this the
    # furnace check would also pass with no cloud at all.
    cut = cloud("gi-check-cloud-cut", "PT_CloudFurnace", 16, 150, ",PTCloudScatters=1").mean(axis=2)
    check(float(cut.min()) < 0.8, f"the furnace cloud is there: limiting it to one scatter darkens it (darkest {float(cut.min()):.3f})")
    # PT_CloudSky is only a camera, a sun, a sky and the environment cloud layers: no solid geometry, like PT_CloudAbsorb.
    sky = cloud("gi-check-cloud-sky", "PT_CloudSky", 16, 150, ",PTCloudScatters=1").mean(axis=2)
    covered = float((sky < 0.9).mean())
    check(covered > 0.05, f"the sky cloud layers are path traced with no geometry in the scene (covered {covered:.3f})")
    # Noise on the absorbing cloud: the furnace estimator is exact and has none.
    few = cloud("gi-check-cloud-n16", "PT_CloudAbsorb", 16, 150)
    many = cloud("gi-check-cloud-n256", "PT_CloudAbsorb", 256, 330)
    check(np.isfinite(many).all() and noise(many) < noise(few) * 0.6, f"cloud noise falls with samples ({noise(few):.4f} -> {noise(many):.4f})")
    foggy = cloud("gi-check-cloud-fog", "PT_CloudFurnace", 256, 330, ",PTFog=0.01:0:0:1,PTCloudScatters=4096")
    check(np.isfinite(foggy).all() and float(foggy.min()) >= 0.0, "fog and cloud together give finite, positive radiance")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", default="release")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--clouds", action="store_true", help="run only the cloud checks")
    args = parser.parse_args()
    labels = []
    try:
        if args.clouds:
            cloud_checks(args, labels)
            return
        # 1. Cornell box: red wall on the left, green on the right; their bounce tints the floor and boxes.
        labels.append("gi-check-cornell")
        cornell = capture(labels[-1], "GI_CornellBox", "PathTracer=1,PathTracerSamples=256", args.config, 330)
        h, w = cornell.shape[:2]
        def region(y0, y1, x0, x1):
            return cornell[int(h * y0):int(h * y1), int(w * x0):int(w * x1)].reshape(-1, 3).mean(axis=0)
        # The back wall next to the red / green walls picks up their colour (tone mapping compresses it, so compare the two sides).
        near_red = region(0.50, 0.58, 0.40, 0.42)
        near_green = region(0.50, 0.58, 0.595, 0.60)
        left_tint = near_red[0] - near_red[1]
        right_tint = near_green[0] - near_green[1]
        check(left_tint > 0.05 and right_tint < left_tint - 0.06,
              f"the back wall is red near the red wall and greener near the green wall (R-G: left {left_tint:.3f}, right {right_tint:.3f})")

        # 2. White furnace: an albedo-1 sphere in a uniform environment of radiance 1 must vanish into it.
        labels.append("gi-check-furnace")
        furnace = capture(labels[-1], "GI_Furnace", "PathTracer=1,PathTracerFurnace=1,PathTracerSamples=256,PathTracerBounces=8", args.config, 330)
        h, w = furnace.shape[:2]
        centre = furnace[h // 2 - 20:h // 2 + 20, w // 2 - 20:w // 2 + 20].reshape(-1, 3).mean(axis=0)
        corner = furnace[10:40, 10:40].reshape(-1, 3).mean(axis=0)
        ratio = float(centre.mean() / max(corner.mean(), 1e-6))
        # The BRDF is the engine's (Frostbite diffuse + GGX), which is not energy conserving at high roughness, so the
        # sphere is a little darker than a perfect furnace; far darker or brighter would be a bug.
        check(0.80 <= ratio <= 1.05, f"furnace sphere vs environment ratio {ratio:.3f} (centre {centre.round(3)}, env {corner.round(3)})")

        # 3. Convergence: 16x the samples cuts the noise to about a quarter (8-bit output adds a floor, so the bound is loose).
        labels.append("gi-check-n16")
        n16 = capture(labels[-1], "GI_CornellBox", "PathTracer=1,PathTracerSamples=16", args.config, 150)
        labels.append("gi-check-n256")
        n256 = capture(labels[-1], "GI_CornellBox", "PathTracer=1,PathTracerSamples=256", args.config, 330)
        h, w = n16.shape[:2]
        region = (slice(int(h * 0.34), int(h * 0.58)), slice(int(w * 0.42), int(w * 0.58)))
        ratio = noise(n256[region]) / max(noise(n16[region]), 1e-9)
        check(0.1 <= ratio <= 0.6, f"noise at 256 spp / noise at 16 spp = {ratio:.3f} (expected about 0.25)")
        # 4. Diff view: the heat map is not flat and the logged MAE / PSNR are sane.
        labels.append("gi-check-diff")
        diff = capture(labels[-1], "GI_CornellBox", "PathTracer=1,PathTracerDiff=1,PathTracerSamples=64", args.config, 300)
        check(float(diff.std()) > 0.05, f"diff heat map has structure (std {float(diff.std()):.3f})")
        log = (ROOT / "bin/golden" / labels[-1] / "GI_CornellBox.log").read_text(encoding="utf-8", errors="replace")
        match = re.findall(r"diff vs raster: MAE ([0-9.]+), PSNR ([0-9.]+) dB", log)
        check(bool(match), "the diff pass logged MAE / PSNR")
        mae, psnr = float(match[-1][0]), float(match[-1][1])
        check(0.005 < mae < 0.5 and 3.0 < psnr < 60.0, f"diff MAE {mae:.4f}, PSNR {psnr:.2f} dB are in range")
        # 5. Lightmaps: bake the Cornell box, then the raster frame is closer to the path-traced reference with the
        # lightmap than without it ("Diff Lightmap"), and colour bleeds onto the floor.
        sidecar = ROOT / "Editor/LuxSampleProject/Assets/Lightmaps/GI_CornellDark.lxlm"
        sidecar.unlink(missing_ok=True)
        labels.append("gi-check-bake")
        capture(labels[-1], "GI_CornellDark", "BakeLightmaps=128,Lightmaps=1", args.config, 330)
        check(sidecar.exists() and sidecar.stat().st_size > 1_000_000, f"the bake wrote its sidecar ({sidecar.stat().st_size if sidecar.exists() else 0} bytes)")
        maes = {}
        for use in ("0", "1"):
            labels.append(f"gi-check-diff-lm{use}")
            capture(labels[-1], "GI_CornellDark", f"PathTracer=1,PathTracerDiff=1,PathTracerSamples=128,Lightmaps={use}", args.config, 330)
            text = (ROOT / "bin/golden" / labels[-1] / "GI_CornellDark.log").read_text(encoding="utf-8", errors="replace")
            found = re.findall(r"diff vs raster: MAE ([0-9.]+)", text)
            check(bool(found), f"diff log present for Lightmaps={use}")
            maes[use] = float(found[-1])
        check(maes["1"] < maes["0"] * 0.9, f"lightmap lowers the error against the path tracer (MAE {maes['0']:.4f} -> {maes['1']:.4f})")
        sidecar.unlink(missing_ok=True)
        # 6. Realtime GI (probe volume): also closer to the path tracer than the raster frame alone ("Diff Realtime GI").
        gi = {}
        for use in ("0", "1"):
            labels.append(f"gi-check-diff-gi{use}")
            capture(labels[-1], "GI_CornellDark", f"PathTracer=1,PathTracerDiff=1,PathTracerSamples=128,RealtimeGI={use},Lightmaps=0", args.config, 330)
            text = (ROOT / "bin/golden" / labels[-1] / "GI_CornellDark.log").read_text(encoding="utf-8", errors="replace")
            found = re.findall(r"diff vs raster: MAE ([0-9.]+)", text)
            check(bool(found), f"diff log present for RealtimeGI={use}")
            gi[use] = float(found[-1])
        check(gi["1"] < gi["0"] * 0.92, f"realtime GI lowers the error against the path tracer (MAE {gi['0']:.4f} -> {gi['1']:.4f})")
        # 7. Ray-traced GI (per pixel, denoised): closer to the path tracer than the raster frame alone ("Diff RTGI").
        rt = {}
        for use in ("0", "1"):
            labels.append(f"gi-check-diff-rtgi{use}")
            capture(labels[-1], "GI_CornellDark", f"PathTracer=1,PathTracerDiff=1,PathTracerSamples=128,RTGI={use},Lightmaps=0", args.config, 330)
            text = (ROOT / "bin/golden" / labels[-1] / "GI_CornellDark.log").read_text(encoding="utf-8", errors="replace")
            found = re.findall(r"diff vs raster: MAE ([0-9.]+)", text)
            check(bool(found), f"diff log present for RTGI={use}")
            rt[use] = float(found[-1])
        check(rt["1"] < rt["0"] * 0.92, f"ray-traced GI lowers the error against the path tracer (MAE {rt['0']:.4f} -> {rt['1']:.4f})")
        # 8. Every area light shape lights the floor in the path tracer (disk, sphere, tube; the rect is the Cornell light).
        labels.append("gi-check-shapes")
        shapes = capture(labels[-1], "GI_AreaLights", "PathTracer=1,PathTracerSamples=256", args.config, 330)
        h, w = shapes.shape[:2]
        def mean(y0, y1, x0, x1):
            return float(shapes[int(h * y0):int(h * y1), int(w * x0):int(w * x1)].mean())
        corners = (mean(0.55, 0.60, 0.20, 0.24) + mean(0.55, 0.60, 0.76, 0.80)) / 2.0
        for name, box in (("disk", (0.30, 0.38, 0.29, 0.33)), ("sphere", (0.30, 0.38, 0.47, 0.51)), ("tube", (0.30, 0.38, 0.66, 0.70))):
            under = mean(*box)
            check(under > corners * 1.1, f"the {name} area light lights the floor under it ({under:.3f} vs {corners:.3f} at the corners)")
        # 9. Material textures: the textured floor shows texture detail and wood colour in the path tracer.
        labels.append("gi-check-textured")
        textured = capture(labels[-1], "GI_Textured", "PathTracer=1,PathTracerSamples=128", args.config, 330)
        h, w = textured.shape[:2]
        floor = textured[int(h * 0.80):int(h * 0.95), int(w * 0.20):int(w * 0.80)]
        check(float(floor.std()) > 0.03 and floor[..., 0].mean() > floor[..., 2].mean() * 1.15,
              f"the wood floor shows texture detail and a warm colour (std {float(floor.std()):.3f}, rgb {floor.reshape(-1, 3).mean(axis=0).round(3)})")

        wall = textured[int(h * 0.27):int(h * 0.50), int(w * 0.40):int(w * 0.70)]
        check(float(wall.std()) > 0.04, f"the triplanar-mapped brick wall repeats its texture instead of smearing it (std {float(wall.std()):.3f})")

        # 11. Skinned meshes are in the ray-traced scene: the posed biped is visible and orange in the path tracer.
        labels.append("gi-check-skinned")
        biped = capture(labels[-1], "LuxBipedWalk", "PathTracer=1,PathTracerSamples=48", args.config, 250)
        h, w = biped.shape[:2]
        body = biped[int(h * 0.38):int(h * 0.60), int(w * 0.47):int(w * 0.53)].reshape(-1, 3).mean(axis=0)
        check(body[0] > body[2] * 1.3, f"the skinned biped is in the path-traced frame (torso rgb {body.round(3)})")

        # 10. An .hdr sky: escaping rays see the HDR environment (the background has structure, not a flat colour).
        labels.append("gi-check-hdr")
        hdr = capture(labels[-1], "GI_HDRSky", "PathTracer=1,PathTracerSamples=64", args.config, 330)
        h, w = hdr.shape[:2]
        sky = hdr[int(h * 0.05):int(h * 0.40), int(w * 0.05):int(w * 0.95)]
        check(float(sky.std()) > 0.08, f"the HDR sky has structure in the path tracer (std {float(sky.std()):.3f})")
        cloud_checks(args, labels)
        print("All path tracer checks passed")
    finally:
        if not args.keep:
            for label in labels:
                shutil.rmtree(ROOT / "bin/golden" / label, ignore_errors=True)


if __name__ == "__main__":
    main()
