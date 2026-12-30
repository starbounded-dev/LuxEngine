#!/usr/bin/env python3
"""Per-feature checks for the ray-tracing sampling work (issues #232-#240), through the golden-capture harness.
Each check flips one option, so a feature is verified on its own:

    python tests/rendering/make_rt_scenes.py                       # once: writes GI_PowerLights / GI_GlossyArea
    python tests/rendering/run_rt_sampling_check.py power [mis adaptive restir_di restir_gi denoise ...] [--config release] [--keep]

A feature passes when (1) with the option on, a converged image matches the converged baseline (unbiased features) or stays
within a stated tolerance (biased, opt-in ones), and (2) at equal low sample counts the error against a high-sample
reference is lower. Captures land in bin/golden/rt-check-*/ and are deleted afterwards unless --keep.
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from golden_compare import Capture  # noqa: E402

LABELS = []
# Set from the command line: extra golden_run.py arguments for every capture (synchronization validation, a longer timeout
# for Debug, a threading policy).
CAPTURE_ARGS = {"sync_validation": False, "timeout": 600, "threading": None}


def capture(tag, scene, options, config, frame, *, perf_frames=10, size=None, project=None, threading=None, user_data=None):
    label = f"rt-check-{tag}"
    LABELS.append(label)
    # NVIDIA NRD is the scene default for RTGI. Every check here measures the built-in filters, reuse or
    # denoiser unless it asks for NRD itself, so pin the default off.
    if "RTGINRD" not in options:
        options = f"{options},RTGINRD=0"
    command = [sys.executable, str(ROOT / "tests/rendering/golden_run.py"), "--label", label, "--scenes", scene, "--config", config,
               "--options", options, "--frame", str(frame), "--perf-frames", str(perf_frames), "--perf-warmup", "5",
               "--timeout", str(CAPTURE_ARGS["timeout"])]
    if CAPTURE_ARGS["sync_validation"]:
        command.append("--sync-validation")
    threading = threading or CAPTURE_ARGS["threading"]
    if size:
        command.extend(["--size", size])
    if project:
        command.extend(["--project", str(project)])
    if threading:
        command.extend(["--threading", threading])
    env = dict(os.environ, LUX_USER_DATA_DIR=str(user_data)) if user_data else None
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True)
    if result.returncode != 0 or " OK " not in result.stdout:
        print(result.stdout[-2000:], result.stderr[-1000:])
        raise SystemExit(f"capture {label} failed")
    return load_image(ROOT / "bin/golden" / label / f"{scene}.lximg")


def load_image(path):
    cap = Capture(path)
    values = np.array(cap.values(), dtype=np.float64)
    image = values.reshape(cap.height, cap.width, cap.channels)[..., :3]
    return image / 255.0 if not cap.is_float() else image


def check_path_tracing_settings(config):
    """#218: reopening a scene restores the path tracer mode, bounce limit and sample target."""
    from make_rt_scenes import SCENES

    scene = "GI_CornellBox"
    fixture = SCENES / f"{scene}.luxscene"
    saved = fixture.read_bytes()
    options = "Bloom=0,DOF=0,Lightmaps=0"
    trace = f"{options},PathTracer=1"
    frame = 160
    raster = capture("pt-settings-default", scene, options, config, frame)
    explicit = capture("pt-settings-explicit", scene, f"{trace},PathTracerBounces=3,PathTracerSamples=16", config, frame)
    short = capture("pt-settings-short", scene, f"{trace},PathTracerBounces=1,PathTracerSamples=16", config, frame)
    noisy = capture("pt-settings-noisy", scene, f"{trace},PathTracerBounces=3,PathTracerSamples=2", config, frame)
    try:
        fixture.write_bytes(saved.replace(b"Entities:", b"PathTracing:\n  Enabled: true\n  MaxBounces: 3\n  TargetSamples: 16\nEntities:", 1))
        restored = capture("pt-settings-restored", scene, options, config, frame)
        switched_off = capture("pt-settings-off", scene, f"{options},PathTracer=0", config, frame)
        fixture.write_bytes(saved.replace(b"Entities:", b"RayTracing:\n  PathTracerFogDensity: 0.15\nEntities:", 1))
        fogged = capture("pt-settings-fog", scene, options, config, frame)
        check(rmse(raster, fogged) > 0.005, "a reopened scene applies its stored ray tracing settings")
    finally:
        fixture.write_bytes(saved)
    error = rmse(explicit, restored)
    check(error < 0.001, f"reopened scene matches its explicit path tracing settings ({error:.4f} RMSE)")
    check(rmse(short, restored) > 0.005 and rmse(noisy, restored) > 0.005,
          "the stored bounce and sample limits measurably change the path-traced frame")
    check(rmse(raster, switched_off) < 0.001 and rmse(raster, restored) > 0.005,
          "legacy scenes render in raster mode and the path-tracer override remains available")
    report = ROOT / "bin/golden/rt-check-pt-settings-restored/scene-serializer-selftest.txt"
    check(report.read_text(encoding="utf-8").startswith("PASS"), "scene metadata and scene copy preserve the authored settings")


def read_log(tag, scene):
    return (ROOT / "bin/golden" / f"rt-check-{tag}" / f"{scene}.log").read_text(encoding="utf-8", errors="replace")


def rmse(a, b):
    return float(np.sqrt(np.mean((a - b) ** 2)))


def check(condition, message):
    print(("PASS: " if condition else "FAIL: ") + message)
    if not condition:
        raise SystemExit(1)


def check_validation(tag, scene):
    check(not re.search(r"VUID-|Validation Error:|SYNC-HAZARD", read_log(tag, scene)),
          f"{tag} passed Vulkan validation")


def spp(n):
    """Capture frame by which n samples have accumulated (one sample per frame plus start-up)."""
    return 120 + 2 * n


def check_power(config):
    """#232: power-weighted light choice. Same converged image, lower error at equal low spp (24 lights, 3 decades of power)."""
    scene = "GI_PowerLights"
    base = "PathTracer=1,PathTracerBounces=2"
    ref = capture("power-ref", scene, f"{base},PathTracerSamples=1024,PTPowerLights=1", config, spp(1024))
    uniform_conv = capture("power-uconv", scene, f"{base},PathTracerSamples=1024,PTPowerLights=0", config, spp(1024))
    check(rmse(ref, uniform_conv) < 0.02, f"converged power-sampled image matches the uniform one (RMSE {rmse(ref, uniform_conv):.4f})")
    uniform = capture("power-u8", scene, f"{base},PathTracerSamples=8,PTPowerLights=0", config, spp(8))
    power = capture("power-p8", scene, f"{base},PathTracerSamples=8,PTPowerLights=1", config, spp(8))
    eu, ep = rmse(uniform, ref), rmse(power, ref)
    check(ep < eu * 0.85, f"at 8 spp power sampling has lower error vs the reference (uniform {eu:.4f}, power {ep:.4f})")


def check_mis(config):
    """#233: MIS between light and BSDF sampling. Same converged image (no double counting), lower error at equal low spp."""
    scene = "GI_GlossyArea"
    base = "PathTracer=1,PathTracerBounces=2"
    ref = capture("mis-ref", scene, f"{base},PathTracerSamples=1024,PTMIS=0", config, spp(1024))
    mis_conv = capture("mis-conv", scene, f"{base},PathTracerSamples=1024,PTMIS=1", config, spp(1024))
    check(rmse(ref, mis_conv) < 0.02, f"converged MIS image matches the NEE-only one (RMSE {rmse(ref, mis_conv):.4f}; a double count would show here)")
    off = capture("mis-off8", scene, f"{base},PathTracerSamples=8,PTMIS=0", config, spp(8))
    on = capture("mis-on8", scene, f"{base},PathTracerSamples=8,PTMIS=1", config, spp(8))
    eo, em = rmse(off, ref), rmse(on, ref)
    check(em < eo * 0.9, f"at 8 spp MIS has lower error vs the reference (NEE only {eo:.4f}, MIS {em:.4f})")


def check_many_lights(config):
    """#256: with the same total power and geometry, scale from 24 to 288 lights."""
    from make_rt_scenes import SCENES, write_many_lights_scene

    few, many = "GI_LightScale24", "GI_LightScale288"
    saved = {}
    for scene in (few, many):
        fixture = SCENES / f"{scene}.luxscene"
        saved[fixture] = fixture.read_bytes() if fixture.exists() else None
    try:
        write_many_lights_scene(few, 1)
        write_many_lights_scene(many, 12)
        base = "PathTracer=1,PathTracerBounces=2,Bloom=0,DOF=0,PTMeshLights=0"
        few_reference = capture("ml-few-ref", few, f"{base},PathTracerSamples=512", config, spp(512))
        reference = capture("ml-many-ref", many, f"{base},PathTracerSamples=512", config, spp(512))
        energy_difference = abs(float(few_reference.mean()) - float(reference.mean()))
        check(energy_difference < 0.01 and rmse(few_reference, reference) < 0.04,
              f"splitting light power across 288 emitters preserves the converged image (mean delta {energy_difference:.4f})")

        low = capture("ml-nee4", many, f"{base},PathTracerSamples=4", config, spp(4))
        resampled = capture("ml-restir4", many, f"{base},PathTracerSamples=4,PTReSTIR=1", config, spp(4))
        raw_error, resampled_error = rmse(low, reference), rmse(resampled, reference)
        check(resampled_error < raw_error * 0.9,
              f"spatial reuse improves the 288-light image at four samples ({raw_error:.4f} -> {resampled_error:.4f})")

        timings = []
        for name, scene in (("ml-perf-few", few), ("ml-perf-many", many)):
            capture(name, scene, f"{base},PathTracerSamples=65536,PTReSTIR=1", config, 220, perf_frames=80)
            data = json.loads((ROOT / "bin/golden" / f"rt-check-{name}" / f"{scene}.perf.json").read_text(encoding="utf-8"))
            trace = data["passes"]["ReSTIRDI"]
            check(data["complete"] and trace["frames"] >= 75 and trace["gpuMs"] > 0.0, f"{scene} produced valid ReSTIR GPU timings")
            timings.append(trace["gpuMs"])
        check(timings[1] < timings[0] * 1.25, f"ReSTIR GPU cost stays close across 24 and 288 lights ({timings[0]:.3f} -> {timings[1]:.3f} ms)")
    finally:
        for path, content in saved.items():
            if content is None:
                path.unlink(missing_ok=True)
            else:
                path.write_bytes(content)


def check_mesh_lights(config):
    """#256: sample a small mesh emitter directly and compare energy against BSDF hits alone."""
    from make_rt_scenes import SCENES, write_mesh_emitter_scene

    scene = "GI_MeshEmitter"
    fixture = SCENES / f"{scene}.luxscene"
    saved = fixture.read_bytes() if fixture.exists() else None
    try:
        write_mesh_emitter_scene()
        base = "PathTracer=1,PathTracerBounces=1,Bloom=0,DOF=0"
        reference = capture("meshlight-bsdf-ref", scene, f"{base},PathTracerSamples=1024,PTMeshLights=0", config, spp(1024))
        converged = capture("meshlight-nee-ref", scene, f"{base},PathTracerSamples=512", config, spp(512))
        raw = capture("meshlight-bsdf4", scene, f"{base},PathTracerSamples=4,PTMeshLights=0", config, spp(4))
        sampled = capture("meshlight-nee4", scene, f"{base},PathTracerSamples=4", config, spp(4))
        restir = capture("meshlight-restir4", scene, f"{base},PathTracerSamples=4,PTReSTIR=1", config, spp(4))
        h, w = reference.shape[:2]
        floor = (slice(int(h * 0.54), int(h * 0.88)), slice(int(w * 0.2), int(w * 0.8)))
        expected, actual = float(reference[floor].mean()), float(converged[floor].mean())
        check(expected > 0.03 and abs(actual - expected) < expected * 0.1,
              f"direct mesh sampling preserves converged light on the floor ({expected:.4f} vs {actual:.4f})")
        old_error = rmse(raw[floor], reference[floor])
        traced_error = rmse(sampled[floor], reference[floor])
        restir_error = rmse(restir[floor], reference[floor])
        check(traced_error < old_error * 0.93,
              f"at four samples mesh-light MIS improves on BSDF hits ({old_error:.4f} -> {traced_error:.4f})")
        check(restir_error < old_error * 0.75,
              f"ReSTIR reuse further reduces four-sample mesh-emitter error ({old_error:.4f} -> {restir_error:.4f})")
    finally:
        if saved is None:
            fixture.unlink(missing_ok=True)
        else:
            fixture.write_bytes(saved)


def check_glass_light(config):
    """Next-event estimation through refractive glass must not count a light twice. A slab of IOR 1.5 lies between the light and
    the floor the camera sees. For an emissive mesh, BSDF hits alone (PTMeshLights=0) are the reference: the converged default
    (direct sampling plus MIS) must match it, where a straight shadow ray through the glass would add the light a second time.
    For a rect area light, MIS on (the refracted BSDF path) must match MIS off (one tinted straight shadow ray), which agree for
    a parallel slab."""
    from make_rt_scenes import SCENES, write_glass_light_scenes

    names = ("GI_GlassMeshLight", "GI_GlassAreaLight")
    saved = {name: (SCENES / f"{name}.luxscene").read_bytes() if (SCENES / f"{name}.luxscene").exists() else None for name in names}
    try:
        write_glass_light_scenes()
        base = "PathTracer=1,PTGlass=1,PathTracerBounces=4,Bloom=0,DOF=0,PathTracerSamples=1024"

        def centre_mean(image):
            h, w = image.shape[:2]
            return float(image[int(h * 0.2):int(h * 0.8), int(w * 0.2):int(w * 0.8)].mean())

        reference = centre_mean(capture("glass-mesh-bsdf", names[0], f"{base},PTMeshLights=0", config, spp(1024)))
        sampled = centre_mean(capture("glass-mesh-nee", names[0], base, config, spp(1024)))
        check(reference > 0.02 and abs(sampled - reference) < reference * 0.1,
              f"a mesh light behind refractive glass is counted once ({reference:.4f} BSDF only vs {sampled:.4f} with direct sampling)")
        straight = centre_mean(capture("glass-area-nee", names[1], f"{base},PTMIS=0", config, spp(1024)))
        refracted = centre_mean(capture("glass-area-mis", names[1], f"{base},PTMIS=1", config, spp(1024)))
        check(straight > 0.02 and abs(refracted - straight) < straight * 0.1,
              f"an area light behind a refractive slab is counted once ({straight:.4f} MIS off vs {refracted:.4f} MIS on)")
    finally:
        for name, data in saved.items():
            if data is None:
                (SCENES / f"{name}.luxscene").unlink(missing_ok=True)
            else:
                (SCENES / f"{name}.luxscene").write_bytes(data)


def check_adaptive(config):
    """#234: adaptive sampling. The sample-count heat map gives the effective samples per pixel; at that equal budget the
    adaptive image must beat plain progressive accumulation, and the saving must be real."""
    scene = "GI_CornellBox"
    base = "PathTracer=1,PathTracerBounces=3"
    ref = capture("ad-ref", scene, f"{base},PathTracerSamples=1024", config, spp(1024))
    adaptive = capture("ad-on", scene, f"{base},PathTracerSamples=256,PTAdaptive=0.04", config, spp(256))
    heat = capture("ad-heat", scene, f"{base},PathTracerSamples=256,PTAdaptive=0.04,PTHeat=1", config, spp(256)).mean()
    calibration = [(n, capture(f"ad-cal{n}", scene, f"{base},PathTracerSamples={n},PTHeat=1", config, spp(n)).mean()) for n in (64, 128, 256)]
    effective = float(np.interp(heat, [0.0] + [level for _, level in calibration], [0.0] + [n for n, _ in calibration]))
    check(effective <= 0.85 * 256, f"adaptive sampling traces fewer samples (about {effective:.0f} of 256 per pixel on average)")
    equal = capture("ad-equal", scene, f"{base},PathTracerSamples={max(int(effective), 4)}", config, spp(max(int(effective), 4)))
    ea, ee = rmse(adaptive, ref), rmse(equal, ref)
    check(ea < ee, f"at the same average sample count adaptive has lower error vs the reference (adaptive {ea:.4f}, uniform {ee:.4f})")


def check_restir_di(config):
    """#236: ReSTIR DI on the 24-light scene. Biased and opt-in, so the converged image only has to stay close to the unbiased
    reference; at a handful of samples the reservoir reuse must beat plain power-sampled next-event estimation."""
    scene = "GI_PowerLights"
    base = "PathTracer=1,PathTracerBounces=2"
    ref = capture("rd-ref", scene, f"{base},PathTracerSamples=1024", config, spp(1024))
    conv = capture("rd-conv", scene, f"{base},PathTracerSamples=256,PTReSTIR=1", config, spp(256))
    check(rmse(conv, ref) < 0.03, f"converged ReSTIR DI stays close to the unbiased reference (RMSE {rmse(conv, ref):.4f})")
    plain = capture("rd-nee4", scene, f"{base},PathTracerSamples=4", config, spp(4))
    restir = capture("rd-restir4", scene, f"{base},PathTracerSamples=4,PTReSTIR=1", config, spp(4))
    en, er = rmse(plain, ref), rmse(restir, ref)
    check(er < en * 0.85, f"at 4 spp ReSTIR DI has lower error vs the reference (plain NEE {en:.4f}, ReSTIR {er:.4f})")


def check_restir_gi(config):
    """#237: ReSTIR GI reuse for RTGI, on a scene whose floor is lit only by a bright wall patch (high-variance indirect light).
    With temporal accumulation off (RTGIHistory=1: what a moving camera sees) reuse must beat plain RTGI against the settled
    image, and the settled reuse image must stay close to the settled plain one."""
    scene = "GI_BounceSpot"
    base = "RTGI=1,Lightmaps=0"
    settled = capture("rg-settled", scene, base, config, 400)
    settled_reuse = capture("rg-settled-r", scene, f"{base},RTGIReuse=1", config, 400)
    check(rmse(settled_reuse, settled) < 0.01, f"settled reuse stays close to plain RTGI (RMSE {rmse(settled_reuse, settled):.4f})")
    plain1 = capture("rg-plain1", scene, f"{base},RTGIHistory=1", config, 400)
    reuse1 = capture("rg-reuse1", scene, f"{base},RTGIHistory=1,RTGIReuse=1", config, 400)
    ep, er = rmse(plain1, settled), rmse(reuse1, settled)
    check(er < ep * 0.8, f"without temporal accumulation reuse has lower error vs the settled image (plain {ep:.4f}, reuse {er:.4f})")


def check_denoise(config):
    """#238: spatiotemporal RTGI denoiser. After a camera sway (which makes the old filter restart its running mean every frame) the
    reprojected history must leave the image closer to the settled one, and a static camera must settle to the same image."""
    scene = "GI_BounceSpot"
    base = "RTGI=1,Lightmaps=0"
    sway = "CameraSway=0.12:150:190"  # back at the authored pose after frame 190
    ref = capture("dn-ref", scene, base, config, 1000)
    static = capture("dn-static", scene, f"{base},RTGIDenoise=1", config, 400)
    check(rmse(static, ref) < 0.01, f"a static camera settles to the plain RTGI image (RMSE {rmse(static, ref):.4f})")
    old = capture("dn-old", scene, f"{base},{sway}", config, 196)
    new = capture("dn-new", scene, f"{base},RTGIDenoise=1,{sway}", config, 196)
    eo, en = rmse(old, ref), rmse(new, ref)
    check(en < eo * 0.9, f"6 frames after the camera stops the denoiser is closer to the settled image (old filter {eo:.4f}, denoiser {en:.4f})")


def check_rtgi_upscale(config):
    """#258: measure the half-resolution trace, temporal filtering and edge-guided reconstruction."""
    size = "961x541"
    image_options = "Bloom=0,DOF=0,Lightmaps=0"
    base = f"{image_options},RTGI=1,RTGIDenoise=1,RTGIHistory=32"
    half = f"{base},RTGIHalfResolution=1"
    # No raster environment lighting. A path tracer bounce count of two includes the first diffuse bounce.
    compare_scene = "GI_CornellDark"
    reference = capture("up-pt", compare_scene, f"{image_options},PathTracer=1,PathTracerBounces=2,PathTracerSamples=256", config, spp(256), size=size)
    raster = capture("up-raster", compare_scene, image_options, config, 200, size=size)
    native = capture("up-native", compare_scene, base, config, 280, size=size)
    reconstruction = capture("up-reconstruction", compare_scene, half, config, 280, size=size)
    full_error, reduced_error = rmse(native, reference), rmse(reconstruction, reference)
    delta = rmse(reconstruction, native)
    check(reduced_error < rmse(raster, reference) and reduced_error < full_error + 0.015 and delta < 0.02,
          f"half-resolution GI retains the full-resolution improvement against the path tracer ({rmse(raster, reference):.4f} raster, {full_error:.4f} full, {reduced_error:.4f} half; {delta:.4f} full vs half)")

    scene = "GI_BounceSpot"
    full = capture("up-full", scene, base, config, 280, size=size, perf_frames=60)
    reduced = capture("up-half", scene, half, config, 280, size=size, perf_frames=60)

    # A full-period yaw returns to the authored view. It exposes fresh wall/floor pixels during the sway.
    sway = "CameraSway=0.18:150:190"
    moved = capture("up-sway", scene, f"{half},{sway}", config, 196, size=size)
    no_history = capture("up-sway-single", scene, f"{half},{sway},RTGIHistory=1", config, 196, size=size)
    moving_error, single_error = rmse(moved, reduced), rmse(no_history, reduced)
    check(moving_error < single_error * 0.9,
          f"temporal reprojection survives the camera sway and disocclusions ({single_error:.4f} single-frame, {moving_error:.4f} reprojected)")
    switched = capture("up-switch", scene, f"{half},RTGIFullResolutionAtFrame=200", config, 280, size=size)
    switch_error = rmse(switched, full)
    check(np.isfinite(switched).all() and switch_error < 0.015,
          f"switching to full resolution resets history and converges to the native image (RMSE {switch_error:.4f})")

    def timings(label):
        path = ROOT / "bin/golden" / f"rt-check-{label}" / f"{scene}.perf.json"
        data = json.loads(path.read_text(encoding="utf-8"))
        check(data["complete"] and "RTGITrace" in data["passes"], f"{label} completed RTGI GPU timings")
        return data["passes"]

    native_cost, half_cost = timings("up-full"), timings("up-half")
    check("RTGIUpscale" not in native_cost and "RTGIUpscale" not in timings("up-switch"),
          "full-resolution fallback does not dispatch the upscale pass")
    native_total = native_cost["RTGITrace"]["gpuMs"] + native_cost["RTGIFilter"]["gpuMs"]
    half_total = sum(half_cost[name]["gpuMs"] for name in ("RTGITrace", "RTGIFilter", "RTGIUpscale"))
    trace_full, trace_half = native_cost["RTGITrace"]["gpuMs"], half_cost["RTGITrace"]["gpuMs"]
    check(0 < trace_half < 0.75 * trace_full and half_total < 0.85 * native_total,
          f"half-resolution GI reduces trace time ({trace_full:.3f} -> {trace_half:.3f} ms) and total time ({native_total:.3f} -> {half_total:.3f} ms)")


def check_rtgi_orthographic(config):
    """Compare traced indirect light against raster on both sides of a parallel-ray view."""
    from run_path_tracing_samples import prepare_project

    scene = "PT_OpticalGallery"
    options = "PrimaryCamera=1,PathTracer=0,Bloom=0,DOF=0,Lightmaps=0,RTGINRD=0"
    gi = f"{options},RTGI=1,RTGIDenoise=1"
    captures = {}
    with TemporaryDirectory(prefix="ortho-rtgi-", dir=ROOT / "bin") as directory:
        project = prepare_project(Path(directory), (scene,), config)
        for name, settings in (("raster", f"{options},RTGI=0"), ("full", gi),
                               ("reuse", f"{gi},RTGIReuse=1"), ("half", f"{gi},RTGIHalfResolution=1")):
            tag = f"ortho-gi-{name}"
            captures[name] = capture(tag, scene, settings, config, 72, size="641x361", project=project)
            check_validation(tag, scene)
    raster = captures["raster"]
    height, width, _ = raster.shape
    rows = slice(height // 6, height * 5 // 6)
    side_columns = (slice(width // 8, width * 3 // 8), slice(width * 5 // 8, width * 7 // 8))
    for name in ("full", "reuse", "half"):
        image = captures[name]
        differences = [rmse(image[rows, cols], raster[rows, cols]) for cols in side_columns]
        check(np.isfinite(image).all() and min(differences) > 0.01,
              f"orthographic {name} RTGI lights both off-axis receiver regions ({differences[0]:.4f}, {differences[1]:.4f} RMSE)")
        blackout = np.mean((image.max(axis=-1) < 0.001) & (raster.max(axis=-1) > 0.05))
        check(blackout < 0.005, f"orthographic {name} RTGI preserves lit receivers ({blackout:.2%} black pixels)")
    delta = rmse(captures["half"], captures["full"])
    # The upscaler uses opaque raster receivers, so compare their striped back wall separately
    # from the transparent exhibits in the whole-frame difference.
    wall = np.s_[height // 12:height // 3, width // 8:width * 7 // 8]
    wall_delta = rmse(captures["half"][wall], captures["full"][wall])
    # The whole-frame limit covers the glass: only the full-resolution trace shades it, and GI is all of the ambient diffuse there.
    check(delta < 0.1 and wall_delta < 0.02,
          f"orthographic half-resolution reconstruction tracks full-resolution RTGI ({delta:.4f} frame, {wall_delta:.4f} opaque wall RMSE)")
    timings = ROOT / "bin/golden/rt-check-ortho-gi-half" / f"{scene}.perf.json"
    passes = json.loads(timings.read_text(encoding="utf-8"))["passes"]
    check(passes.get("RTGIUpscale", {}).get("gpuMs", 0.0) > 0.0, "orthographic RTGI dispatched the half-resolution upscaler")


def check_nrd(config):
    """#231: verify NRD dispatch, convergence and camera reprojection, or the SDK-free fallback."""
    scene = "GI_BounceSpot"
    size = "961x541"
    base = "RTGI=1,Bloom=0,DOF=0,Lightmaps=0"
    nrd = f"{base},RTGINRD=1"
    settled = capture("nrd-settled", scene, nrd, config, 280, size=size, perf_frames=40)
    log = read_log("nrd-settled", scene)
    path = ROOT / "bin/golden/rt-check-nrd-settled" / f"{scene}.perf.json"
    passes = json.loads(path.read_text(encoding="utf-8"))["passes"]
    active = "NRD RELAX diffuse active" in log
    check_validation("nrd-settled", scene)
    if os.environ.get("LUX_TEST_REQUIRE_NRD") == "1":
        check(active, "the packaged SDK initializes NRD RELAX diffuse")
    if not active:
        fallback = capture("nrd-fallback", scene, f"{base},RTGIDenoise=1", config, 280, size=size)
        check("RTGINRD" not in passes and rmse(settled, fallback) < 0.001,
              "the SDK-free build uses the built-in spatiotemporal denoiser")
        return

    check(passes.get("RTGINRD", {}).get("gpuMs", 0) > 0, "GPU timestamps verify the NRD dispatch")
    print(f"MEASURED: NRD and composite {passes['RTGINRD']['gpuMs']:.3f} ms")
    sway = "CameraSway=0.18:150:190"
    moved = capture("nrd-sway", scene, f"{nrd},{sway}", config, 196, size=size)
    check_validation("nrd-sway", scene)
    single = capture("nrd-single", scene, f"{base},RTGIHistory=1,{sway}", config, 196, size=size)
    moved_error, single_error = rmse(moved, settled), rmse(single, settled)
    check(np.isfinite(moved).all() and moved_error < single_error * 0.9,
          f"NRD reprojects motion and reduces error after a camera sway ({single_error:.4f} -> {moved_error:.4f} RMSE)")
    dark = "GI_CornellDark"
    raster = capture("nrd-raster", dark, "Bloom=0,DOF=0,Lightmaps=0", config, 200, size=size)
    diffuse = capture("nrd-diffuse", dark, nrd, config, 280, size=size)
    reference = capture("nrd-reference", dark, "PathTracer=1,PathTracerBounces=2,PathTracerSamples=256,Bloom=0,DOF=0,Lightmaps=0",
                        config, spp(256), size=size)
    raster_error, diffuse_error = rmse(raster, reference), rmse(diffuse, reference)
    check(diffuse_error < raster_error * 0.8,
          f"NRD preserves indirect diffuse against the path tracer ({raster_error:.4f} -> {diffuse_error:.4f} RMSE)")


def check_ray_reconstruction(config):
    """#231: Ray Reconstruction from real path trace guides, including motion."""
    scene = "GI_GlossyArea"
    size = "961x541"
    base = "PathTracer=1,PathTracerBounces=3,Bloom=0,DOF=0"
    rr = f"{base},PTRayReconstruction=1,PTReconstructionMode=0"
    reconstructed = capture("dlss-rr", scene, rr, config, 240, size=size, perf_frames=40)
    log = read_log("dlss-rr", scene)
    path = ROOT / "bin/golden/rt-check-dlss-rr" / f"{scene}.perf.json"
    passes = json.loads(path.read_text(encoding="utf-8"))["passes"]
    active = "DLSS Ray Reconstruction active" in log and "DLSS Ray Reconstruction failed" not in log
    check_validation("dlss-rr", scene)
    if os.environ.get("LUX_TEST_REQUIRE_DLSS") == "1":
        check(active, "the packaged SDK dispatches DLSS Ray Reconstruction")
    if not active:
        fallback = capture("dlss-fallback", scene, base, config, 240, size=size)
        check("RTDLSSRayReconstruction" not in passes and rmse(reconstructed, fallback) < 0.002,
              "the SDK-free build uses ordinary path tracing accumulation")
        return

    timing = passes.get("RTDLSSRayReconstruction", {}).get("gpuMs", 0)
    check(timing > 0, f"GPU timestamps measure Ray Reconstruction ({timing:.3f} ms)")
    noisy = capture("dlss-noisy", scene, f"{base},PathTracerSamples=1", config, 200, size=size)
    reference = capture("dlss-pt", scene, f"{base},PathTracerSamples=512", config, spp(512), size=size)
    raw_error, reconstructed_error = rmse(noisy, reference), rmse(reconstructed, reference)
    check(np.isfinite(reconstructed).all() and reconstructed_error < raw_error * 0.8,
          f"Ray Reconstruction improves one-sample glossy transport against the path tracer ({raw_error:.4f} -> {reconstructed_error:.4f} RMSE)")
    moved = capture("dlss-motion", scene, f"{rr},CameraSway=0.18:150:190", config, 196, size=size)
    check_validation("dlss-motion", scene)
    motion_error = rmse(moved, reference)
    check(np.isfinite(moved).all() and motion_error < raw_error * 0.9,
          f"Ray Reconstruction preserves glossy detail after camera movement ({raw_error:.4f} -> {motion_error:.4f} RMSE)")
    upscaled = capture("dlss-upscale", scene, f"{base},PTRayReconstruction=1,PTReconstructionMode=1", config, 240, size=size)
    check_validation("dlss-upscale", scene)
    upscale_error = rmse(upscaled, reference)
    check("active at 641x361 -> 961x541" in read_log("dlss-upscale", scene) and upscale_error < raw_error * 0.9,
          f"Ray Reconstruction upscales from the Quality trace size ({raw_error:.4f} -> {upscale_error:.4f} RMSE)")


def rt_lines(tag, scene):
    return [line for line in read_log(tag, scene).splitlines() if "[RT]" in line]


def check_compact(config):
    """#240: BLAS compaction. The static BLASes of Sponza shrink by a good margin and the image does not change."""
    import re
    scene = "AudioSponza"
    base = "PathTracer=1,PathTracerSamples=8"
    on = capture("cp-on", scene, f"{base},RTCompact=1", config, 600)
    off = capture("cp-off", scene, f"{base},RTCompact=0", config, 600)
    lines = [line for line in rt_lines("cp-on", scene) if "compacted" in line]
    check(bool(lines) and not [line for line in rt_lines("cp-off", scene) if "compacted" in line], "compaction runs with the option on and not with it off")
    match = re.search(r"([\d.]+) MiB -> ([\d.]+) MiB", lines[0])
    before, after = float(match.group(1)), float(match.group(2))
    check(after < before * 0.7, f"BLAS memory shrinks ({before:.2f} MiB -> {after:.2f} MiB)")
    check(rmse(on, off) < 0.005, f"the compacted scene renders the same (RMSE {rmse(on, off):.4f})")


def check_tlas(config):
    """#240: TLAS refit on transform-only changes (entities moving). Same image as rebuilding the TLAS every frame."""
    scene = "GI_CornellBox"
    base = "PathTracer=1,PathTracerSamples=1,MoveEntities=2"
    on = capture("tl-on", scene, f"{base},RTTLASUpdate=1", config, 300)
    off = capture("tl-off", scene, f"{base},RTTLASUpdate=0", config, 300)
    check(any("TLAS is refit" in line for line in rt_lines("tl-on", scene)), "the TLAS is refit in place for moving instances")
    check(not any("TLAS is refit" in line for line in rt_lines("tl-off", scene)), "with the option off the TLAS is rebuilt")
    check(rmse(on, off) < 0.005, f"the refit TLAS renders the same as a rebuilt one (RMSE {rmse(on, off):.4f})")


def check_refit(config):
    """#239: skinned BLAS refit. A pulsing bone changes the pose every frame; refit and rebuild must render the same."""
    scene = "RigPosed"
    base = "PathTracer=1,PathTracerSamples=1,PosePulse=40"
    on = capture("rf-on", scene, f"{base},RTRefit=1", config, 300)
    off = capture("rf-off", scene, f"{base},RTRefit=0", config, 300)
    check(any("refit in place" in line and "skinned" in line for line in rt_lines("rf-on", scene)), "a new pose refits the skinned BLAS")
    check(not any("skinned BLASes are refit" in line for line in rt_lines("rf-off", scene)), "with the option off every BLAS is rebuilt")
    check(rmse(on, off) < 0.005, f"the refit BLAS renders the same as a rebuilt one (RMSE {rmse(on, off):.4f})")
    for tag, label in (("rf-on", "RTBLASRefit"), ("rf-off", "RTBLASBuild")):
        allocations = [line for line in rt_lines(tag, scene) if "persistent BLAS scratch:" in line]
        check(len(allocations) == 1, f"{tag}: animated poses reuse one BLAS scratch allocation")
        perf_path = ROOT / "bin/golden" / f"rt-check-{tag}" / f"{scene}.perf.json"
        perf = json.loads(perf_path.read_text(encoding="utf-8"))
        timings = perf["passes"]
        check(all(timings.get(name, {}).get("gpuMs", 0) > 0 for name in (label, "RTPathTrace")),
              f"{tag}: timestamp queries measured BLAS work and the path tracer")
        trace_ms = timings["RTPathTrace"]["gpuMs"]
        primary_mrays = on.shape[0] * on.shape[1] / (1000 * trace_ms)
        print(f"MEASURED: {label} {timings[label]['gpuMs']:.3f} ms, path trace {trace_ms:.3f} ms ({primary_mrays:.1f} million primary rays/s)")


def check_sort(config):
    """#235: software ray sorting. Equivalence is the pass condition; the GPU time is a measurement, printed and recorded in the
    issue. On the RTX 4070 Ti it is ~30% SLOWER than the unsorted tracer (Sponza 2.9 -> 3.8 ms), so PathTracerRaySort stays off."""
    import json
    scene = "AudioSponza"
    base = "PathTracer=1,PathTracerSamples=100000,PathTracerBounces=8"
    off = capture("so-off", scene, base, config, 600)
    on = capture("so-on", scene, f"{base},PTSort=1", config, 600)
    check(rmse(on, off) < 0.001, f"the sorted tracer renders the same image (RMSE {rmse(on, off):.5f})")
    times = []
    for tag in ("so-off", "so-on"):
        perf = json.loads((ROOT / "bin/golden" / f"rt-check-{tag}" / f"{scene}.perf.json").read_text())
        times.append(perf["gpuStats"]["median"])
    print(f"MEASURED: GPU median {times[0]:.2f} ms unsorted, {times[1]:.2f} ms sorted ({times[1] / times[0]:.2f}x)")


def check_ser(config):
    """#254: the ray-tracing pipeline executes, agrees with compute, and remains opt-in."""
    scene = "GI_Lobes"
    options = "PathTracer=1,PathTracerBounces=4,PathTracerSamples=64"
    baseline = capture("ser-reference", scene, options, config, spp(64))
    reordered = capture("ser-on", scene, f"{options},PTSER=1", config, spp(64))
    log = read_log("ser-on", scene)
    if "shader execution reordering is unavailable on this device" in log:
        check(rmse(baseline, reordered) < 1e-6, "SER falls back to the compute image on unsupported hardware")
        print("SKIP: this device does not support hardware reordering")
        return

    ready = "shader execution reordering pipeline ready"
    check(ready in log and ready not in read_log("ser-reference", scene),
          "only the opt-in capture creates the shader execution reordering pipeline")
    error = rmse(baseline, reordered)
    check(error < 0.003, f"the ray pipeline matches compute at equal sample count (RMSE {error:.6f})")
    disabled = capture("ser-off", scene, f"{options},PTSER=0", config, spp(64))
    check(rmse(baseline, disabled) < 1e-6, "explicitly disabling SER preserves the compute image")


def diff_mae(tag, scene, options, config, frame):
    import re
    capture(tag, scene, options, config, frame)
    found = re.findall(r"diff vs raster: MAE ([0-9.]+)", read_log(tag, scene))
    check(bool(found), f"{tag}: the diff pass logged its MAE")
    return float(found[-1])


def check_env_sampling(config):
    """Next-event estimation toward the environment map lowers the noise without moving the converged image."""
    scene = "GI_HDRSky"
    base = "PathTracer=1,PathTracerBounces=3,RealtimeGI=0,Lightmaps=0,Bloom=0,DOF=0,PTFireflyClamp=0"

    def run(tag, mis, spp, frame):
        return capture(f"env-{tag}", scene, f"{base},PTMIS={mis},PathTracerSamples={spp}", config, frame)

    bsdf_only = run("ref", 0, 4096, 4300)
    reference = run("mis", 1, 4096, 4300)
    drift = float(np.abs(reference.mean((0, 1)) - bsdf_only.mean((0, 1))).max())
    check(drift < 0.004, f"both estimators converge to the same sky lighting (largest channel mean difference {drift:.5f})")
    off = rmse(run("off16", 0, 16, 200), reference)
    on = rmse(run("on16", 1, 16, 200), reference)
    check(on < off * 0.85, f"sky importance sampling lowers the 16 spp error (RMSE {off:.4f} -> {on:.4f})")


def check_lobes(config):
    """#241: clearcoat, sheen and anisotropy in the path tracer. On a no-sky scene with point lights the raster frame already has the
    lobes; the path tracer must agree with it better when it has them too, and a coated furnace sphere must not gain energy."""
    scene = "GI_Lobes"
    base = "PathTracer=1,PathTracerSamples=128,PathTracerBounces=2"
    raster = capture("lb-raster", scene, "", config, 330)
    off = capture("lb-off", scene, f"{base},PTLobes=0", config, 330)
    on = capture("lb-on", scene, f"{base},PTLobes=1", config, 330)
    h, w = raster.shape[:2]
    def band(x0, x1):
        return (slice(int(h * 0.33), int(h * 0.65)), slice(int(w * x0), int(w * x1)))
    for name, (x0, x1) in {"cloth (sheen)": (0.45, 0.55), "brushed (anisotropy)": (0.6, 0.75)}.items():
        region = band(x0, x1)
        eo, en = rmse(off[region], raster[region]), rmse(on[region], raster[region])
        check(en < eo * 0.85, f"{name}: the path tracer agrees better with the raster frame with the lobe (RMSE {eo:.4f} -> {en:.4f})")
    region = band(0.2, 0.8)
    check(rmse(on[region], raster[region]) <= rmse(off[region], raster[region]), "no lobe makes the sphere band worse overall")
    plain_off = capture("lb-plain-off", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16,PTLobes=0", config, spp(16))
    plain_on = capture("lb-plain-on", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16,PTLobes=1", config, spp(16))
    check(rmse(plain_on, plain_off) < 1e-6, f"a scene without lobed materials renders identically (RMSE {rmse(plain_on, plain_off):.7f})")
    furnace = capture("lb-furnace", "GI_FurnaceCoat", "PathTracer=1,PathTracerFurnace=1,PathTracerSamples=256,PathTracerBounces=8", config, 330)
    h, w = furnace.shape[:2]
    centre = furnace[h // 2 - 20:h // 2 + 20, w // 2 - 20:w // 2 + 20].reshape(-1, 3).mean(axis=0)
    corner = furnace[10:40, 10:40].reshape(-1, 3).mean(axis=0)
    ratio = float(centre.mean() / corner.mean())
    check(0.7 < ratio < 1.02, f"a clearcoated furnace sphere does not exceed the environment (ratio {ratio:.3f})")


def furnace_ratio(image):
    h, w = image.shape[:2]
    centre = image[h // 2 - 20:h // 2 + 20, w // 2 - 20:w // 2 + 20].reshape(-1, 3).mean(axis=0)
    corner = image[10:40, 10:40].reshape(-1, 3).mean(axis=0)
    return float(centre.mean() / corner.mean())


_TONE = []


def tone_curve(config):
    """The captures are tone mapped. Measure the display value of a uniform furnace of known radiance, once, so a measured pixel can be
    turned back into linear radiance: returns (display values ascending, radiances)."""
    if not _TONE:
        pairs = []
        for level in (1.0, 0.75, 0.5, 0.35, 0.25, 0.15, 0.08):
            image = capture(f"tone-{level}", "GI_FogEmpty", f"PathTracer=1,PathTracerFurnace=1,PathTracerSamples=8,PTFurnaceL={level}", config, spp(8))
            h, w = image.shape[:2]
            pairs.append((float(image[h // 2 - 20:h // 2 + 20, w // 2 - 20:w // 2 + 20].mean()), level))
        pairs.sort()
        _TONE.extend(pairs)
    return _TONE


def linear_radiance(config, display):
    table = tone_curve(config)
    return float(np.interp(display, [d for d, _ in table], [r for _, r in table]))


def linear_centre(config, image):
    """Linear radiance of the image centre (the furnace environment is radiance 1), through the measured tone curve."""
    h, w = image.shape[:2]
    return linear_radiance(config, float(image[h // 2 - 20:h // 2 + 20, w // 2 - 20:w // 2 + 20].mean()))


def check_glass(config):
    """#242: glass. A no-absorption dielectric sphere in a white furnace vanishes (more completely than the 0.87 diffuse sphere), an
    absorbing slab with an invisible interface transmits exp(-sigma d), and glass off makes the sphere an opaque grey ball."""
    base = "PathTracer=1,PathTracerFurnace=1,PathTracerSamples=256,PathTracerBounces=24"
    ratio = furnace_ratio(capture("gl-furnace", "GI_GlassFurnace", base, config, 330))
    check(0.97 < ratio < 1.03, f"a glass sphere in the white furnace vanishes (ratio {ratio:.3f})")
    slab = furnace_ratio(capture("gl-slab", "GI_GlassSlab", base, config, 330))
    slab_image = capture("gl-slab-lin", "GI_GlassSlab", base, config, 330)
    slab = linear_centre(config, slab_image)
    linear_colour = ((0.5 + 0.055) / 1.055) ** 2.4  # the material's attenuation colour 0.5 is sRGB; the row holds it linear
    expected = linear_colour ** 0.5  # attenuation distance 1 m, slab thickness 0.5 m
    check(abs(slab - expected) < 0.03, f"an absorbing slab transmits exp(-sigma d) in linear radiance ({slab:.3f}, expected {expected:.3f})")
    solid = furnace_ratio(capture("gl-slab-off", "GI_GlassSlab", f"{base},PTGlass=0", config, 330))
    check(solid > 0.9, f"with glass off the slab is an opaque white block that absorbs nothing (ratio {solid:.3f})")
    plain_off = capture("gl-plain-off", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16,PTGlass=0", config, spp(16))
    plain_on = capture("gl-plain-on", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16,PTGlass=1", config, spp(16))
    check(rmse(plain_on, plain_off) < 1e-6, f"a scene without glass renders identically (RMSE {rmse(plain_on, plain_off):.7f})")


def check_rough_glass(config):
    """The same sphere loses grid edge contrast when only its dielectric roughness changes."""
    from run_path_tracing_samples import prepare_project

    scene = "PT_OpticalGallery"
    options = ("PrimaryCamera=1,PathTracer=1,PTGlass=1,PathTracerSamples=128,"
               "PathTracerBounces=8,Bloom=0,DOF=0,Lightmaps=0")
    with TemporaryDirectory(prefix="rough-glass-", dir=ROOT / "bin") as directory:
        root = Path(directory)
        project = prepare_project(root, (scene,), config)
        material = root / "Assets/Materials/RenderFeatures/RF_GlassBall_Frosted.lmat"
        text = material.read_text(encoding="utf-8")
        check("Roughness: 0.25" in text, "the frosted sample uses roughness 0.25")
        capture_args = {"project": project, "size": "640x360", "user_data": root / "UserData"}
        frosted = capture("glass-frosted", scene, options, config, spp(128), **capture_args)
        material.write_text(text.replace("Roughness: 0.25", "Roughness: 0.02", 1), encoding="utf-8")
        smooth = capture("glass-smooth-control", scene, options, config, spp(128), **capture_args)
        check_validation("glass-frosted", scene)
        check_validation("glass-smooth-control", scene)

    def horizontal_edge_contrast(image):
        # The grid is seen through the middle of the right-hand sphere. Smooth vertically
        # before measuring horizontal edges so Monte Carlo noise contributes less to the measurement.
        luminance = image[185:213, 360:406] @ np.array([0.2126, 0.7152, 0.0722])
        filtered = (luminance[:-2] + 2.0 * luminance[1:-1] + luminance[2:]) * 0.25
        return float(np.percentile(np.abs(filtered[:, 2:] - filtered[:, :-2]), 90))

    check(np.isfinite(smooth).all() and np.isfinite(frosted).all(), "both dielectric renders have finite pixels")
    sharp, blurred = horizontal_edge_contrast(smooth), horizontal_edge_contrast(frosted)
    check(sharp > 0.02 and blurred < sharp * 0.9,
          f"frosting blurs the same transmitted grid edges ({sharp:.4f} to {blurred:.4f})")
    unchanged = rmse(smooth[185:213, 234:279], frosted[185:213, 234:279])
    check(unchanged < 0.01, f"the neighboring clear sphere stays sharp (RMSE {unchanged:.4f})")


def check_glass_shadow(config):
    """#252: shadow rays pass through glass. The floor in the shadow of a red-tinted plate is lit red with glass on, and as dark as an
    opaque plate's shadow with glass off."""
    scene = "GI_GlassShadow"
    base = "PathTracer=1,PathTracerSamples=128,PathTracerBounces=2"
    on = capture("gs-on", scene, base, config, 330)
    off = capture("gs-off", scene, f"{base},PTGlass=0", config, 330)
    red = lambda im: (im[..., 0] > 1.8 * im[..., 1]) & (im[..., 0] > 1.8 * im[..., 2]) & (im[..., 0] > 0.05)
    mask = red(on)
    check(int(mask.sum()) > 500, f"the shadow of the red plate is a red region ({int(mask.sum())} red pixels)")
    check(int(red(off).sum()) < 50, f"with glass off the plate casts no coloured shadow ({int(red(off).sum())} red pixels)")
    check(float(on[mask][:, 0].mean()) > float(off[mask][:, 0].mean()) * 1.25, f"the red shadow gets more red light than under an opaque plate (red {float(on[mask][:, 0].mean()):.3f} vs opaque {float(off[mask][:, 0].mean()):.3f})")


def check_fog(config):
    """#243: volumetrics, analytically. A purely absorbing fog sphere transmits exp(-sigma * chord); an albedo-1 scattering fog in a
    uniform environment changes nothing (white furnace); no fog renders identically."""
    import math
    scene = "GI_FogEmpty"
    base = "PathTracer=1,PathTracerFurnace=1,PathTracerSamples=256,PathTracerBounces=32"
    sigma, radius = 0.25, 2.0
    absorbing = capture("fg-abs", scene, f"{base},PTFog={sigma}:{radius}:0:0", config, 330)
    ratio = linear_centre(config, absorbing)
    expected = math.exp(-sigma * 2.0 * radius)
    check(abs(ratio - expected) < 0.03, f"a purely absorbing fog sphere transmits exp(-sigma d) (ratio {ratio:.3f}, expected {expected:.3f})")
    scattering = linear_centre(config, capture("fg-scat", scene, f"{base},PTFog=0.5:{radius}:0.4:1", config, 330))
    check(abs(scattering - 1.0) < 0.03, f"an albedo-1 fog in a uniform environment vanishes (ratio {scattering:.3f})")
    glow = "PathTracer=1,PathTracerSamples=128,PathTracerBounces=4"
    lit = capture("fg-light", "GI_FogLight", f"{glow},PTFog=0.4:2:0:1", config, 330)
    dark = capture("fg-dark", "GI_FogLight", glow, config, 330)
    h, w = lit.shape[:2]
    centre = float(lit[h // 2 - 20:h // 2 + 20, w // 2 - 20:w // 2 + 20].mean())
    rim = float(lit[h // 2 - 20:h // 2 + 20, int(w * 0.5 + h * 0.18):int(w * 0.5 + h * 0.18) + 40].mean())
    check(centre > 0.1 and float(dark.mean()) < 0.02, f"a lamp inside fog glows (centre {centre:.3f}) where the same scene without fog is black ({float(dark.mean()):.3f})")
    check(centre > rim * 1.5, f"the glow falls off away from the lamp (centre {centre:.3f}, off to the side {rim:.3f})")
    plain_off = capture("fg-plain", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16", config, spp(16))
    plain_zero = capture("fg-zero", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16,PTFog=0:0:0:1", config, spp(16))
    check(rmse(plain_zero, plain_off) < 1e-6, f"fog density 0 renders identically (RMSE {rmse(plain_zero, plain_off):.7f})")


def check_fog_sun(config):
    """#250: bounded fog extinguishes the directional light before it reaches a clear line of sight."""
    import math

    scene = "GI_FogSun"
    density, radius = 0.55, 0.65
    expected = math.exp(-density * 2 * radius)
    modes = (
        ("path", "PathTracer=1,PathTracerSamples=128,PathTracerBounces=1", spp(128)),
        ("restir", "PathTracer=1,PathTracerSamples=128,PathTracerBounces=1,PTReSTIR=1", spp(128)),
        ("raster", "PathTracer=0,Lightmaps=0,RealtimeGI=0,RTGI=0", 120),
    )
    ratios = {}
    for label, mode, frame in modes:
        options = f"{mode},Bloom=0"
        plain = capture(f"fsun-{label}-off", scene, options, config, frame)
        through = capture(f"fsun-{label}-on", scene, f"{options},PTFog={density}:{radius}:0:0:0:1.5:0", config, frame)
        clear = linear_centre(config, plain)
        check(0.18 < clear < 0.95, f"{label}: the clear sunlit patch is inside the calibrated range ({clear:.3f})")
        ratio = linear_centre(config, through) / clear
        ratios[label] = ratio
        check(abs(ratio - expected) < 0.055,
              f"{label}: bounded fog attenuates sunlight by its chord length (ratio {ratio:.3f}, expected {expected:.3f})")

        out_of_path = capture(f"fsun-{label}-miss", scene, f"{options},PTFog={density}:{radius}:0:0:40:1.5:0", config, frame)
        check(rmse(plain, out_of_path) < 1e-6, f"{label}: a fog sphere outside the sun and camera rays leaves the image unchanged")

    check(max(ratios.values()) - min(ratios.values()) < 0.02, f"all three paths agree on fog transmittance ({ratios})")


def check_fog_gi(config):
    """#250: fog attenuates indirect light. Measure each GI method where the unoccluded camera sees almost no raster direct light."""
    scene = "GI_CornellDark"
    base = "Lightmaps=0,Bloom=0"
    direct = capture("fgi-direct", scene, f"{base},RealtimeGI=0,RTGI=0", config, 400)
    dark = direct.max(axis=-1) < 0.02
    for label, mode in (("probes", "RealtimeGI=1,RTGI=0"), ("rtgi", "RealtimeGI=0,RTGI=1")):
        options = f"{base},{mode}"
        off = capture(f"fgi-{label}-off", scene, options, config, 400)
        on = capture(f"fgi-{label}-on", scene, f"{options},PTFog=0.6:0:0:0", config, 400)
        zero = capture(f"fgi-{label}-zero", scene, f"{options},PTFog=0:0:0:0", config, 400)
        indirectly_lit = dark & (off.mean(axis=-1) > 0.04)
        check(int(indirectly_lit.sum()) > 500, f"the {label} light reaches {int(indirectly_lit.sum())} pixels in direct shadow")
        clear, fogged = float(off[indirectly_lit].mean()), float(on[indirectly_lit].mean())
        check(fogged < clear * 0.8, f"fog darkens the {label} light in the direct shadow ({clear:.4f} -> {fogged:.4f})")
        check(rmse(zero, off) < 1e-4, f"fog density 0 leaves the {label}-lit frame unchanged")


def check_sss(config):
    """#244: subsurface scattering. An albedo-1 random-walk sphere in the white furnace vanishes; a thin slab lit only from behind glows
    on its front face with the walk and stays black without it; a scene without subsurface materials renders identically."""
    furnace = furnace_ratio(capture("ss-furnace", "GI_SSSFurnace", "PathTracer=1,PathTracerFurnace=1,PathTracerSamples=256,PathTracerBounces=96", config, 330))
    check(0.95 < furnace < 1.04, f"a subsurface sphere in the white furnace vanishes (ratio {furnace:.3f})")
    options = "PathTracer=1,PathTracerSamples=256,PathTracerBounces=96"
    lit = capture("ss-lit", "GI_SSSBacklit", options, config, 330)
    dark = capture("ss-dark", "GI_SSSBacklit", f"{options},PTSSS=0", config, 330)
    h, w = lit.shape[:2]
    centre = (slice(h // 2 - 40, h // 2 + 40), slice(w // 2 - 40, w // 2 + 40))
    check(float(lit[centre].mean()) > 0.05 and float(dark[centre].mean()) < 0.02, f"light reaches the front of a thin slab through the material ({float(lit[centre].mean()):.3f}) and not without it ({float(dark[centre].mean()):.3f})")
    plain_off = capture("ss-plain-off", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16,PTSSS=0", config, spp(16))
    plain_on = capture("ss-plain-on", "GI_CornellBox", "PathTracer=1,PathTracerSamples=16,PTSSS=1", config, spp(16))
    check(rmse(plain_on, plain_off) < 1e-6, f"a scene without subsurface materials renders identically (RMSE {rmse(plain_on, plain_off):.7f})")


def check_reflections(config):
    """#245: ray-traced reflections replace SSR (they trace the same surfaces). On a no-sky scene with a polished floor the frame with them
    must be closer to the path tracer than the raster frame with screen-space reflections."""
    scene = "GI_Mirror"
    reference = capture("rr-pt", scene, "PathTracer=1,PathTracerSamples=256,PathTracerBounces=4", config, spp(256))
    raster = capture("rr-raster", scene, "", config, 330)
    traced = capture("rr-on", scene, "RTReflections=1", config, 330)
    h, w = raster.shape[:2]
    floor_band = (slice(int(h * 0.62), int(h * 0.95)), slice(int(w * 0.15), int(w * 0.85)))
    er, et = rmse(raster[floor_band], reference[floor_band]), rmse(traced[floor_band], reference[floor_band])
    check(et < er * 0.8, f"on the polished floor the frame agrees better with the path tracer with ray-traced reflections (RMSE {er:.4f} -> {et:.4f})")
    sphere_top = (slice(int(h * 0.25), int(h * 0.5)), slice(int(w * 0.4), int(w * 0.6)))
    check(rmse(traced[sphere_top], raster[sphere_top]) < 0.01, "pixels that reflect nothing (the sphere itself) are untouched")
    off = capture("rr-off", scene, "RTReflections=0", config, 330)
    check(rmse(off, raster) < 1e-6, f"with the option off the raster frame is unchanged (RMSE {rmse(off, raster):.7f})")


def check_reflection_sky(config):
    """#251: under a bright sky a reflection ray that hits geometry replaces the sky reflection. With the replacement the polished floor
    agrees better with the path tracer than the old add-on; a single ray on the mirror floor matches the default ray count."""
    scene = "GI_MirrorSky"
    reference = capture("rk-pt", scene, "PathTracer=1,PathTracerSamples=256,PathTracerBounces=4", config, spp(256))
    old = capture("rk-old", scene, "RTReflections=1,RTReflEnv=0", config, 330)
    new = capture("rk-new", scene, "RTReflections=1,RTReflEnv=1", config, 330)
    h, w = old.shape[:2]
    band = (slice(int(h * 0.62), int(h * 0.95)), slice(int(w * 0.15), int(w * 0.85)))
    eo, en = rmse(old[band], reference[band]), rmse(new[band], reference[band])
    check(en < eo * 0.9, f"replacing the sky reflection is closer to the path tracer under a bright sky (RMSE {eo:.4f} -> {en:.4f})")
    one = capture("rk-1", scene, "RTReflections=1,RTReflRays=1", config, 330)
    check(rmse(one[band], new[band]) < 0.02, f"one ray on the mirror floor matches the default count (RMSE {rmse(one[band], new[band]):.4f})")
    unfiltered = capture("rk-unfiltered", scene, "RTReflections=1,RTReflDenoise=0", config, 330)
    check(rmse(unfiltered[band], new[band]) < 1e-6, "the rough-reflection denoiser leaves the mirror floor unchanged")


def check_rough_reflection(config):
    """#251: denoise a rough reflection of a small emitter and verify the adaptive budget on the same rough surface."""
    scene = "GI_RoughReflection"
    base = "RTReflections=1,Bloom=0,DOF=0,RTReflRays=4"
    reference = capture("rrrough-ref", scene, "PathTracer=1,PathTracerSamples=512,PathTracerBounces=3,Bloom=0,DOF=0", config, spp(512))
    raw = capture("rrrough-raw", scene, f"{base},RTReflDenoise=0", config, 330)
    filtered = capture("rrrough-filter", scene, f"{base},RTReflDenoise=1", config, 330)
    h, w = raw.shape[:2]
    floor = (slice(int(h * 0.57), int(h * 0.96)), slice(int(w * 0.22), int(w * 0.78)))
    raw_error = rmse(raw[floor], reference[floor])
    filter_error = rmse(filtered[floor], reference[floor])
    check(filter_error < raw_error * 0.85,
          f"filtering the rough reflection reduces error against the path tracer ({raw_error:.4f} -> {filter_error:.4f})")

    def trace_time(tag, options):
        capture(tag, scene, options, config, 330, perf_frames=60)
        perf = json.loads((ROOT / "bin/golden" / f"rt-check-{tag}" / f"{scene}.perf.json").read_text(encoding="utf-8"))
        check(perf["complete"] and perf["passes"]["RTReflectionsPass"]["frames"] >= 50, "reflection GPU timing contains steady-state samples")
        return perf["passes"]["RTReflectionsPass"]["gpuMs"]

    timing = "RTReflections=1,RTReflRays=16,RTReflDenoise=0,Bloom=0,DOF=0"
    fixed = trace_time("rrrough-fixed-budget", f"{timing},RTReflBudget=0")
    adaptive = trace_time("rrrough-adaptive-budget", f"{timing},RTReflBudget=1")
    check(adaptive < fixed * 0.85, f"the roughness budget reduces trace GPU time ({fixed:.3f} -> {adaptive:.3f} ms)")


def check_shadows(config):
    """#246: ray-traced directional shadows replace the cascades. The sun's shadow distance is 3 m, so the cascades end before the box and
    sphere (10 m away) and the raster frame has no shadows there; the ray-traced mask has no range limit and must match the path tracer far
    better. The option off must leave the raster frame identical."""
    scene = "GI_Shadows"
    reference = capture("rs-pt", scene, "PathTracer=1,PathTracerSamples=256,PathTracerBounces=2", config, spp(256))
    raster = capture("rs-raster", scene, "", config, 330)
    traced = capture("rs-on", scene, "RTShadows=1", config, 330)
    h, w = raster.shape[:2]
    lit = (slice(int(h * 0.82), int(h * 0.95)), slice(int(w * 0.3), int(w * 0.7)))
    shadowed = (slice(int(h * 0.38), int(h * 0.66)), slice(int(w * 0.33), int(w * 0.7)))

    def normalised(image):
        """Each renderer's own lit floor is its unit, so the comparison is about the shadows, not the overall light level."""
        return image / max(float(np.median(image[lit])), 1e-6)

    r, t, p = normalised(raster), normalised(traced), normalised(reference)
    er, et = rmse(r[shadowed], p[shadowed]), rmse(t[shadowed], p[shadowed])
    check(et < er * 0.6, f"around the shadows the frame agrees better with the path tracer with ray-traced shadows (RMSE {er:.4f} -> {et:.4f})")
    off = capture("rs-off", scene, "RTShadows=0", config, 330)
    check(rmse(off, raster) < 1e-6, f"with the option off the raster frame is unchanged (RMSE {rmse(off, raster):.7f})")


def check_debug(config):
    """#247: per-pixel debug views. Inside the room (the empty surround has no paths), more allowed bounces or rays turn the heat ramp from
    blue toward green/red (the blue channel falls); the noise view's blue channel rises as samples accumulate; the normal image is
    shown with the view off."""
    scene = "GI_CornellBox"

    def blue(tag, options, frame):
        image = capture(tag, scene, f"PathTracer=1,{options}", config, frame)
        h, w = image.shape[:2]
        return float(image[int(h * 0.3):int(h * 0.7), int(w * 0.34):int(w * 0.66), 2].mean())

    low = blue("db-b1", "PathTracerSamples=16,PathTracerBounces=1,PTDebug=1", spp(16))
    high = blue("db-b8", "PathTracerSamples=16,PathTracerBounces=8,PTDebug=1", spp(16))
    check(low > high * 1.1, f"more allowed bounces move the bounce view up the ramp (blue {low:.3f} -> {high:.3f})")
    low = blue("db-r1", "PathTracerSamples=16,PathTracerBounces=1,PTDebug=2", spp(16))
    high = blue("db-r8", "PathTracerSamples=16,PathTracerBounces=8,PTDebug=2", spp(16))
    check(low > high * 1.05, f"more allowed bounces move the ray view up the ramp (blue {low:.3f} -> {high:.3f})")
    few = blue("db-n16", "PathTracerSamples=16,PathTracerBounces=4,PTDebug=3", spp(16))
    many = blue("db-n256", "PathTracerSamples=256,PathTracerBounces=4,PTDebug=3", spp(256))
    check(many > few * 1.05, f"the noise view cools as samples accumulate (blue {few:.3f} -> {many:.3f})")
    plain = capture("db-off", scene, "PathTracer=1,PathTracerSamples=16,PTDebug=0", config, spp(16))
    check(float(plain.mean()) > 0.2 and float(plain[..., 0].mean()) > float(plain[..., 2].mean()) * 0.8, "with the view off the normal image is shown")


def check_rt_visibility(config):
    """#257: finite contact rays add the near shadow, and AO attenuates only local ambient light."""
    base = "GTAO=0,Lightmaps=0,Bloom=0,DOF=0,SSR=0"
    scene = "GI_RTContact"
    plain = capture("rtv-contact-off", scene, f"{base},RTContact=0", config, 160)
    contact = capture("rtv-contact-on", scene, f"{base},RTContact=1", config, 160)
    full = capture("rtv-contact-full", scene, f"{base},RTShadows=1", config, 160)
    reference = capture("rtv-contact-ref", scene, f"{base},PathTracer=1,PathTracerSamples=128,PathTracerBounces=1", config, spp(128))
    h, w = plain.shape[:2]
    xs = np.arange(w)[None, :]
    floor = (plain.max(axis=-1) - plain.min(axis=-1)) < 0.035
    full_shadow = floor & ((plain - full).mean(axis=-1) > 0.13)
    near = full_shadow & (xs < 0.48 * w)
    far = full_shadow & (xs > 0.52 * w)
    check(min(int(near.sum()), int(far.sum())) > 400, f"the full rays find both occluders ({near.sum()} near and {far.sum()} far pixels)")
    old, new = rmse(plain[near], reference[near]), rmse(contact[near], reference[near])
    check(new < old * 0.65, f"contact rays improve the near shadow against the path tracer ({old:.4f} -> {new:.4f})")
    check(rmse(plain[far], contact[far]) < 0.005, "contact rays leave the elevated occluder's distant shadow for the full shadow pass")

    scene = "GI_RTAmbient"
    plain = capture("rtv-ao-off", scene, f"{base},RTAO=0", config, 160)
    ambient = capture("rtv-ao-on", scene, f"{base},RTAO=1", config, 160)
    # The elevated occluder is farther above the floor than the AO radius. Only the low one shades the floor.
    darkened = (plain - ambient).mean(axis=-1) > 0.025
    left = darkened & (xs < 0.48 * w)
    right = darkened & (xs > 0.52 * w)
    check(int(left.sum()) > 500 and int(right.sum()) < int(left.sum()) * 0.06,
          f"ambient rays darken locally under the low occluder ({left.sum()} near and {right.sum()} far pixels)")
    timing = json.loads((ROOT / "bin/golden/rt-check-rtv-ao-on" / f"{scene}.perf.json").read_text(encoding="utf-8"))
    trace = timing["passes"]["RTShadowsPass"]["gpuMs"]
    filtering = timing["passes"]["RTVisibilityFilter"]["gpuMs"]
    check(trace > 0 and filtering > 0, f"ambient visibility traced in {trace:.3f} ms and filtered in {filtering:.3f} ms")


def check_rt_area(config):
    """#260: compare an area-light penumbra and unoccluded illumination to the path tracer."""
    from make_rt_scenes import SCENES, write_rt_area_scenes

    shaded, clear = "GI_RTAreaShadow", "GI_RTAreaClear"
    fixtures = {SCENES / f"{scene}.luxscene": None for scene in (shaded, clear)}
    for fixture in fixtures:
        if fixture.exists():
            fixtures[fixture] = fixture.read_bytes()
    try:
        write_rt_area_scenes()
        base = "GTAO=0,Lightmaps=0,Bloom=0,DOF=0,SSR=0,PCSS=1"
        pt = f"{base},PathTracer=1,PathTracerSamples=512,PathTracerBounces=1"
        ground_truth = capture("ras-pt", shaded, pt, config, spp(512))
        ground_truth_clear = capture("ras-pt-clear", clear, pt, config, spp(512))
        shadow_map = capture("ras-map", shaded, f"{base},RTAreaShadows=0", config, 230)
        traced = capture("ras-rt", shaded, f"{base},RTAreaShadows=1", config, 230, perf_frames=60)
        raster_clear = capture("ras-clear", clear, base, config, 230)
        traced_clear = capture("ras-rt-clear", clear, f"{base},RTAreaShadows=1", config, 230)
        # One blue value of one pixel rounds one 8-bit step apart, identically on every capture.
        steps = np.rint(np.abs(traced_clear - raster_clear) * 255)
        check(steps.max() <= 1 and np.count_nonzero(steps) <= 4, "ray-traced area visibility preserves unoccluded area lighting")

        h, w = ground_truth.shape[:2]
        band = (slice(int(h * 0.50), int(h * 0.85)), slice(int(w * 0.25), int(w * 0.75)))
        ref_visibility = ground_truth[band].mean(axis=-1) / np.maximum(ground_truth_clear[band].mean(axis=-1), 1e-4)
        map_visibility = shadow_map[band].mean(axis=-1) / np.maximum(raster_clear[band].mean(axis=-1), 1e-4)
        rt_visibility = traced[band].mean(axis=-1) / np.maximum(raster_clear[band].mean(axis=-1), 1e-4)
        penumbra = (ref_visibility > 0.2) & (ref_visibility < 0.87) & (ground_truth_clear[band].mean(axis=-1) > 0.08)
        check(int(penumbra.sum()) > 1000, f"the reference has a measurable area-light penumbra ({penumbra.sum()} pixels)")
        old = rmse(map_visibility[penumbra], ref_visibility[penumbra])
        new = rmse(rt_visibility[penumbra], ref_visibility[penumbra])
        check(new < old * 0.90, f"ray queries improve the area-light penumbra against the path tracer ({old:.4f} -> {new:.4f})")
    finally:
        for fixture, saved in fixtures.items():
            if saved is None:
                fixture.unlink(missing_ok=True)
            else:
                fixture.write_bytes(saved)


def check_rt_translucent(config):
    """#261: directional and area rays deliver the tint of glass to a diffuse receiver."""
    from make_rt_scenes import SCENES, write_rt_translucent_scenes

    modes = (("GI_RTTranslucentSun", "RTShadows=1"), ("GI_RTTranslucentArea", "RTAreaShadows=1"))
    fixtures = {SCENES / f"{scene}.luxscene": None for scene, _ in modes}
    for fixture in fixtures:
        if fixture.exists():
            fixtures[fixture] = fixture.read_bytes()
    try:
        write_rt_translucent_scenes()
        for scene, mode in modes:
            base = f"GTAO=0,Bloom=0,DOF=0,SSR=0,Lightmaps=0,{mode}"
            opaque = capture(f"{scene}-opaque", scene, f"{base},RTTranslucentShadows=0", config, 240)
            tint = capture(f"{scene}-tint", scene, f"{base},RTTranslucentShadows=1", config, 240)
            red = (tint[..., 0] > 1.5 * tint[..., 1]) & (tint[..., 0] > 1.6 * tint[..., 2]) & (tint[..., 0] > opaque[..., 0] + 0.035)
            check(int(red.sum()) > 500, f"{scene}: {int(red.sum())} pixels receive additional red light through glass")
            old = float(opaque[red][:, 0].mean())
            new = float(tint[red][:, 0].mean())
            check(new > old + 0.06, f"{scene}: glass transmits red light to the floor ({old:.3f} -> {new:.3f})")
    finally:
        for fixture, saved in fixtures.items():
            if saved is None:
                fixture.unlink(missing_ok=True)
            else:
                fixture.write_bytes(saved)


def check_rt_caustic(config):
    """#261: photons redirect light into a focused patch when the glass refracts."""
    from make_rt_scenes import SCENES, write_caustic_scenes

    refractive, neutral = "GI_RTCaustic", "GI_RTNoRefraction"
    fixtures = {SCENES / f"{scene}.luxscene": None for scene in (refractive, neutral)}
    for fixture in fixtures:
        if fixture.exists():
            fixtures[fixture] = fixture.read_bytes()
    try:
        write_caustic_scenes()
        base = "RTShadows=1,GTAO=0,Bloom=0,DOF=0,SSR=0,Lightmaps=0"
        off = capture("caustic-off", refractive, f"{base},RTCaustics=0", config, 200)
        on = capture("caustic-on", refractive, f"{base},RTCaustics=1", config, 200, perf_frames=60)
        h, w = off.shape[:2]
        ground = (slice(int(h * 0.53), int(h * 0.90)), slice(int(w * 0.25), int(w * 0.75)))
        increase = (on[ground] - off[ground]).mean(axis=-1)
        focal = increase > 0.08
        check(80 < int(focal.sum()) < increase.size / 8,
              f"refracted photons concentrate into a bright patch ({focal.sum()} pixels)")
        check(float(increase[focal].mean()) > 0.13, f"the focal patch gains {increase[focal].mean():.3f} display intensity")
        neutral_off = capture("caustic-neutral-off", neutral, f"{base},RTCaustics=0", config, 200)
        neutral_on = capture("caustic-neutral-on", neutral, f"{base},RTCaustics=1", config, 200)
        check(rmse(neutral_off, neutral_on) < 1e-6, "glass with IOR 1 produces no caustic")
        perf = json.loads((ROOT / "bin/golden/rt-check-caustic-on" / f"{refractive}.perf.json").read_text(encoding="utf-8"))
        trace, resolve = (perf["passes"][name]["gpuMs"] for name in ("RTCausticPhotons", "RTCausticResolve"))
        check(trace > 0 and resolve > 0, f"photon tracing took {trace:.3f} ms and resolve took {resolve:.3f} ms")
    finally:
        for fixture, saved in fixtures.items():
            if saved is None:
                fixture.unlink(missing_ok=True)
            else:
                fixture.write_bytes(saved)


def check_height_fog(config):
    """#55: check the authored fog against analytic camera-ray extinction."""
    from make_rt_scenes import SCENES, height_fog_scene

    fixtures = {"GI_HeightFogOff": {"enabled": False}, "GI_HeightFogDistance": {},
                "GI_HeightFogHeight": {"falloff": 0.7}, "GI_HeightFogStart": {"start": 6.0}}
    paths = {SCENES / f"{scene}.luxscene": scene for scene in fixtures}
    saved = {path: path.read_bytes() if path.exists() else None for path in paths}
    try:
        for path, scene in paths.items():
            path.write_text(height_fog_scene(scene, **fixtures[scene]), encoding="utf-8")
        images = {}
        for scene in fixtures:
            images[scene] = capture(scene.removeprefix("GI_").lower(), scene, "Bloom=0,DOF=0,Lightmaps=0",
                                    config, 100, size="961x541")
        clear = images["GI_HeightFogOff"][..., 0]

        def fog_amount(image, u, v):
            y, x = round(clear.shape[0] * v), round(clear.shape[1] * u)
            region = np.s_[y - 3:y + 4, x - 3:x + 4]
            return float(np.mean((image[region][..., 0] - clear[region]) / np.maximum(1 - clear[region], 1e-6)))

        homogeneous = images["GI_HeightFogDistance"]
        near, far = fog_amount(homogeneous, 0.34, 0.5), fog_amount(homogeneous, 0.66, 0.5)
        tangent = np.tan(np.deg2rad(60) / 2)  # Scene View's perspective, with the fixture's authored pose
        horizontal = (0.66 * 2 - 1) * tangent * clear.shape[1] / clear.shape[0]
        view_length = np.sqrt(1 + horizontal ** 2)
        near_expected, far_expected = (1 - np.exp(-0.12 * view_length * depth) for depth in (3.95, 9.95))
        check(abs(near - near_expected) < 0.012 and abs(far - far_expected) < 0.012,
              f"distance fog matches Beer–Lambert extinction (near {near:.3f}/{near_expected:.3f}, far {far:.3f}/{far_expected:.3f})")
        height = images["GI_HeightFogHeight"]
        high, low = fog_amount(height, 0.66, 0.28), fog_amount(height, 0.66, 0.72)
        vertical = (1.0 - 2.0 * 0.28) * tangent
        travel = 9.95 * np.sqrt(1 + horizontal ** 2 + vertical ** 2)
        height_exponent = 9.95 * vertical * fixtures["GI_HeightFogHeight"]["falloff"]
        low_expected = 1 - np.exp(-0.12 * travel * np.expm1(height_exponent) / height_exponent)
        high_expected = 1 - np.exp(0.12 * travel * np.expm1(-height_exponent) / height_exponent)
        check(abs(low - low_expected) < 0.012 and abs(high - high_expected) < 0.012,
              f"height fog matches integrated density ({low:.3f}/{low_expected:.3f} low, {high:.3f}/{high_expected:.3f} high)")
        start = images["GI_HeightFogStart"]
        start_near, start_far = fog_amount(start, 0.34, 0.5), fog_amount(start, 0.66, 0.5)
        check(abs(start_near) < 0.004 and abs(start_far - (1 - np.exp(-0.12 * (9.95 * view_length - 6)))) < 0.025,
              f"start distance leaves the nearby surface clear and clips the far segment ({start_near:.3f}, {start_far:.3f})")
        path = ROOT / "bin/golden/rt-check-heightfogoff/GI_HeightFogOff.perf.json"
        check("HeightFog" not in json.loads(path.read_text(encoding="utf-8"))["passes"],
              "disabling height fog skips the raster fog pass")
    finally:
        for path, text in saved.items():
            if text is None:
                path.unlink(missing_ok=True)
            else:
                path.write_bytes(text)


def check_baked_fast(config):
    """Check the same diffuse bake in raster and fast tracing, including fallback on geometry changes."""
    scene, size = "GI_CornellDark", "960x540"
    sidecar = ROOT / "Editor/LuxSampleProject/Assets/Lightmaps/GI_CornellDark.lxlm"
    original = sidecar.read_bytes() if sidecar.exists() else None
    base = "PathTracer=1,PTFast=1,PTFasterFilter=1,PTCache=1,PathTracerSamples=64"
    try:
        capture("bf-bake", scene, "PathTracer=0,BakeLightmaps=32,Lightmaps=1,LMDenoise=1", config, 450, size=size)
        reference = capture("bf-reference", scene, "PathTracer=1,PTFast=0,PathTracerSamples=1024,Lightmaps=0",
                            config, 1350, size=size)
        live = capture("bf-live", scene, f"{base},Lightmaps=0", config, 1350, size=size)
        hybrid = capture("bf-hybrid", scene, f"{base},Lightmaps=1", config, 1350, size=size)
        check("[Lightmap] using" in read_log("bf-hybrid", scene), "the hybrid scene reloaded the baked atlas")
        el, eh = rmse(live, reference), rmse(hybrid, reference)
        check(eh < 0.012 and eh <= el + 0.0005, f"baked and live GI retain reference accuracy ({el:.5f} -> {eh:.5f})")
        moving = f"{base},MoveEntities=2"
        a = capture("bf-moving", scene, f"{moving},Lightmaps=1", config, 300, size=size)
        b = capture("bf-moving-live", scene, f"{moving},Lightmaps=0", config, 300, size=size)
        check("moving 2 static-mesh entities" in read_log("bf-moving", scene), "the scene moved both test meshes")
        check(rmse(a, b) < 0.005, "moving geometry rejects stale baked contributions")
        for tag in ("bf-bake", "bf-reference", "bf-live", "bf-hybrid", "bf-moving", "bf-moving-live"):
            check_validation(tag, scene)
    finally:
        if original is None:
            sidecar.unlink(missing_ok=True)
        else:
            sidecar.write_bytes(original)


def check_lmdenoise(config):
    """#248: lightmap denoising. A 16-sample bake with the denoiser is closer (as rendered) to a 512-sample bake than the raw 16-sample
    bake, and the denoiser does not darken the result."""
    scene = "GI_CornellDark"
    sidecar = ROOT / "Editor/LuxSampleProject/Assets/Lightmaps/GI_CornellDark.lxlm"
    try:
        reference = capture("ld-ref", scene, "BakeLightmaps=512,Lightmaps=1,LMDenoise=0", config, 900)
        raw = capture("ld-raw", scene, "BakeLightmaps=16,Lightmaps=1,LMDenoise=0", config, 900)
        clean = capture("ld-clean", scene, "BakeLightmaps=16,Lightmaps=1,LMDenoise=1", config, 900)
    finally:
        if sidecar.exists():
            sidecar.unlink()
    er, ec = rmse(raw, reference), rmse(clean, reference)
    # Bicubic lightmap filtering already smooths the raw bake (0.0139 -> 0.0100), so the denoiser has less left to remove.
    check(ec < er * 0.85, f"the denoised 16-sample bake is closer to the 512-sample bake (RMSE {er:.4f} -> {ec:.4f})")
    check(abs(float(clean.mean()) - float(reference.mean())) < 0.02, f"the denoiser keeps the overall light level (mean {float(clean.mean()):.3f} vs {float(reference.mean()):.3f})")


def check_probes(config):
    """#249: probe auto placement. The grid follows the scene size and the requested spacing (logged), and the probe-lit frame is as close
    to the path tracer as the fixed grid's."""
    import re
    scene = "GI_CornellDark"
    base = "PathTracer=1,PathTracerDiff=1,PathTracerSamples=128,RealtimeGI=1,Lightmaps=0"
    fixed = diff_mae("pb-fixed", scene, base, config, 330)
    auto = diff_mae("pb-auto", scene, f"{base},GIProbeSpacing=0.7", config, 330)
    fixed_dims = re.findall(r"probe grid (\d+)x(\d+)x(\d+)", read_log("pb-fixed", scene))
    auto_dims = re.findall(r"probe grid (\d+)x(\d+)x(\d+)", read_log("pb-auto", scene))
    check(bool(fixed_dims) and bool(auto_dims) and fixed_dims[-1] == ("16", "8", "16") and auto_dims[-1] != fixed_dims[-1], f"the grid follows the spacing (fixed {fixed_dims[-1:]}, auto {auto_dims[-1:]})")
    check(auto <= fixed * 1.15, f"auto placement is as close to the path tracer as the fixed grid (MAE {fixed:.4f} -> {auto:.4f})")


def check_adaptive_probes(config):
    """#255: probe placement uses measured variation to improve indirect light within the same budget."""
    import re

    scene = "GI_OverlapUV"
    base = "PathTracer=1,PathTracerDiff=1,PathTracerSamples=128,PathTracerBounces=4,RealtimeGI=1,Lightmaps=0,GIProbeSpacing=1.4"
    uniform = diff_mae("ap-uniform", scene, base, config, 400)
    adaptive = diff_mae("ap-adaptive", scene, f"{base},GIProbeAdaptive=1", config, 400)
    uniform_log = read_log("ap-uniform", scene)
    adaptive_log = read_log("ap-adaptive", scene)
    budget = re.findall(r"probe grid \d+x\d+x\d+ \((\d+) probes\)", uniform_log)
    placed = re.findall(r"adapted (\d+) probes from measured radiance variation", adaptive_log)
    check(bool(budget) and bool(placed) and int(placed[-1]) == int(budget[-1]) and "adapted " not in uniform_log,
          f"adaptive placement redistributes the same probe budget (uniform {budget[-1:]}, adaptive {placed[-1:]})")
    check(adaptive < uniform * 0.99, f"adaptive probes reduce the error against the path tracer (MAE {uniform:.4f} -> {adaptive:.4f})")

    off = capture("ap-off", scene, "RealtimeGI=0,Lightmaps=0", config, 230)
    off_adaptive = capture("ap-off-adaptive", scene, "RealtimeGI=0,Lightmaps=0,GIProbeAdaptive=1", config, 230)
    check(rmse(off, off_adaptive) < 1e-6 and "adapted " not in read_log("ap-off-adaptive", scene),
          "adaptive placement leaves the frame unchanged when realtime GI is off")


def check_unwrap(config):
    """#227: report the xatlas result for a deliberately overlapping mesh without changing its UVs."""
    import re
    scene = "GI_OverlapUV"
    sidecar = ROOT / "Editor/LuxSampleProject/Assets/Lightmaps/GI_OverlapUV.lxlm"
    previous_sidecar = sidecar.read_bytes() if sidecar.exists() else None
    try:
        sidecar.unlink(missing_ok=True)
        capture("un-report", scene, "BakeLightmaps=4,Lightmaps=1,LMUnwrapReport=1", config, 330)
    finally:
        if previous_sidecar is None:
            sidecar.unlink(missing_ok=True)
        else:
            sidecar.write_bytes(previous_sidecar)
    log = read_log("un-report", scene)
    check("overlapping lightmap UVs" in log and "unwrapped submesh" not in log, "reporting leaves the original overlap in place")
    found = re.findall(r"unwrap of submesh \d+: (\d+) -> (\d+) vertices, (\d+) charts, (\d+)% of a (\d+)x(\d+) atlas used, (\d+) triangles", log)
    check(bool(found), "the bake reports an xatlas unwrap for the overlapping room")
    before, after, charts, used, side, _, triangles = (int(v) for v in found[0])
    check(before == 8 and after >= before and charts == 2 and triangles == 4 and used >= 20,
          f"{before} -> {after} vertices, {charts} charts, {used}% of a {side}x{side} atlas, {triangles} triangles")


def check_unwrap_apply(config):
    """#253: applying the unwrap separates the floor and wall lightmaps while preserving their unbaked appearance."""
    import re

    scene = "GI_OverlapUV"
    sidecar = ROOT / "Editor/LuxSampleProject/Assets/Lightmaps/GI_OverlapUV.lxlm"
    previous_sidecar = sidecar.read_bytes() if sidecar.exists() else None
    bake_options = "BakeLightmaps=64,Lightmaps=1,LMDenoise=1,Bloom=0"
    try:
        sidecar.unlink(missing_ok=True)
        reference = capture("ua-pt", scene, "PathTracer=1,PathTracerSamples=256,PathTracerBounces=4,Bloom=0", config, spp(256))
        overlap = capture("ua-off", scene, bake_options, config, 900)
        check("skipping this submesh" in read_log("ua-off", scene), "overlapping room surfaces fall back to live lighting")
        check(sidecar.is_file(), "valid submeshes still produce a lightmap")
        sidecar.unlink()
        unwrapped = capture("ua-on", scene, f"{bake_options},AutoUnwrap=1", config, 900)
        check(sidecar.is_file(), "the unwrapped mesh produced a lightmap")
        sidecar.unlink()
        unbaked = capture("ua-unbaked", scene, "Lightmaps=0,Bloom=0", config, 330)
        unbaked_unwrapped = capture("ua-on2", scene, "Lightmaps=0,Bloom=0,AutoUnwrap=1", config, 330)
    finally:
        if previous_sidecar is None:
            sidecar.unlink(missing_ok=True)
        else:
            sidecar.write_bytes(previous_sidecar)

    overlap_warning = r"submesh \d+ of 'LightmapOverlap\.gltf' has overlapping lightmap UVs"
    unwrap_report = r"unwrapped submesh \d+ of .*LightmapOverlap\.gltf.*"
    before_log = read_log("ua-off", scene)
    after_log = read_log("ua-on", scene)
    check(bool(re.search(overlap_warning, before_log)) and not re.search(unwrap_report, before_log),
          "the default import preserves the room's overlapping UVs and the bake reports them")
    first = re.findall(unwrap_report, after_log)
    second = re.findall(unwrap_report, read_log("ua-on2", scene))
    check(bool(first) and not re.search(overlap_warning, after_log), "auto-unwrap separates the overlapping lightmap charts")
    check(first == second, "a fresh import produces the same vertex and chart counts")

    unbaked_error = rmse(unbaked, unbaked_unwrapped)
    check(unbaked_error < 0.003, f"without lightmaps, unwrapping preserves the raster frame (RMSE {unbaked_error:.5f})")

    def surface_means(image):
        height, width = image.shape[:2]
        columns = slice(int(width * 0.49), int(width * 0.61))
        wall = image[int(height * 0.25):int(height * 0.39), columns]
        floor = image[int(height * 0.72):int(height * 0.84), columns]
        return np.array([wall.mean(axis=(0, 1)), floor.mean(axis=(0, 1))])

    expected = surface_means(reference)
    contrast = float((expected[1] - expected[0]).mean())
    check(contrast > 0.025, f"the reference separates the lit floor from the upper wall (mean difference {contrast:.4f})")
    before_error = rmse(surface_means(overlap), expected)
    after_error = rmse(surface_means(unwrapped), expected)
    check(after_error < before_error * 0.85,
          f"unwrapping improves the wall and floor lightmap means against the path tracer (RMSE {before_error:.4f} -> {after_error:.4f})")


def texture_streaming_project(root, mode):
    import struct
    import zlib
    from make_rt_scenes import camera, mesh, nosky, point

    source = ROOT / "Editor/LuxSampleProject"
    assets = root / "Assets"
    for directory in ("Textures", "Materials/GI", "Scenes", "Meshes/Source/Default"):
        (assets / directory).mkdir(parents=True, exist_ok=True)
    for name in ("Cube.gltf", "Cube.bin"):
        relative = f"Meshes/Source/Default/{name}"
        shutil.copy2(source / "Assets" / relative, assets / relative)
    size = 2048
    x = np.arange(size)
    pattern = (x[None, :] // 8 + x[:, None] // 8) % 2

    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    registry = ["Assets:"]
    geometry = ""
    for i, suffix in enumerate(("A", "B")):
        rgb = np.where(pattern[..., None], (255, 220, 200), (20, 32, 52)).astype(np.uint8)
        if i:
            rgb = rgb[..., ::-1]
        scanlines = b"".join(b"\0" + line.tobytes() for line in rgb)
        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", size, size, 8, 2, 0, 0, 0))
        png += chunk(b"IDAT", zlib.compress(scanlines, 4)) + chunk(b"IEND", b"")
        relative = f"Textures/Stream{suffix}.png"
        (assets / relative).write_bytes(png)
        registry += [f"  - Handle: {7200000000000004001 + i}", f"    FilePath: {relative}", "    Type: Texture"]
        if mode:
            registry += [f"    TextureResidency: {mode}"]
        material = (source / "Assets/Materials/GI/GI_White.lmat").read_text(encoding="utf-8").replace("AlbedoMap: 0", f"AlbedoMap: {relative}")
        (assets / f"Materials/GI/Stream{suffix}.lmat").write_text(material, encoding="utf-8")
        geometry += mesh(f"Panel {suffix}", "Cube", (i * 14, 0, -6), (5, 3, 0.15), f"Stream{suffix}")
        geometry += point(f"Light {suffix}", (i * 14, 2, -2), (1, 1, 1), 220, 9)
    (assets / "AssetRegistry.lzr").write_text("\n".join(registry) + "\n", encoding="utf-8")
    (assets / "Scenes/TextureStreaming.luxscene").write_text(
        f"FormatVersion: 1\nScene: TextureStreaming\nEntities:\n{geometry}{nosky()}{camera((0, 0, 0), (0, 0, 0))}", encoding="utf-8")
    project = root / "TextureStreaming.luxproj"
    settings = (source / "LuxSample.luxproj").read_text(encoding="utf-8")
    settings = settings.replace("Name: LuxSample", "Name: TextureStreaming").replace("AutoSave: true", "AutoSave: false")
    settings = settings.replace("StartScene: Scenes/NewSceneSystem.luxscene", "StartScene: Scenes/TextureStreaming.luxscene")
    project.write_text(settings, encoding="utf-8")
    return project


def check_texture_streaming(config):
    """#259: compare a camera route with resident, mip-streamed and virtual texture assets."""
    from tempfile import TemporaryDirectory

    scene = "TextureStreaming"
    options = "Bloom=0,DOF=0,Lightmaps=0"
    route = "CameraVisit=14:130:200"
    with TemporaryDirectory(prefix="texture-residency-", dir=ROOT / "bin") as temp:
        root = Path(temp)
        resident = texture_streaming_project(root / "resident", 0)
        streamed = texture_streaming_project(root / "mips", 1)
        reference = capture("stream-baseline", scene, options, config, 140, project=resident, size="961x541")
        near = capture("stream-near", scene, f"{options},TextureStreamingBudget=6", config, 140, project=streamed, size="961x541")
        limited = capture("stream-limited", scene, f"{options},TextureStreamingBudget=1", config, 140, project=streamed, size="961x541")
        returned = capture("stream-return", scene, f"{options},TextureStreamingBudget=6,{route}", config, 260, project=streamed, size="961x541")
        roi = np.s_[170:370, 340:620]
        near_error, limited_error = rmse(near[roi], reference[roi]), rmse(limited[roi], reference[roi])
        check(near_error < limited_error * 0.85,
              f"streaming in finer mips restores visible detail within budget ({limited_error:.4f} -> {near_error:.4f} RMSE)")

        def stats(tag):
            path = ROOT / "bin/golden" / f"rt-check-{tag}" / f"{scene}.perf.json"
            return json.loads(path.read_text(encoding="utf-8"))["textureStreaming"]

        working_set = stats("stream-return")
        check(0 < working_set["measuredFineBytes"] <= 6 * 1024 * 1024 and working_set["promotions"] >= 3 and working_set["evictions"] >= 2,
              f"visiting a different surface evicts and reloads mips within budget ({working_set})")
        check(rmse(near, returned) < 0.003, "the mip-streaming camera route restores the same image on return")

        virtual = texture_streaming_project(root / "virtual", 2)
        pages = capture("stream-pages", scene, f"{options},TextureStreamingBudget=3", config, 140, project=virtual, size="961x541")
        pages_return = capture("stream-pages-return", scene, f"{options},TextureStreamingBudget=3,{route}", config, 260, project=virtual, size="961x541")
        virtual_stats = stats("stream-pages-return")
        virtual_error = rmse(pages[roi], reference[roi])
        check(virtual_stats["virtualPages"] > 0 and virtual_stats["pageEvictions"] > 0 and
              virtual_stats["pageUploads"] > virtual_stats["virtualPages"] and virtual_stats["promotions"] == 0,
              f"visible UV feedback streams, evicts and reloads individual texture pages ({virtual_stats})")
        check(virtual_stats["measuredFineBytes"] <= 3 * 1024 * 1024 and virtual_error < limited_error * 0.8,
              f"individual pages recover high-frequency detail in the 3 MiB budget ({virtual_error:.4f} RMSE)")
        check(rmse(pages, pages_return) < 0.003, "revisiting the first surface restores its virtual pages")


def check_texlib(config):
    """#230: index, preview, material assembly, mesh/slot assignment and reopening the downloaded assets."""
    from tempfile import TemporaryDirectory

    scene = "GI_CornellBox"
    source = ROOT / "Editor/LuxSampleProject"
    with TemporaryDirectory(prefix="texlib-check-", dir=ROOT / "bin") as temp:
        root = Path(temp)
        assets = root / "Assets"
        project = root / "TextureCheck.luxproj"
        settings = (source / "LuxSample.luxproj").read_text(encoding="utf-8")
        settings = settings.replace("Name: LuxSample", "Name: TextureCheck").replace("AutoSave: true", "AutoSave: false")
        settings = settings.replace("StartScene: Scenes/NewSceneSystem.luxscene", f"StartScene: Scenes/{scene}.luxscene")
        project.write_text(settings, encoding="utf-8")
        files = [f"Scenes/{scene}.luxscene", "Meshes/Source/Default/Cube.gltf", "Meshes/Source/Default/Cube.bin"]
        files.extend(path.relative_to(source / "Assets") for path in (source / "Assets/Materials/GI").glob("*.lmat"))
        for name in files:
            destination = assets / name
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source / "Assets" / name, destination)

        options = "Bloom=0,DOF=0,Lightmaps=0"
        captures = {"project": project, "size": "641x359", "threading": "multi"}
        plain = capture("tl-plain", scene, options, config, 90, **captures)
        imported = capture("tl-fetch", scene, f"{options},TexLibFetch=brick_wall_001:WoodFloor043", config, 90, **captures)
        log = read_log("tl-fetch", "GI_CornellBox")
        for origin in ("polyhaven", "ambientcg"):
            check(f"{origin} index:" in log, f"{origin} index resolves the material and its preview decodes")
        library = assets / "Textures/Library"
        for source_id, material_id, resolution in (("polyhaven", "brick_wall_001", "2K"), ("ambientcg", "WoodFloor043", "1K")):
            pack = library / f"{source_id}_{material_id}" / resolution
            material = (pack / f"{material_id}.lmat").read_text(encoding="utf-8")
            for suffix in ("diffuse", "normal", "roughness"):
                maps = list(pack.glob(f"{material_id}_{suffix}.*"))
                check(len(maps) == 1 and maps[0].stat().st_size > 10000 and maps[0].name in material,
                      f"{source_id} {resolution} material references its downloaded {suffix} map")
            for suffix in ("ao", "height", "metalness"):
                for path in pack.glob(f"{material_id}_{suffix}.*"):
                    check(path.name in material, f"{source_id} material preserves its {suffix} data map")
        changed = float(np.mean(np.max(np.abs(imported - plain), axis=2) > 0.05))
        check(changed > 0.05, f"the imported PBR materials change {changed:.1%} of the rendered frame")
        reopened = capture("tl-offline", scene, f"{options},TexLibCached=brick_wall_001:WoodFloor043", config, 90, **captures)
        offline_log = read_log("tl-offline", scene)
        check(np.array_equal(imported, reopened) and "reopened WoodFloor043" in offline_log and "index:" not in offline_log,
              "the project reopens and renders the same material pixels from disk without library requests")


def check_unwrap_skinned(config):
    """#253: the published import option generates UVs on a skinned mesh and preserves its posed render."""
    import re

    scene = "RigPosed"
    mesh = "Meshes/Source/Rig/RiggedSimple.gltf"
    registry = ROOT / "Editor/LuxSampleProject/Assets/AssetRegistry.lzr"
    original = registry.read_bytes() if registry.exists() else None
    options = "PathTracer=1,PathTracerSamples=32,Lightmaps=0,Bloom=0"
    try:
        before = capture("uvskin-before", scene, options, config, spp(32))
        generated = capture("uvskin-enable", scene, f"{options},AutoUnwrapAsset={mesh}", config, spp(32))
        persisted = capture("uvskin-persisted", scene, options, config, spp(32))
    finally:
        if original is None:
            registry.unlink(missing_ok=True)
        else:
            registry.write_bytes(original)

    pattern = r"unwrapped skinned submesh .*RiggedSimple[.]gltf.*: (\d+) -> (\d+) vertices, (\d+) charts"
    initial = re.findall(pattern, read_log("uvskin-before", scene))
    first = re.findall(pattern, read_log("uvskin-enable", scene))
    again = re.findall(pattern, read_log("uvskin-persisted", scene))
    check(not initial and bool(first) and bool(again) and first[-1] == again[-1],
          f"the per-asset unwrap persists and rebuilds the same skinned layout after restart ({first[-1:]}, {again[-1:]})")
    difference = rmse(before, generated)
    check(difference < 0.002 and rmse(generated, persisted) < 0.002,
          f"re-indexed skinned geometry preserves the posed image (RMSE {difference:.5f})")


def check_radiance_cascades(config):
    """Radiance cascades (docs/RADIANCE_CASCADES.md) as the RTGI trace: the raster frame with cascade GI must be closer to a converged
    path-traced reference than the raster frame alone, must show Cornell colour bleed, and must stay finite and validation-clean."""
    scene = "GI_CornellDark"
    gi = "Lightmaps=0"
    reference = capture("rc-ref", scene, f"PathTracer=1,PathTracerSamples=256,{gi}", config, 330)
    raster = capture("rc-off", scene, f"RTGI=0,{gi}", config, 400)
    plain = capture("rc-rtgi", scene, f"RTGI=1,{gi}", config, 400)
    cascades = capture("rc-on", scene, f"RTGI=1,RTGICascades=1,{gi}", config, 400)
    check_validation("rc-on", scene)
    check("[RadianceCascades] ready" in read_log("rc-on", scene), "radiance cascades initialised from the RTGI pass")
    check(bool(np.isfinite(cascades).all()), "cascade GI output is finite")
    er, ep, ec = rmse(raster, reference), rmse(plain, reference), rmse(cascades, reference)
    print(f"INFO: RMSE vs converged path tracer: raster {er:.4f}, per-pixel RTGI {ep:.4f}, radiance cascades {ec:.4f}")
    check(ec < er * 0.92, f"cascade GI lowers the error against the path tracer (raster {er:.4f} -> cascades {ec:.4f})")
    check(rmse(cascades, plain) < 0.05, f"settled cascades stay close to settled per-pixel RTGI (RMSE {rmse(cascades, plain):.4f})")

    # Colour bleed: the back wall picks up red near the red wall and green near the green wall.
    # The box scene has no sky light, so it gets the default sky, whose unoccluded raster ambient hides the bounce: switch it off.
    from make_rt_scenes import SCENES, nosky
    fixture = SCENES / "GI_CornellBox.luxscene"
    saved = fixture.read_bytes()
    try:
        fixture.write_bytes(saved.replace(b"Entities:", ("Entities:\n" + nosky().rstrip()).encode(), 1))
        box = capture("rc-box", "GI_CornellBox", f"RTGI=1,RTGICascades=1,{gi}", config, 400)
    finally:
        fixture.write_bytes(saved)
    h, w = box.shape[:2]
    def region(y0, y1, x0, x1):
        return box[int(h * y0):int(h * y1), int(w * x0):int(w * x1)].reshape(-1, 3).mean(axis=0)
    near_red, near_green = region(0.50, 0.58, 0.40, 0.42), region(0.50, 0.58, 0.595, 0.60)
    left_tint, right_tint = near_red[0] - near_red[1], near_green[0] - near_green[1]
    check(left_tint > right_tint + 0.03, f"cascade GI tints the back wall red near the red wall and greener near the green wall (R-G: left {left_tint:.3f}, right {right_tint:.3f})")


def check_fast(config):
    """The fast path tracer: 1/16 of the pixels per frame, reprojected and filtered, converging to the same image."""
    scene, size = "GI_Textured", "960x540"
    base = "PathTracer=1,PathTracerBounces=4,Bloom=0,DOF=0"
    reference = capture("fast-reference", scene, f"{base},PathTracerSamples=1024", config, spp(1024), size=size)
    noisy = capture("fast-noisy", scene, f"{base},PathTracerSamples=1", config, 200, size=size)
    early = capture("fast-early", scene, f"{base},PTFast=1,PathTracerSamples=1", config, 200, size=size)
    late = capture("fast-late", scene, f"{base},PTFast=1,PathTracerSamples=256", config, 200 + 256 * 16, size=size)
    # Cross both footprint transitions (4 and 64 samples) while reusing the sparse first pass.
    sparse = capture("fast-sparse", scene, f"{base},PTFast=1,PTFasterFilter=1,PathTracerSamples=256",
                     config, 200 + 256 * 16, size=size)
    sparse_error = rmse(sparse, reference)
    check(sparse_error < 0.012 and abs(float((sparse - reference).mean())) < 0.002,
          f"incremental sparse filtering converges to the plain path tracer ({sparse_error:.4f} RMSE)")
    noisy_error, early_error, late_error = rmse(noisy, reference), rmse(early, reference), rmse(late, reference)
    check(early_error < noisy_error * 0.6,
          f"one fast sample per pixel is much closer to the finished image than one plain sample ({noisy_error:.4f} -> {early_error:.4f} RMSE)")
    check(late_error < 0.012 and abs(float((late - reference).mean())) < 0.002,
          f"a still view converges to the plain path tracer ({late_error:.4f} RMSE, {float((late - reference).mean()):+.5f} mean)")
    # The bright, saturated walls would smear if the moved samples were not matched to their surfaces.
    pose = "CameraOrbit=0.15:200"
    moved_reference = capture("fast-moved-reference", scene, f"{base},PathTracerSamples=512,{pose}", config, spp(512) + 200, size=size)
    moved = capture("fast-moved", scene, f"{base},PTFast=1,PathTracerSamples=1000000,{pose}", config, 200, size=size)
    moved_error = rmse(moved, moved_reference)
    check(moved_error < noisy_error, f"the image stays clean right after the camera moved ({moved_error:.4f} RMSE)")
    for tag in ("fast-early", "fast-late", "fast-sparse", "fast-moved"):
        check_validation(tag, scene)
    # An environment-map sky (the radiance cache must leave its intensity alone) and refractive glass, which the G-buffer guides
    # do not contain.
    glass = "PathTracer=1,PTGlass=1,PathTracerBounces=8,Bloom=0,DOF=0"
    glass_reference = capture("fast-glass-reference", "RigGlassRest", f"{glass},PathTracerSamples=1024", config, spp(1024), size=size)
    glass_fast = capture("fast-glass", "RigGlassRest", f"{glass},PTFast=1,PathTracerSamples=1000000", config, 200, size=size)
    glass_error, glass_mean = rmse(glass_fast, glass_reference), float((glass_fast - glass_reference).mean())
    check(glass_error < 0.02 and abs(glass_mean) < 0.005,
          f"a fast view with glass under a sky matches the plain path tracer ({glass_error:.4f} RMSE, {glass_mean:+.5f} mean)")
    check_validation("fast-glass", "RigGlassRest")


CHECKS = {"baked_fast": check_baked_fast, "fast": check_fast, "path_tracing_settings": check_path_tracing_settings, "power": check_power, "many_lights": check_many_lights, "mesh_lights": check_mesh_lights, "glass_light": check_glass_light, "mis": check_mis, "env_sampling": check_env_sampling, "adaptive": check_adaptive, "restir_di": check_restir_di, "restir_gi": check_restir_gi, "radiance_cascades": check_radiance_cascades, "denoise": check_denoise, "rtgi_upscale": check_rtgi_upscale, "rtgi_orthographic": check_rtgi_orthographic, "nrd": check_nrd, "ray_reconstruction": check_ray_reconstruction, "compact": check_compact, "tlas": check_tlas, "refit": check_refit, "sort": check_sort, "ser": check_ser, "lobes": check_lobes, "glass": check_glass, "rough_glass": check_rough_glass, "fog": check_fog, "fog_sun": check_fog_sun, "height_fog": check_height_fog, "glass_shadow": check_glass_shadow, "fog_gi": check_fog_gi, "sss": check_sss, "reflections": check_reflections, "reflection_sky": check_reflection_sky, "rough_reflection": check_rough_reflection, "shadows": check_shadows, "rt_visibility": check_rt_visibility, "rt_area": check_rt_area, "rt_translucent": check_rt_translucent, "rt_caustic": check_rt_caustic, "debug": check_debug, "lmdenoise": check_lmdenoise, "probes": check_probes, "adaptive_probes": check_adaptive_probes, "unwrap": check_unwrap, "unwrap_apply": check_unwrap_apply, "unwrap_skinned": check_unwrap_skinned, "texlib": check_texlib, "texture_streaming": check_texture_streaming}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("features", nargs="*", default=list(CHECKS))
    parser.add_argument("--config", default="release")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--sync-validation", action="store_true",
                        help="pass --sync-validation to every capture (Debug builds, where the editor loads the Khronos layer)")
    parser.add_argument("--require-clean-validation", action="store_true",
                        help="fail when any capture's log has a Vulkan validation message, not only the checks that assert it")
    parser.add_argument("--timeout", type=int, default=600, help="seconds per capture (Debug with validation needs more)")
    parser.add_argument("--threading", choices=("single", "multi"), help="threading policy for captures that do not set one")
    args = parser.parse_args()
    CAPTURE_ARGS.update(sync_validation=args.sync_validation, timeout=args.timeout, threading=args.threading)
    try:
        for name in args.features:
            print(f"== {name}")
            CHECKS[name](args.config)
        if args.require_clean_validation:
            dirty = []
            for label in LABELS:
                summary_path = ROOT / "bin/golden" / label / "summary.json"
                if not summary_path.exists():
                    continue
                for run in json.loads(summary_path.read_text(encoding="utf-8"))["runs"]:
                    if run.get("validationMessages", 0) or run.get("validationIds"):
                        dirty.append(f"{label}/{run['name']}: {run.get('validationMessages', 0)} message(s) {' '.join(run.get('validationIds', []))}")
            print(f"validation: {len(dirty)} of the captures had messages")
            for line in dirty:
                print(f"  {line}")
            check(not dirty, f"all {len(LABELS)} capture labels passed Vulkan validation")
    finally:
        if not args.keep:
            for label in LABELS:
                shutil.rmtree(ROOT / "bin/golden" / label, ignore_errors=True)
    print("rt sampling checks passed")


if __name__ == "__main__":
    main()
