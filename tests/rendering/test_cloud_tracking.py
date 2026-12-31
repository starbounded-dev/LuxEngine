#!/usr/bin/env python3
"""CPU checks of the path tracer's cloud tracking maths (PathTraceCloudTracking.glslh), no engine or GPU needed.

    python tests/rendering/test_cloud_tracking.py

The functions below are a Python copy of the shader, along one ray, with clouds of constant density. They prove the
estimators, not the shader itself: keep them in step with it, and see run_path_trace_check.py for the engine checks.
"""

import math
import random
import unittest
from collections import namedtuple

# entry, exit: the ray's span of the cloud's box. scattering, absorption: rgb per metre. density: 0..1 inside the box.
Cloud = namedtuple("Cloud", "entry exit scattering absorption density g", defaults=(1.0, 0.0))


def sigma_t(cloud):
    return [s + a for s, a in zip(cloud.scattering, cloud.absorption)]


def majorant_at(clouds, t_max, t):
    """CloudMajorant"""
    majorant, nxt = 0.0, t_max
    for c in clouds:
        entry, leave = c.entry, min(c.exit, t_max)
        if leave <= entry or leave <= t:
            continue
        if entry > t:
            nxt = min(nxt, entry)
            continue
        nxt = min(nxt, leave)
        majorant += max(sigma_t(c))
    return majorant, nxt


def coefficients(clouds, t, xi):
    """CloudCoefficients: (sigma_t, picked scattering, picked g)"""
    total_t, picked, g, total = [0.0] * 3, [0.0] * 3, 0.0, 0.0
    for c in clouds:
        if not c.entry <= t < c.exit:
            continue
        total_t = [a + c.density * b for a, b in zip(total_t, sigma_t(c))]
        sigma_s = [c.density * s for s in c.scattering]
        weight = sum(sigma_s) / 3.0
        if weight <= 0.0:
            continue
        total += weight
        keep = weight / total
        if xi < keep:
            xi /= keep
            picked, g = [s / weight for s in sigma_s], c.g
        else:
            xi = (xi - keep) / (1.0 - keep)
    return total_t, [p * total for p in picked], g


def free_flights(rng, clouds, t_max):
    """The loop shared by TrackClouds and CloudTransmittance: yields (t, majorant) of each tentative collision."""
    t = 0.0
    while t < t_max:
        majorant, nxt = majorant_at(clouds, t_max, t)
        if majorant <= 0.0:
            t = nxt
            continue
        tentative = t - math.log(max(1.0 - rng.random(), 1e-7)) / majorant
        if tentative >= nxt:
            t = nxt
            continue
        t = tentative
        yield t, majorant


def track(rng, clouds, t_max):
    """TrackClouds: (scattered, weight, t, g)"""
    weight = [1.0] * 3
    for t, majorant in free_flights(rng, clouds, t_max):
        total_t, sigma_s, g = coefficients(clouds, t, rng.random())
        real = min(max(sum(total_t) / 3.0 / majorant, 0.0), 1.0)
        if rng.random() < real:
            return True, [w * s / (majorant * real) for w, s in zip(weight, sigma_s)], t, g
        weight = [w * max(majorant - e, 0.0) / (majorant * (1.0 - real)) for w, e in zip(weight, total_t)]
    return False, weight, t_max, 0.0


def transmittance(rng, clouds, t_max):
    """CloudTransmittance"""
    result = [1.0] * 3
    for t, majorant in free_flights(rng, clouds, t_max):
        total_t, _, _ = coefficients(clouds, t, 0.0)
        result = [r * max(1.0 - e / majorant, 0.0) for r, e in zip(result, total_t)]
        peak = max(result)
        if peak < 0.1:
            if rng.random() >= peak * 10.0:
                return [0.0] * 3
            result = [r / (peak * 10.0) for r in result]
    return result


def mean(samples):
    samples = list(samples)
    return [sum(s[i] for s in samples) / len(samples) for i in range(len(samples[0]))]


N = 60000
# Two overlapping coloured clouds with a gap before them, one of them thinner than its bound.
OVERLAP = [Cloud(20.0, 80.0, (0.01, 0.02, 0.03), (0.005, 0.0, 0.0), 0.5, 0.6),
           Cloud(50.0, 110.0, (0.02, 0.01, 0.005), (0.0, 0.004, 0.0), 1.0, -0.3)]
T_MAX = 200.0


def exact_transmittance(clouds, t_max):
    depth = [0.0] * 3
    for c in clouds:
        length = max(min(c.exit, t_max) - c.entry, 0.0)
        depth = [d + c.density * e * length for d, e in zip(depth, sigma_t(c))]
    return [math.exp(-d) for d in depth]


class Tracking(unittest.TestCase):
    def assert_close(self, got, want, tolerance=0.01):
        for g, w in zip(got, want):
            self.assertAlmostEqual(g, w, delta=tolerance, msg=f"{got} != {want}")

    def test_ratio_tracking_matches_beer_lambert(self):
        rng = random.Random(1)
        for t_max in (T_MAX, 65.0):  # also a surface inside the clouds
            self.assert_close(mean(transmittance(rng, OVERLAP, t_max) for _ in range(N)), exact_transmittance(OVERLAP, t_max))

    def test_delta_tracking_passes_the_transmitted_light(self):
        rng = random.Random(2)
        samples = [track(rng, OVERLAP, T_MAX) for _ in range(N)]
        self.assert_close(mean([0.0] * 3 if s else w for s, w, _, _ in samples), exact_transmittance(OVERLAP, T_MAX))

    def test_scattered_and_absorbed_light_add_up(self):
        # White furnace: without absorption, what scatters plus what passes is all of the light, in each channel.
        clouds = [c._replace(absorption=(0.0, 0.0, 0.0)) for c in OVERLAP]
        rng = random.Random(3)
        self.assert_close(mean(track(rng, clouds, T_MAX)[1] for _ in range(N)), [1.0] * 3, 0.02)

    def test_each_cloud_keeps_its_phase_function(self):
        rng = random.Random(4)
        def forward_weighted():
            for _ in range(N):
                scattered, weight, _, g = track(rng, OVERLAP, T_MAX)
                yield [w * g for w in weight] if scattered else [0.0] * 3
        # The exact value: integrate T(t) * sum(sigma_s_i * g_i) along the ray.
        want, step = [0.0] * 3, 0.05
        for i in range(int(T_MAX / step)):
            t = (i + 0.5) * step
            through = exact_transmittance(OVERLAP, t)
            for c in OVERLAP:
                if c.entry <= t < c.exit:
                    want = [w + through[k] * c.density * c.scattering[k] * c.g * step for k, w in enumerate(want)]
        self.assert_close(mean(forward_weighted()), want)

    def test_fog_and_cloud(self):
        # The shader's order: sample the fog first, track the clouds up to that point, and on a cloud scatter apply
        # the fog's transmittance over the probability that the fog had not scattered yet.
        fog_t, fog_s = [0.004, 0.006, 0.008], [0.002, 0.006, 0.004]
        average = sum(fog_t) / 3.0
        rng = random.Random(5)
        def sample():
            flight = -math.log(1.0 - rng.random()) / average
            fog_scatters = flight < T_MAX
            end = flight if fog_scatters else T_MAX
            scattered, weight, t, _ = track(rng, OVERLAP, end)
            if scattered:
                weight = [w * math.exp(-(e - average) * t) for w, e in zip(weight, fog_t)]
                return weight + [0.0] * 3 + [0.0] * 3
            if fog_scatters:
                fog = [w * math.exp(-e * end) * s / (average * math.exp(-average * end)) for w, e, s in zip(weight, fog_t, fog_s)]
                return [0.0] * 3 + fog + [0.0] * 3
            through = [w * math.exp(-(e - average) * end) for w, e in zip(weight, fog_t)]
            return [0.0] * 3 + [0.0] * 3 + through
        got = mean(sample() for _ in range(N))
        cloud, fog, step = [0.0] * 3, [0.0] * 3, 0.05
        for i in range(int(T_MAX / step)):
            t = (i + 0.5) * step
            through = [c * math.exp(-e * t) for c, e in zip(exact_transmittance(OVERLAP, t), fog_t)]
            sigma_s = [sum(c.density * c.scattering[k] for c in OVERLAP if c.entry <= t < c.exit) for k in range(3)]
            cloud = [x + through[k] * sigma_s[k] * step for k, x in enumerate(cloud)]
            fog = [x + through[k] * fog_s[k] * step for k, x in enumerate(fog)]
        passed = [c * math.exp(-e * T_MAX) for c, e in zip(exact_transmittance(OVERLAP, T_MAX), fog_t)]
        self.assert_close(got, cloud + fog + passed)


if __name__ == "__main__":
    unittest.main()
