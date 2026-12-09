"""Build every data figure of the paper from mp_sim/results and print the
numbers quoted in the text (results_numbers.txt). Run from the repo root:
    .venv/bin/python paper/plots/make_figs.py
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
from common import (COLOR, FIGDIR, LABEL, SCHEMES, mean_ci, meta, pct, ports, runs, setup,
                    summary)

plt = setup()
OUT = []


def note(key, val):
    OUT.append(f"{key} = {val}")


def gp(rows, tag):
    xs = [float(r["goodput_gbps"]) for r in rows if r["tag"] == tag]
    return sum(xs) / len(xs) if xs else float("nan")


def bars(ax, groups, series, values, errs, ylabel):
    """Grouped bars: values[g][s]."""
    n = len(series)
    w = 0.8 / n
    for j, s in enumerate(series):
        xs = [i + (j - (n - 1) / 2) * w for i in range(len(groups))]
        ax.bar(xs, [values[g][s] for g in groups], w, yerr=[errs[g][s] for g in groups],
               color=COLOR.get(s, None), label=LABEL.get(s, s), capsize=1.5, linewidth=0)
    ax.set_xticks(range(len(groups)))
    ax.set_ylabel(ylabel)


def save(fig, name):
    fig.savefig(os.path.join(FIGDIR, name + ".pdf"))
    plt.close(fig)


# ---- receive-port imbalance vs window size (one PDC) ----
def fig_imbalanceN():
    fig, ax = plt.subplots(figsize=(3.3, 2.0))
    Ns = None
    for s in ["nscc-obl", "nscc-reps", "pa-nscc"]:
        curves = []
        for d in runs("imbalanceN", s, "base"):
            p = ports(d, hosts={4})
            a = [x[1] / 4200 for x in p[(4, 0)]]
            b = [x[1] / 4200 for x in p[(4, 1)]]
            pts = []
            for w in [1, 2, 4, 8, 16, 32, 64, 128, 256]:
                imb, tot = [], []
                for i in range(0, len(a) - w + 1, w):
                    x, y = sum(a[i:i + w]), sum(b[i:i + w])
                    if x + y >= 1:
                        imb.append(abs(x - y) / (x + y))
                        tot.append(x + y)
                if imb:
                    pts.append((sum(tot) / len(tot), sum(imb) / len(imb)))
            curves.append(pts)
        Ns = [p[0] for p in curves[0]]
        ys = [mean_ci([c[k][1] for c in curves])[0] for k in range(len(Ns))]
        ax.plot(Ns, ys, marker="o", ms=2.5, color=COLOR[s], label=LABEL[s])
        note(f"imbalanceN.{s}.N16", f"{ys[min(range(len(Ns)), key=lambda k: abs(Ns[k]-16))]:.3f}")
    th = [math.sqrt(2 / (math.pi * n)) for n in Ns]
    ax.plot(Ns, th, "k--", lw=0.8, label=r"binomial $\sqrt{2/(\pi N)}$")
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xlabel("packets in window $N$")
    ax.set_ylabel("rx-port imbalance")
    ax.legend()
    save(fig, "imbalanceN")


# ---- congested receive port (motivation + sensitivity) ----
def fig_motiv():
    ss = ["nscc-obl", "nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc", "oracle"]
    fig, ax = plt.subplots(figsize=(3.3, 2.0))
    v = {"PDC": {}, "competitor": {}}
    e = {"PDC": {}, "competitor": {}}
    for s in ss:
        pdc = [gp(summary(d), "burst") for d in runs("motiv", s, "sat0.5")]
        bg = [gp(summary(d), "bg") for d in runs("motiv", s, "sat0.5")]
        v["PDC"][s], e["PDC"][s] = mean_ci(pdc)
        v["competitor"][s], e["competitor"][s] = mean_ci(bg)
        note(f"motiv.{s}.pdc", f"{v['PDC'][s]:.0f}")
        note(f"motiv.{s}.bg", f"{v['competitor'][s]:.0f}")
    sat1 = mean_ci([gp(summary(d), "burst") for d in runs("motiv", "nscc-reps", "sat1.0")])[0]
    note("motiv.nscc-reps.sat1.0.pdc", f"{sat1:.0f}")
    for c in ["lia", "none"]:
        for k, tag in [("pdc", "burst"), ("bg", "bg")]:
            x = mean_ci([gp(summary(d), tag) for d in runs("motiv", "pa-nscc", f"sat0.5-{c}")])[0]
            note(f"motiv.pa-nscc-{c}.{k}", f"{x:.0f}")
    bars(ax, ["PDC", "competitor"], ss, v, e, "goodput (Gb/s)")
    ax.set_xticklabels(["sprayed PDC", "single-path flow on rx port 1"])
    ax.axhline(300, color="k", ls="--", lw=0.7)
    ax.axhline(100, color="k", ls=":", lw=0.7)
    ax.set_ylim(0, 520)
    ax.legend(ncol=3, loc="upper center", fontsize=6)
    save(fig, "motiv")


def fig_sens():
    fig, axs = plt.subplots(1, 2, figsize=(3.3, 1.7), sharey=True)
    for ax, (tags, lab, xs) in zip(axs, [
            (["ev64", "ev128", "ev256", "ev512"], "EV space", [64, 128, 256, 512]),
            (["pmf0.3", "pmf0.5", "pmf0.7"], "port_mark_frac", [0.3, 0.5, 0.7])]):
        for tag_kind, col, nm in [("burst", COLOR["pa-nscc"], "PDC"), ("bg", "#999999", "competitor")]:
            m = [mean_ci([gp(summary(d), tag_kind) for d in runs("sens", "pa-nscc", t)]) for t in tags]
            ax.errorbar(xs, [x[0] for x in m], yerr=[x[1] for x in m], marker="o", ms=2.5,
                        color=col, label=nm, capsize=1.5)
            for t, x in zip(tags, m):
                note(f"sens.{t}.{tag_kind}", f"{x[0]:.0f}")
        ax.set_xlabel(lab)
    axs[0].set_xscale("log", base=2)
    axs[0].set_ylabel("goodput (Gb/s)")
    axs[0].legend(fontsize=6)
    save(fig, "sens")


# ---- steady state ----
def fig_steady():
    fig, axs = plt.subplots(1, 2, figsize=(3.3, 1.8))
    gv, ge = {"g": {}}, {"g": {}}
    for s in SCHEMES:
        g = [gp(summary(d), "flow") for d in runs("steady", s, "base")]
        gv["g"][s], ge["g"][s] = mean_ci(g)
        note(f"steady.{s}.goodput", f"{gv['g'][s]:.1f}")
        imb = []
        for d in runs("steady", s, "base")[:2]:
            p = ports(d)
            hosts = sorted({h for h, _ in p})
            for h in hosts:
                a = sum(x[1] for x in p[(h, 0)])
                b = sum(x[1] for x in p[(h, 1)])
                if a + b:
                    imb.append(abs(a - b) / (a + b))
        imb.sort()
        axs[1].plot(imb, [(i + 1) / len(imb) for i in range(len(imb))], color=COLOR[s], label=LABEL[s])
        note(f"steady.{s}.imb_p99", f"{pct(imb, 0.99):.3f}")
    bars(axs[0], ["g"], SCHEMES, gv, ge, "goodput per PDC (Gb/s)")
    axs[0].set_xticklabels([""])
    axs[0].set_ylim(0, 420)
    fig.subplots_adjust(wspace=0.5)
    axs[1].set_xlabel("rx-port imbalance per host")
    axs[1].set_ylabel("CDF")
    axs[1].legend(fontsize=5)
    save(fig, "steady")


# ---- incast ----
def fig_incast():
    fig, axs = plt.subplots(1, 2, figsize=(3.3, 1.8))
    Ms = [2, 4, 8, 16]
    for s in SCHEMES:
        p99, bgs = [], []
        for m in Ms:
            ds = runs("incast", s, f"M{m}")
            p99.append(mean_ci([pct([int(r["fct_ps"]) / 1e6 for r in summary(d)
                                     if r["tag"] == "burst" and r["done"] == "1"], 0.99) for d in ds])[0])
            bgs.append(mean_ci([gp(summary(d), "bg") for d in ds])[0])
        axs[0].plot(Ms, p99, marker="o", ms=2.5, color=COLOR[s], label=LABEL[s])
        axs[1].plot(Ms, bgs, marker="o", ms=2.5, color=COLOR[s])
        for m, x, y in zip(Ms, p99, bgs):
            note(f"incast.{s}.M{m}.p99us", f"{x:.0f}")
            note(f"incast.{s}.M{m}.bg", f"{y:.0f}")
    for m in Ms:
        for ab in ["none", "lia"]:
            ds = runs("incast", "pa-nscc", f"M{m}-{ab}")
            fcts = [[int(r["fct_ps"]) / 1e6 for r in summary(d) if r["tag"] == "burst" and r["done"] == "1"]
                    for d in ds]
            note(f"incast.pa-nscc-{ab}.M{m}.p99us", f"{mean_ci([pct(f, 0.99) for f in fcts])[0]:.0f}")
            note(f"incast.pa-nscc-{ab}.M{m}.meanus", f"{mean_ci([sum(f) / len(f) for f in fcts if f])[0]:.0f}")
        for s in ["nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc"]:
            ds = runs("incast", s, f"M{m}")
            fcts = [[int(r["fct_ps"]) / 1e6 for r in summary(d) if r["tag"] == "burst" and r["done"] == "1"]
                    for d in ds]
            note(f"incast.{s}.M{m}.meanus", f"{mean_ci([sum(f) / len(f) for f in fcts if f])[0]:.0f}")
            tr = []
            for d in ds:
                pk = sum(int(r["rcvd_bytes"]) for r in summary(d)) / 4200.0
                tr.append(int(meta(d)["rx_trims"]) / pk)
            note(f"incast.{s}.M{m}.rx_trims_per_pkt", f"{mean_ci(tr)[0]:.3f}")
    for ax in axs:
        ax.set_xscale("log", base=2)
        ax.set_xlabel("senders $M$")
    axs[0].set_ylabel("p99 burst FCT ($\\mu$s)")
    axs[1].set_ylabel("competitor goodput (Gb/s)")
    fig.subplots_adjust(wspace=0.55)
    axs[0].legend(fontsize=5)
    save(fig, "incast")


# ---- failures ----
def rx_series(d, host):
    p = ports(d, hosts={host})
    a, b = p[(host, 0)], p[(host, 1)]
    t = [x[0] / 1e6 for x in a]
    dt = (a[1][0] - a[0][0]) * 1e-12
    g = [(x[1] + y[1]) * 8 / dt / 1e9 for x, y in zip(a, b)]
    return t, g


def window_gbps(d, host, t0_us, t1_us):
    t, g = rx_series(d, host)
    xs = [v for x, v in zip(t, g) if t0_us <= x < t1_us]
    return sum(xs) / len(xs) if xs else float("nan")


def recovery_us(t, g, t_fail, cap=200.0):
    for i, x in enumerate(t):
        if x > t_fail and all(v >= 0.9 * cap for v in g[i:i + 4]):
            return x - t_fail
    return float("nan")


FAIL_T = 1000.0      # us, failure time in failure.toml / onesided.toml
BGPS = [1000, 10000, 100000, 1000000]


def fig_fail():
    ss = ["nscc-obl", "nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc", "oracle"]
    fig, axs = plt.subplots(1, 2, figsize=(3.3, 1.8))
    for s in ss:
        t, g = rx_series(runs("failure", s, "bgp1000")[0], 2)
        axs[0].plot([x - FAIL_T for x in t], g, color=COLOR[s], lw=0.8, label=LABEL[s])
        rec = mean_ci([recovery_us(*rx_series(d, 2), FAIL_T) for d in runs("failure", s, "bgp1000")])[0]
        note(f"failure.{s}.bgp1ms.recovery_us", f"{rec:.0f}")
        mins = []
        for d in runs("failure", s, "bgp1000"):
            tt, gg = rx_series(d, 2)
            xs = [v for x, v in zip(tt, gg) if FAIL_T <= x < FAIL_T + 1000]
            mins.append(min(xs) if xs else float("nan"))
        note(f"failure.{s}.bgp1ms.min_gbps_5us", f"{mean_ci(mins)[0]:.0f}")
        if s in ("pa-nscc", "oracle"):
            det = [(int(meta(d)["pa_first_rx_dead_ps"]) / 1e6 - FAIL_T) for d in runs("failure", s, "bgp1000")
                   if int(meta(d).get("pa_rx_dead", "0"))]
            note(f"failure.{s}.detect_us", f"{mean_ci(det)[0]:.1f}")
            for b in BGPS:
                rt = [int(meta(d).get("pa_routed", "0")) for d in runs("failure", s, f"bgp{b}")]
                pr = [int(meta(d).get("pa_probes", "0")) for d in runs("failure", s, f"bgp{b}")]
                note(f"failure.{s}.bgp{b // 1000}ms.routed", f"{mean_ci(rt)[0]:.1f}")
                note(f"failure.{s}.bgp{b // 1000}ms.probes", f"{mean_ci(pr)[0]:.0f}")
        outs = []
        for b in BGPS:
            o = mean_ci([window_gbps(d, 2, FAIL_T, FAIL_T + b) for d in runs("failure", s, f"bgp{b}")])[0]
            outs.append(o)
            note(f"failure.{s}.bgp{b // 1000}ms.outage_gbps", f"{o:.0f}")
        axs[1].plot([b / 1000 for b in BGPS], outs, marker="o", ms=2.5, color=COLOR[s])
    # NSCC-REPS+TO sensitivity to its retirement time (default 1 s)
    for b in (1000, 10000):
        for tr in (300, 3000, 30000, 300000):
            rs = runs("failure", "nscc-reps-to", f"bgp{b}-tr{tr}")
            if rs:
                o = mean_ci([window_gbps(d, 2, FAIL_T, FAIL_T + b) for d in rs])[0]
                note(f"failure.nscc-reps-to.bgp{b // 1000}ms.tr{tr}us.outage_gbps", f"{o:.0f}")
    axs[0].set_xlim(-100, 1500)
    axs[0].set_xlabel("time since failure ($\\mu$s)")
    axs[0].set_ylabel("PDC goodput (Gb/s)")
    axs[0].legend(fontsize=5)
    axs[1].set_xscale("log")
    axs[1].set_xticks([1, 10, 100, 1000])
    axs[1].set_xticklabels(["1", "10", "100", "1000"])
    axs[1].minorticks_off()
    axs[1].set_xlabel("BGP convergence (ms)")
    axs[1].set_ylabel("goodput until converged (Gb/s)")
    fig.subplots_adjust(wspace=0.55)
    save(fig, "fail")


def fig_onesided():
    ss = ["nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc"]
    fig, ax = plt.subplots(figsize=(3.3, 1.8))
    v, e = {}, {}
    for tag, t1 in [("never", 3000.0), ("tor10ms", 11000.0)]:
        v[tag], e[tag] = {}, {}
        for s in ss:
            v[tag][s], e[tag][s] = mean_ci([window_gbps(d, 2, FAIL_T, t1) for d in runs("onesided", s, tag)])
            note(f"onesided.{tag}.{s}", f"{v[tag][s]:.0f}")
    bars(ax, ["never", "tor10ms"], ss, v, e, "goodput after fault (Gb/s)")
    ax.set_xticklabels(["never detected", "ToR detects after 10 ms"])
    ax.legend(fontsize=6)
    save(fig, "onesided")


def fig_txhole():
    ss = ["nscc-obl", "nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc"]
    fig, ax = plt.subplots(figsize=(3.3, 1.6))
    v, e = {"g": {}}, {"g": {}}
    for s in ss:
        v["g"][s], e["g"][s] = mean_ci([window_gbps(d, 4, 200.0, 2000.0) for d in runs("txhole", s, "base")])
        note(f"txhole.{s}", f"{v['g'][s]:.0f}")
    bars(ax, ["g"], ss, v, e, "goodput after fault (Gb/s)")
    ax.set_xticklabels([""])
    ax.legend(fontsize=6, ncol=2)
    save(fig, "txhole")


def fig_gray():
    ss = ["nscc-obl", "nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc", "oracle"]
    fig, ax = plt.subplots(figsize=(3.3, 1.7))
    ds = [0.01, 0.1, 0.5]
    for s in ss:
        m = [mean_ci([window_gbps(d, 4, 200.0, 2000.0) for d in runs("gray", s, f"d{x}")]) for x in ds]
        ax.errorbar(ds, [x[0] for x in m], yerr=[x[1] for x in m], marker="o", ms=2.5, capsize=1.5,
                    color=COLOR[s], label=LABEL[s])
        for x, y in zip(ds, m):
            note(f"gray.{s}.d{x}", f"{y[0]:.0f}")
    for x in ds:
        nq = mean_ci([window_gbps(d, 4, 200.0, 2000.0) for d in runs("gray", "pa-nscc", f"d{x}-noq")])[0]
        note(f"gray.pa-nscc-noq.d{x}", f"{nq:.0f}")
    ax.set_xscale("log")
    ax.set_xlabel("drop fraction on one Spine$\\rightarrow$ToR link")
    ax.set_ylabel("PDC goodput (Gb/s)")
    ax.legend(fontsize=5, ncol=2)
    save(fig, "gray")


def overload(d, host=4):
    """Fraction of 1-us samples in which the busier rx port's ToR queue is above
    the ECN start threshold (0.2 Plane_BDP), and p99 episode length (us)."""
    bdp = float(meta(d)["plane_bdp"])
    p = ports(d, hosts={host})
    frac, eps = [], []
    for k in (0, 1):
        q = [x[2] for x in p[(host, k)]]
        over = [v > 0.2 * bdp for v in q]
        frac.append(sum(over) / len(over))
        run = 0
        for o in over + [False]:
            if o:
                run += 1
            elif run:
                eps.append(run)
                run = 0
    return max(frac), (pct(eps, 0.99) if eps else 0.0)


def fig_skew():
    ss = ["nscc-obl", "nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc", "oracle"]
    ks = [0.5, 0.65, 0.75, 0.9]
    fig, axs = plt.subplots(1, 2, figsize=(3.3, 1.8), sharey=True)
    for s in ss:
        g1, g2 = [], []
        for k in ks:
            g1.append(mean_ci([gp(summary(d), "flow") for d in runs("skew", s, f"k{k}")])[0])
            g2.append(mean_ci([gp(summary(d), "flow") for d in runs("skewperm", s, f"k{k}")])[0])
            note(f"skew.{s}.k{k}.goodput", f"{g1[-1]:.0f}")
            note(f"skewperm.{s}.k{k}.goodput", f"{g2[-1]:.0f}")
        axs[0].plot(ks, g1, marker="o", ms=2.5, color=COLOR[s], label=LABEL[s])
        axs[1].plot(ks, g2, marker="o", ms=2.5, color=COLOR[s])
    axs[0].set_title("one PDC", fontsize=7)
    axs[1].set_title("permutation, 128 hosts", fontsize=7)
    for ax in axs:
        ax.set_xlabel("share of EVs to rx port 0")
    axs[0].set_ylabel("goodput per PDC (Gb/s)")
    axs[0].legend(fontsize=5)
    save(fig, "skew")


def fig_arsens():
    fig, axs = plt.subplots(1, 2, figsize=(3.3, 1.6))
    xs = [2, 4, 8, 16]
    g, a = [], []
    for x in xs:
        ds = runs("arsens", "pa-nscc", f"ar{x}")
        g.append(mean_ci([gp(summary(d), "flow") for d in ds])[0])
        acks = []
        for d in ds:
            rows = summary(d)
            pk = sum(int(r["rcvd_bytes"]) for r in rows) / 4200.0
            acks.append(sum(int(r["acks"]) for r in rows) / pk)
        a.append(mean_ci(acks)[0])
        note(f"arsens.ar{x}.goodput", f"{g[-1]:.1f}")
        note(f"arsens.ar{x}.acks_per_pkt", f"{a[-1]:.3f}")
    base = []
    for d in runs("steady", "nscc-reps", "base"):
        rows = summary(d)
        base.append(sum(int(r["acks"]) for r in rows) / (sum(int(r["rcvd_bytes"]) for r in rows) / 4200.0))
    note("arsens.nscc-reps.acks_per_pkt", f"{mean_ci(base)[0]:.3f}")
    # PDS ACK header bytes per data byte: ACK_CC 12+20 B, ACK_CCX 12+28 B (UE 1.1 3.5.10.8/9)
    note("ackbytes.nscc-reps.ack_cc_pct", f"{100 * 32 * mean_ci(base)[0] / 4200:.2f}")
    note("ackbytes.pa-nscc.ack_ccx_pct", f"{100 * 40 * a[xs.index(4)] / 4200:.2f}")
    axs[0].plot(xs, g, marker="o", ms=2.5, color=COLOR["pa-nscc"])
    axs[1].plot(xs, a, marker="o", ms=2.5, color=COLOR["pa-nscc"], label=LABEL["pa-nscc"])
    axs[1].axhline(mean_ci(base)[0], color=COLOR["nscc-reps"], ls="--", lw=0.8, label=LABEL["nscc-reps"])
    for ax in axs:
        ax.set_xscale("log", base=2)
        ax.set_xlabel("AR every $n$ packets per port")
    axs[0].set_ylabel("goodput (Gb/s)")
    axs[1].set_ylabel("ACKs per data packet")
    axs[1].legend(fontsize=5)
    fig.subplots_adjust(wspace=0.55)
    save(fig, "arsens")


def fig_polar():
    ss = ["nscc-reps", "nscc-reps-to", "pa-map", "pa-nscc", "oracle"]
    fig, ax = plt.subplots(figsize=(3.3, 1.8))
    v, e = {}, {}
    for tag in ["independent", "polarized"]:
        v[tag], e[tag] = {}, {}
        for s in ss:
            v[tag][s], e[tag][s] = mean_ci([gp(summary(d), "flow") for d in runs("polar", s, tag)])
            note(f"polar.{tag}.{s}", f"{v[tag][s]:.0f}")
    bars(ax, ["independent", "polarized"], ss, v, e, "goodput per PDC (Gb/s)")
    ax.set_xticklabels(["independent hashing", "polarized hashing"])
    ax.legend(fontsize=6)
    save(fig, "polar")


def fig_fair():
    fig, ax = plt.subplots(figsize=(3.3, 1.8))
    v, e = {}, {}
    for c in ["lia", "uniform", "none"]:
        pa, re, jain = [], [], []
        for d in runs("fair", "pa-nscc", c):
            rows = summary(d)
            g = [float(r["goodput_gbps"]) for r in rows]
            pa.append(sum(float(r["goodput_gbps"]) for r in rows if r["scheme"] == "pa-nscc") / 4)
            re.append(sum(float(r["goodput_gbps"]) for r in rows if r["scheme"] == "nscc-reps") / 4)
            jain.append(sum(g) ** 2 / (len(g) * sum(x * x for x in g)))
        v[c] = {"pa-nscc": mean_ci(pa)[0], "nscc-reps": mean_ci(re)[0]}
        e[c] = {"pa-nscc": mean_ci(pa)[1], "nscc-reps": mean_ci(re)[1]}
        note(f"fair.{c}.pa", f"{v[c]['pa-nscc']:.0f}")
        note(f"fair.{c}.reps", f"{v[c]['nscc-reps']:.0f}")
        note(f"fair.{c}.jain", f"{mean_ci(jain)[0]:.3f}")
    bars(ax, ["lia", "uniform", "none"], ["pa-nscc", "nscc-reps"], v, e, "goodput per PDC (Gb/s)")
    ax.set_xticklabels(["LIA", "uniform $1/K$", "uncoupled"])
    ax.legend(fontsize=6)
    save(fig, "fair")


if __name__ == "__main__":
    for f in [fig_imbalanceN, fig_motiv, fig_sens, fig_steady, fig_incast, fig_fail,
              fig_onesided, fig_txhole, fig_gray, fig_skew, fig_arsens, fig_polar, fig_fair]:
        f()
        print("done", f.__name__)
    import glob
    from common import RESULTS
    note("suite.runs", len(glob.glob(os.path.join(RESULTS, "*", "*", "*", "*", "meta.csv"))))
    with open(os.path.join(FIGDIR, "results_numbers.txt"), "w") as fh:
        fh.write("\n".join(OUT) + "\n")
    print("\n".join(OUT))
