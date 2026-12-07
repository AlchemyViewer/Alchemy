#!/usr/bin/env python3
"""
check_exposure.py -- mirror of the auto-exposure meter.

The meter (doc/AUTO_EXPOSURE.md) runs in three passes: a grid of patch luminances
(class1/deferred/luminanceF.glsl), a 64-bin histogram of their log2 luminance built from points
(exposureHistogramV.glsl), and the exposure itself (exposureF.glsl): the mean log2 luminance
between two percentiles of the histogram's weight, put at middle grey, clamped, and adapted in
log space. The histogram and exposure passes are mirrored here statement for statement; the grid
is taken as given, one luminance and one sky share per texel.

What is checked, because each is easy to get subtly wrong and hard to see on screen:

  (a) Calibration: a uniform scene at the key (0.18) meters EV 0, and doubling every luminance
      adds exactly one stop; compensation and the EV clamps do what the settings say.
  (b) Robustness: a sun-sized hot spot, a thousandth of the frame at 10^4, moves the EV by less
      than 0.1, where a linear mean (the meter this replaced) moves it by stops.
  (c) The trim: the histogram's trimmed mean matches the exact trimmed mean of the sorted points
      to within 0.05 EV -- the bins decide only where the cut falls, not the values averaged.
  (d) Adaptation: stepping toward a new EV lands in the same place at the same time at 30, 60
      and 144 fps, and a brighter scene is followed faster than a darker one.
  (e) Nothing lit: a black frame opens up to the minimum EV rather than dividing by nothing.
  (g) Incident metering: with the grid divided by the patch's albedo (luminanceF.glsl), a white
      wall and a grey card in the same light meter alike, a near black surface has no say, a blended
      pixel (which the albedo cannot speak for) meters as reflective metering does, a soft pixel (a
      particle's or a custom blend's, whose draw marks its whole quad) reads as the surface behind or
      the key, whichever reads the less light, and the key moves with the strength so that a scene of
      middle grey surfaces meters the same at any.

The other checks run at incident strength 0 (reflective metering), where the grid is the light reflected
and middle grey is its key; the pipeline's default is 1 (incident metering), where the grid is the light
falling on surfaces and the key is 1.

If the shaders' binning, trim, target or adaptation change, change them here in the same commit.

Standard library only. Exit status 0 on RESULT: OK, 1 on RESULT: MISMATCH.
"""

import math
import random
import sys

# ---------------------------------------------------------------------------------------
# pipeline.cpp's constants and the settings' defaults

BINS = 64
HISTOGRAM_MIN_EV = -16.0
HISTOGRAM_MAX_EV = 12.0
KEY = 0.18
METER_WIDTH = 128
METER_HEIGHT = 72

DEFAULTS = {
    "compensation": 0.0,
    "min_ev": -3.0,
    "max_ev": 4.0,
    "low_percent": 10.0,
    "high_percent": 95.0,
    "speed_up": 3.0,
    "speed_down": 1.0,
    "metering_mode": 1,
    "sky_weight": 1.0,
    "incident_strength": 0.0,
}


# ---------------------------------------------------------------------------------------
# exposureHistogramV.glsl, statement for statement

def meter_weight(u, v, mode):
    qx, qy = u * 2.0 - 1.0, v * 2.0 - 1.0
    d2 = qx * qx + qy * qy
    if mode < 0.5:
        return 1.0
    if mode < 1.5:
        return math.exp(-2.0 * d2)
    d = math.sqrt(d2)
    t = min(max((d - 0.15) / (0.3 - 0.15), 0.0), 1.0)
    return 1.0 - t * t * (3.0 - 2.0 * t)


def histogram(grid, settings):
    """grid: {(x, y): (ground luminance, sky luminance, sky share[, earned])}; returns [(weight, weight * ev)]."""
    bins_per_ev = BINS / (HISTOGRAM_MAX_EV - HISTOGRAM_MIN_EV)
    bins = [[0.0, 0.0] for _ in range(BINS)]
    for (x, y), cell in grid.items():
        ground, sky, sky_share = cell[:3]
        ground_earned = cell[3] if len(cell) > 3 else 1.0
        for is_sky in (False, True):
            L = sky if is_sky else ground
            share = sky_share if is_sky else 1.0 - sky_share
            earned = 1.0 if is_sky else ground_earned
            u = (x + 0.5) / METER_WIDTH
            v = (y + 0.5) / METER_HEIGHT
            w = share * earned * meter_weight(u, v, settings["metering_mode"]) * (settings["sky_weight"] if is_sky else 1.0)
            ev = min(max(math.log2(max(L, 1e-10)), HISTOGRAM_MIN_EV), HISTOGRAM_MIN_EV + BINS / bins_per_ev)
            b = min(math.floor((ev - HISTOGRAM_MIN_EV) * bins_per_ev), BINS - 1)
            if w > 0.0 and L > 0.0:
                bins[b][0] += w
                bins[b][1] += w * ev
    return bins


# ---------------------------------------------------------------------------------------
# pipeline.cpp generateExposure's uniforms, then exposureF.glsl, statement for statement

def exposure_params(settings, meter=True):
    """generateExposure's two uniform vectors: (key + compensation, min EV, max EV, meter on) and (low and high percentile, speed up and down); the key follows the incident strength."""
    low = min(max(settings["low_percent"] * 0.01, 0.0), 0.99)
    high = min(max(settings["high_percent"] * 0.01, low + 0.01), 1.0)
    key_ev = (1.0 - min(max(settings["incident_strength"], 0.0), 1.0)) * math.log2(KEY)
    params = (key_ev + settings["compensation"], min(settings["min_ev"], settings["max_ev"]),
              max(settings["min_ev"], settings["max_ev"]), 1.0 if meter else 0.0)
    params2 = (low, high, max(settings["speed_up"], 0.0), max(settings["speed_down"], 0.0))
    return params, params2


def exposure(bins, params, params2, prev=None, dt=0.0):
    """Returns (scale, ev, target); prev is last frame's EV, or None without history."""
    total = sum(b[0] for b in bins)
    low = total * params2[0]
    high = total * params2[1]
    below = 0.0
    kept = 0.0
    kept_log = 0.0
    for weight, weighted_log in bins:
        lo = max(low, below)
        hi = min(high, below + weight)
        if hi > lo:
            share = (hi - lo) / weight
            kept += weight * share
            kept_log += weighted_log * share
        below += weight

    target = kept_log / kept - params[0] if kept > 0.0 else params[1]
    target = min(max(target, params[1]), params[2])

    ev = target
    if prev is not None:
        if not math.isfinite(prev):
            prev = target
        rate = params2[2] if target > prev else params2[3]
        ev = prev + (target - prev) * (1.0 - math.exp(-rate * dt))

    if params[3] < 0.5:
        ev = 0.0
        target = 0.0

    return 2.0 ** -ev, ev, target


# ---------------------------------------------------------------------------------------
# luminanceF.glsl's division by the albedo (the rest of the grid is taken as given)

# AlchemyExposureIncidentTuning's defaults.
ALBEDO_FLOOR = 0.1
ALBEDO_TRUSTED_FROM = 0.02
ALBEDO_TRUSTED_TO = 0.12


# luminanceF.glsl's NOMINAL_ALBEDO, the key: what a pixel the G-buffer cannot speak for is taken to reflect.
NOMINAL_ALBEDO = KEY


def mean_albedo(albedo, blended):
    """A patch's mean albedo when this share of its taps are blended pixels, which read as nominal."""
    return (1.0 - blended) * albedo + blended * NOMINAL_ALBEDO


def soft_albedo(behind):
    """What a soft pixel is taken to reflect: the surface behind or the key, whichever reads the less light."""
    return max(behind, NOMINAL_ALBEDO)


def smoothstep(lo, hi, x):
    """GLSL's smoothstep: 0 below lo, 1 above hi, a cubic between."""
    t = min(max((x - lo) / (hi - lo), 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def patch_by_albedo(ground_mean, albedo, strength):
    """A patch's non-sky mean luminance and mean albedo -> (the grid's r, the grid's alpha)."""
    if strength <= 0.0:
        return ground_mean, 1.0
    value = ground_mean / max(albedo, ALBEDO_FLOOR) ** strength
    earned = (1.0 - strength) + strength * smoothstep(ALBEDO_TRUSTED_FROM, ALBEDO_TRUSTED_TO, albedo)
    return value, earned


# ---------------------------------------------------------------------------------------
# scenes

def uniform_grid(luminance, sky_share=0.0, sky=None):
    sky = luminance if sky is None else sky
    return {(x, y): (luminance, sky, sky_share) for y in range(METER_HEIGHT) for x in range(METER_WIDTH)}


def random_grid(seed, median, spread_ev):
    rng = random.Random(seed)
    return {(x, y): (median * 2.0 ** rng.gauss(0.0, spread_ev), 0.0, 0.0)
            for y in range(METER_HEIGHT) for x in range(METER_WIDTH)}


def surface_grid(albedo, light, strength, black_albedo=None):
    """A wall of this albedo in this light, its right half a black surface in the same light if black_albedo is given."""
    wall = patch_by_albedo(albedo * light, albedo, strength)
    black = wall if black_albedo is None else patch_by_albedo(black_albedo * light, black_albedo, strength)
    return {(x, y): ((wall if x < METER_WIDTH // 2 else black)[0], 0.0, 0.0,
                     (wall if x < METER_WIDTH // 2 else black)[1])
            for y in range(METER_HEIGHT) for x in range(METER_WIDTH)}


def meter(grid, settings=None, prev=None, dt=0.0):
    settings = settings or DEFAULTS
    params, params2 = exposure_params(settings)
    return exposure(histogram(grid, settings), params, params2, prev, dt)


class Checker:
    def __init__(self):
        self.failures = 0

    def expect(self, what, ok, detail=""):
        print("  %-4s %s%s" % ("ok" if ok else "FAIL", what, (" -- " + detail) if detail else ""))
        if not ok:
            self.failures += 1


def check_calibration(ck):
    print("(a) calibration")
    _, ev, _ = meter(uniform_grid(KEY))
    ck.expect("a uniform scene at the key meters EV 0", abs(ev) < 1e-9, "EV %.6f" % ev)
    _, ev1, _ = meter(uniform_grid(KEY * 2.0))
    ck.expect("doubling every luminance adds one stop", abs(ev1 - 1.0) < 1e-9, "EV %.6f" % ev1)
    _, ev_c, _ = meter(uniform_grid(KEY), dict(DEFAULTS, compensation=1.0))
    ck.expect("+1 compensation opens up one stop", abs(ev_c + 1.0) < 1e-9, "EV %.6f" % ev_c)
    _, ev_hi, _ = meter(uniform_grid(KEY * 2.0 ** 10))
    _, ev_lo, _ = meter(uniform_grid(KEY * 2.0 ** -10))
    ck.expect("a very bright scene stops at the maximum EV", ev_hi == DEFAULTS["max_ev"], "EV %.3f" % ev_hi)
    ck.expect("a very dark scene stops at the minimum EV", ev_lo == DEFAULTS["min_ev"], "EV %.3f" % ev_lo)
    _, ev_sky0, _ = meter(uniform_grid(KEY, sky_share=0.5, sky=KEY * 64.0), dict(DEFAULTS, sky_weight=0.0))
    ck.expect("sky weight 0 meters the ground alone", abs(ev_sky0) < 1e-9, "EV %.6f" % ev_sky0)
    params, params2 = exposure_params(DEFAULTS, meter=False)
    scale, ev_off, _ = exposure(histogram(uniform_grid(KEY * 16.0), DEFAULTS), params, params2)
    ck.expect("with the meter off the scale is 1", scale == 1.0 and ev_off == 0.0, "scale %.3f" % scale)


def check_hot_spot(ck):
    print("(b) a sun-sized hot spot")
    base = random_grid(1, KEY, 1.5)
    _, ev_base, _ = meter(base)
    spot = dict(base)
    rng = random.Random(2)
    keys = list(spot)
    for key in rng.sample(keys, max(1, len(keys) // 1000)):
        spot[key] = (1e4, 0.0, 0.0)
    _, ev_spot, _ = meter(spot)
    shift = ev_spot - ev_base
    linear_base = sum(v[0] for v in base.values()) / len(base)
    linear_spot = sum(v[0] for v in spot.values()) / len(spot)
    linear_shift = math.log2(linear_spot / linear_base)
    ck.expect("moves the metered EV by under 0.1", abs(shift) < 0.1,
              "%.4f EV (a linear mean moves %.2f EV)" % (shift, linear_shift))


def check_trim(ck):
    print("(c) the trim against an exact sort")
    settings = dict(DEFAULTS, metering_mode=0)
    params, params2 = exposure_params(settings)
    for seed, median, spread in ((3, 0.05, 2.0), (4, 1.0, 3.0), (5, 0.3, 0.5)):
        grid = random_grid(seed, median, spread)
        _, _, target = exposure(histogram(grid, settings), params, params2)
        evs = sorted(min(max(math.log2(v[0]), HISTOGRAM_MIN_EV), HISTOGRAM_MAX_EV) for v in grid.values())
        n = len(evs)
        lo, hi = params2[0] * n, params2[1] * n
        kept = [ev for i, ev in enumerate(evs) if lo <= i < hi]
        exact = min(max(sum(kept) / len(kept) - params[0], params[1]), params[2])
        ck.expect("median %.2f, spread %.1f EV" % (median, spread), abs(target - exact) < 0.05,
                  "histogram %.4f, exact %.4f" % (target, exact))


def check_adaptation(ck):
    print("(d) adaptation")
    settings = DEFAULTS
    params, params2 = exposure_params(settings)
    for label, luminance in (("toward a brighter scene", KEY * 8.0), ("toward a darker scene", KEY / 4.0)):
        bins = histogram(uniform_grid(luminance), settings)
        results = []
        for fps in (30, 60, 144):
            ev = 0.0
            for _ in range(fps):  # one second
                _, ev, target = exposure(bins, params, params2, prev=ev, dt=1.0 / fps)
            results.append(ev)
        spread = max(results) - min(results)
        ck.expect("%s: the same EV after one second at 30, 60 and 144 fps" % label, spread < 1e-9,
                  "EV %.6f, spread %.1e" % (results[0], spread))
    # after one second, the share of a step covered in each direction
    up = histogram(uniform_grid(KEY * 2.0), settings)
    down = histogram(uniform_grid(KEY / 2.0), settings)
    ev_up = 0.0
    ev_down = 0.0
    for _ in range(60):
        _, ev_up, _ = exposure(up, params, params2, prev=ev_up, dt=1.0 / 60)
        _, ev_down, _ = exposure(down, params, params2, prev=ev_down, dt=1.0 / 60)
    ck.expect("a brighter scene is followed faster than a darker one", ev_up > -ev_down,
              "one second covers %.0f%% up, %.0f%% down" % (ev_up * 100.0, -ev_down * 100.0))


def check_black(ck):
    print("(e) nothing lit")
    _, ev, _ = meter(uniform_grid(0.0))
    ck.expect("a black frame opens up to the minimum EV", ev == DEFAULTS["min_ev"], "EV %.3f" % ev)


def check_broken_history(ck):
    print("(f) a non-finite history")
    grid = uniform_grid(KEY * 2.0)
    _, fresh, target = meter(grid)
    for bad in (float("nan"), float("inf"), float("-inf")):
        _, ev, _ = meter(grid, prev=bad, dt=1.0 / 60)
        ck.expect("a %s history starts again from the frame's own EV" % bad, ev == target and ev == fresh,
                  "EV %.3f, target %.3f" % (ev, target))


def check_albedo(ck):
    """(g) Incident metering: white and grey meter alike, near black has no say, a blended pixel meters as reflective does, and the key follows the strength."""
    print("(g) incident metering: the light on surfaces, not the light they reflect")
    by_light = dict(DEFAULTS, incident_strength=1.0)
    light = 2.0

    _, ev_white, _ = meter(surface_grid(0.8, light, 1.0), by_light)
    _, ev_grey, _ = meter(surface_grid(0.18, light, 1.0), by_light)
    ck.expect("a white wall and a grey card in the same light meter alike", abs(ev_white - ev_grey) < 1e-9,
              "EV %.6f and %.6f" % (ev_white, ev_grey))
    ck.expect("and at the light's own EV, so that white reads as white", abs(ev_white - math.log2(light)) < 1e-9,
              "EV %.6f" % ev_white)

    _, reflected_white, _ = meter(surface_grid(0.8, light, 0.0))
    _, reflected_grey, _ = meter(surface_grid(0.18, light, 0.0))
    ck.expect("at strength 0 they differ by their albedos, the white wall exposed down to grey",
              abs((reflected_white - reflected_grey) - math.log2(0.8 / 0.18)) < 1e-9,
              "%.3f stops apart" % (reflected_white - reflected_grey))

    _, ev_mixed, _ = meter(surface_grid(0.8, light, 1.0, black_albedo=0.01), by_light)
    ck.expect("a near black surface in the same light has no say", abs(ev_mixed - ev_white) < 1e-9,
              "EV %.6f against %.6f" % (ev_mixed, ev_white))

    # A blended surface's pixels read as reflecting the key, which meters them as reflective metering does, whether
    # the surface behind is dark or bright; unflagged, the dark one would read as a far brighter light.
    film = 0.5
    _, ev_reflective, _ = meter(uniform_grid(film))
    for behind in (0.05, 0.9):
        value, earned = patch_by_albedo(film, mean_albedo(behind, 1.0), 1.0)
        grid = {(x, y): (value, 0.0, 0.0, earned) for y in range(METER_HEIGHT) for x in range(METER_WIDTH)}
        _, ev_blended, _ = meter(grid, by_light)
        ck.expect("a blended pixel over a surface of albedo %.2f meters as reflective metering does" % behind,
                  abs(ev_blended - ev_reflective) < 1e-9, "EV %.6f against %.6f" % (ev_blended, ev_reflective))

    # A soft pixel, the transparent bulk of a sprite over a surface in the same light: over a white wall it reads as the
    # wall, at the light's own EV; over a near black floor as the key, as reflective metering reads it, never brighter.
    value, earned = patch_by_albedo(0.8 * light, soft_albedo(0.8), 1.0)
    _, ev_soft_wall, _ = meter({(x, y): (value, 0.0, 0.0, earned) for y in range(METER_HEIGHT) for x in range(METER_WIDTH)},
                               by_light)
    ck.expect("a soft pixel over a white wall reads as the wall", abs(ev_soft_wall - math.log2(light)) < 1e-9,
              "EV %.6f" % ev_soft_wall)
    value, earned = patch_by_albedo(0.05 * light, soft_albedo(0.05), 1.0)
    _, ev_soft_floor, _ = meter({(x, y): (value, 0.0, 0.0, earned) for y in range(METER_HEIGHT) for x in range(METER_WIDTH)},
                                by_light)
    _, ev_reflective_floor, _ = meter(uniform_grid(0.05 * light))
    ck.expect("a soft pixel over a near black floor meters as reflective metering does",
              abs(ev_soft_floor - ev_reflective_floor) < 1e-9, "EV %.6f against %.6f" % (ev_soft_floor, ev_reflective_floor))

    evs = [meter(surface_grid(0.18, light, s), dict(DEFAULTS, incident_strength=s))[1] for s in (0.0, 0.5, 1.0)]
    ck.expect("middle grey surfaces meter the same at strength 0, a half and 1", max(evs) - min(evs) < 1e-9,
              "EVs %s" % ", ".join("%.6f" % ev for ev in evs))


def main():
    """Runs every check, prints the result, and returns 0 only if all of them held."""
    ck = Checker()
    check_calibration(ck)
    check_hot_spot(ck)
    check_trim(ck)
    check_adaptation(ck)
    check_black(ck)
    check_broken_history(ck)
    check_albedo(ck)
    print("RESULT: %s" % ("OK" if ck.failures == 0 else "MISMATCH"))
    return 0 if ck.failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
