#!/usr/bin/env python3
"""Generate main/soh_reference.h from the training scripts themselves.

The model inputs come from scripts/ml/extract_features.py and
scripts/ml/adapt_features.py, imported (not copied). The input order comes from
FEATURE_COLS of scripts/ml/train_fpnn.py, read with ast because importing that
module would pull PyTorch. The windows are synthetic: the repository holds no
raw measurement log.

Run from firmware-idf/test:
    uv run --no-project --with numpy==2.5.0 --with pandas==3.0.3 \
        --with pyarrow==24.0.0 python test_soh_features/gen_soh_reference.py
"""

import ast
import logging
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True  # scripts/ml is read-only for this generator
HERE = Path(__file__).resolve().parent
ML = HERE.parents[2] / "scripts" / "ml"
sys.path.insert(0, str(ML))

import numpy as np  # noqa: E402
import pandas as pd  # noqa: E402

from adapt_features import adapt_features  # noqa: E402
from extract_features import compute_window_features  # noqa: E402

WINDOW_S = 60.0


def feature_cols():
    tree = ast.parse((ML / "train_fpnn.py").read_text())
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(
            getattr(t, "id", None) == "FEATURE_COLS" for t in node.targets
        ):
            return ast.literal_eval(node.value)
    raise SystemExit("FEATURE_COLS not found in train_fpnn.py")


def f32(x):
    """The values the firmware holds are float: feed Python the same ones."""
    return np.asarray(x, dtype=np.float32).astype(np.float64)


def window(t_ms, v, i, ah_start=(12.5, 7.25)):
    """Ah counters integrate the current like bmu_battery_manager_sample()."""
    t_ms = np.asarray(t_ms, dtype=np.int64)
    v, i = f32(v), f32(i)
    dt_h = np.diff(t_ms, prepend=t_ms[0]) / 3.6e6
    discharge = ah_start[0] + np.cumsum(np.where(i > 0.05, i, 0.0) * dt_h)
    charge = ah_start[1] + np.cumsum(np.where(i < -0.05, -i, 0.0) * dt_h)
    return t_ms, v, i, f32(discharge), f32(charge)


def scenarios():
    rng = np.random.RandomState(7)
    t = np.arange(60) * 1000
    steps = np.where((np.arange(60) // 7) % 2 == 0, 4.0, 9.5)

    def noisy(base, amp, n=60):
        return base + amp * rng.standard_normal(n)

    i = noisy(steps, 0.02)
    yield "discharge_steps", window(t, noisy(26.8 - 0.045 * i, 0.004) - 0.002 * np.arange(60), i)
    i = noisy(-steps, 0.02)
    yield "charge_steps", window(t, noisy(27.6 - 0.05 * i, 0.004) + 0.003 * np.arange(60), i)
    i = noisy(np.where((np.arange(60) // 10) % 2 == 0, 6.0, -3.0), 0.3)
    yield "charge_discharge", window(t, noisy(26.5 - 0.06 * i, 0.01), i)
    # Constant voltage, one noisy current: every R estimate is 0 and filtered.
    yield "constant_voltage", window(t, np.full(60, 27.0), noisy(5.0, 0.5))
    # Rest with current noise below MIN_DELTA_I: no R_internal.
    yield "rest_noise", window(t, noisy(27.4, 0.003), noisy(0.0, 0.01))
    yield "zero_current", window(t, np.full(60, 27.4), np.zeros(60))
    # A single load step in an otherwise flat window.
    i = np.where(np.arange(60) < 30, 0.0, 8.0)
    yield "one_step", window(t, np.where(np.arange(60) < 30, 27.3, 26.9), i)
    # Missing samples: six holes, 54 samples left.
    keep = np.setdiff1d(np.arange(60), [3, 17, 18, 19, 40, 55])
    i = noisy(steps, 0.2)
    v = noisy(26.8 - 0.045 * i, 0.02)
    yield "missing_samples", window(t[keep], v[keep], i[keep])
    # Jittered timestamps and one duplicated timestamp (dt = 0).
    tj = t + rng.randint(-30, 31, 60)
    tj[0] = 0
    tj[21] = tj[20]
    i = noisy(steps, 0.2)
    yield "jitter_duplicate", window(tj, noisy(26.8 - 0.045 * i, 0.02), i)
    # R outliers above 10 ohm, even number of estimates.
    i = np.array([1.0, 1.2, 1.2, 1.5, 1.5, 6.0, 6.0, 2.0, 2.0, 2.2])
    v = np.array([27.0, 24.0, 24.0, 23.99, 23.99, 23.7, 23.7, 23.95, 23.95, 23.93])
    yield "outliers_short", window(t[:10], v, i)
    yield "two_samples", window(t[:2], [27.0, 26.9], [1.0, 3.0])
    yield "large_ah", window(t, noisy(25.0, 0.05), noisy(steps * 3, 1.0), ah_start=(180.0, 95.0))


def c_float(x):
    return f"{float(np.float32(x)):.9e}f"


def main():
    logging.disable(logging.INFO)
    cols = feature_cols()
    data, rows = [], []
    for name, (t_ms, v, i, ad, ac) in scenarios():
        data.append((name, t_ms, v, i, ad, ac))
        group = pd.DataFrame({
            "device": name, "channel": 1,
            "timestamp": pd.Timestamp("2025-01-01") + pd.to_timedelta(t_ms, unit="ms"),
            "voltage": v, "current": i, "ah_cons": ad, "ah_charge": ac,
        })
        out = compute_window_features(group, WINDOW_S)
        if len(out) != 1:
            raise SystemExit(f"{name}: expected one window, got {len(out)}")
        rows.extend(out)

    with tempfile.TemporaryDirectory() as tmp:
        src, dst = Path(tmp) / "features.parquet", Path(tmp) / "adapted.parquet"
        pd.DataFrame(rows).to_parquet(src)
        adapt_features(str(src), str(dst))
        adapted = pd.read_parquet(dst)
    # Same row filter as train_fpnn.py prepare_data(): no NaN input.
    adapted = adapted.dropna(subset=cols).set_index("device")

    h = [
        "#pragma once",
        "/* Generated by gen_soh_reference.py from scripts/ml. Do not edit. */",
        "#include <stdint.h>",
        "",
        f"#define SOH_REF_NUM_FEATURES {len(cols)}",
        "typedef struct { int64_t t_ms; float v, i, ah_d, ah_c; } soh_ref_sample_t;",
        "typedef struct {",
        "    const char *name;",
        "    const soh_ref_sample_t *samples;",
        "    int n;",
        "    bool available; /* false: training drops this window (NaN input) */",
        "    double features[SOH_REF_NUM_FEATURES];",
        "} soh_ref_window_t;",
        "",
        "/* Order: " + ", ".join(cols) + " */",
        "",
    ]
    for name, t_ms, v, i, ad, ac in data:
        h.append(f"static const soh_ref_sample_t soh_ref_{name}[] = {{")
        h += [f"    {{{int(a)}, {c_float(b)}, {c_float(c)}, {c_float(d)}, {c_float(e)}}},"
              for a, b, c, d, e in zip(t_ms, v, i, ad, ac)]
        h.append("};")
    h += ["", "static const soh_ref_window_t SOH_REF_WINDOWS[] = {"]
    for name, t_ms, *_ in data:
        ok = name in adapted.index
        vals = [f"{float(adapted.loc[name, c]):.12e}" for c in cols] if ok else ["0"] * len(cols)
        h.append(f'    {{"{name}", soh_ref_{name}, {len(t_ms)}, {"true" if ok else "false"},')
        h.append(f"     {{{', '.join(vals)}}}}},")
        print(f"{name:18s} n={len(t_ms):2d} available={ok}")
    h.append("};")
    out = HERE / "main" / "soh_reference.h"
    out.write_text("\n".join(h) + "\n")
    print(f"wrote {out.relative_to(HERE.parent)}: {len(data)} windows, {len(cols)} inputs")


if __name__ == "__main__":
    main()
