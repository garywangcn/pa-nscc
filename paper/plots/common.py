"""Shared helpers: load mp_sim results, mean and 95% CI over seeds."""
import csv
import glob
import math
import os

RESULTS = os.environ.get("MP_RESULTS", os.path.join(os.path.dirname(__file__), "..", "..", "mp_sim", "results"))
FIGDIR = os.path.join(os.path.dirname(__file__), "..", "figs", "data")
SCHEMES = ["rocelag", "nscc-obl", "nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc", "oracle"]
LABEL = {"rocelag": "ROCELAG", "nscc-obl": "NSCC-OBL", "nscc-reps": "NSCC-REPS", "nscc-reps-to": "NSCC-REPS+TO",
         "pa-map": "PA-MAP", "pa-nscc": "PA-NSCC", "oracle": "ORACLE"}
COLOR = {"rocelag": "#8c8c8c", "nscc-obl": "#e69f00", "nscc-reps": "#d55e00", "nscc-reps-to": "#cc79a7",
         "pa-map": "#56b4e9", "pa-nscc": "#0072b2", "oracle": "#009e73"}
T95 = {2: 12.706, 3: 4.303, 4: 3.182, 5: 2.776, 6: 2.571, 7: 2.447, 8: 2.365, 9: 2.306, 10: 2.262}


def runs(cfg, scheme, tag):
    """Directories of all seeds of one configuration."""
    return sorted(glob.glob(os.path.join(RESULTS, cfg, scheme, tag, "*")))


def summary(run):
    with open(os.path.join(run, "summary.csv")) as f:
        return list(csv.DictReader(f))


def meta(run):
    with open(os.path.join(run, "meta.csv")) as f:
        return {r["key"]: r["value"] for r in csv.DictReader(f)}


def ports(run, hosts=None):
    """{(host, port): [(t_ps, rx_bytes, torq_bytes), ...]}"""
    out = {}
    with open(os.path.join(run, "ports.csv")) as f:
        for r in csv.DictReader(f):
            h = int(r["host"])
            if hosts is not None and h not in hosts:
                continue
            out.setdefault((h, int(r["port"])), []).append(
                (int(r["t_ps"]), int(r["rx_bytes"]), int(r["torq_bytes"])))
    return out


def mean_ci(xs):
    xs = [x for x in xs if x is not None and not math.isnan(x)]
    n = len(xs)
    if n == 0:
        return float("nan"), 0.0
    m = sum(xs) / n
    if n < 2:
        return m, 0.0
    sd = math.sqrt(sum((x - m) ** 2 for x in xs) / (n - 1))
    return m, T95.get(n, 1.96) * sd / math.sqrt(n)


def pct(xs, p):
    xs = sorted(xs)
    if not xs:
        return float("nan")
    k = (len(xs) - 1) * p
    lo, hi = math.floor(k), math.ceil(k)
    return xs[lo] + (xs[hi] - xs[lo]) * (k - lo)


def setup():
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    plt.rcParams.update({"font.size": 8, "font.family": "serif", "axes.grid": True,
                         "grid.alpha": 0.3, "figure.dpi": 150, "savefig.bbox": "tight",
                         "legend.fontsize": 7, "lines.linewidth": 1.2})
    os.makedirs(FIGDIR, exist_ok=True)
    return plt
