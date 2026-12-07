# UET over Dual-Homed Single-IP Hosts — Paper and Simulator Design

Date: 2026-12-06
Status: draft for review

## 1. Intent

Write an arXiv paper, with simulation code, about how Ultra Ethernet Transport (UET)
should load-balance and run congestion control when a host has two NIC ports that
share one IP address and are dual-homed to two independent ToR switches.

Why: this access design is common in general-purpose cloud data centers and is used
in AI data centers too (e.g., Alibaba HPN's non-stacked dual-ToR). Operators depend on
it to survive host-to-ToR link failures and ToR failures. RoCE handles it today with
RoCE LAG at per-QP granularity. UET sprays per packet, and UE Specification 1.1 only
fully specifies multi-plane operation; the dual-homed single-IP case is mostly
unspecified. The paper names the gaps, proposes a fix within NSCC, and shows with
simulation that the fix works.

## 2. Goals, non-goals, anti-goals

Goals
- Problem analysis of four challenges for one PDC on a dual-homed host:
  (a) how the sender assigns ports, (b) uneven EV distribution across the receiver's
  two ports (decided by Spine ECMP), (c) EV/path adjustment after failures,
  (d) adapting NSCC to this topology.
- A concrete design (Section 5) that fits in UET with one wire change.
- A deterministic, reproducible packet-level simulator (`mp_sim`) and plotting scripts.
- A LaTeX paper (English) with the figures in Section 7.

Non-goals
- RCCC (receiver credit CC). Only NSCC.
- Dual-plane / multi-plane operation (UE 1.1 §3.6.16.6 option 1), except as discussion.
- Different IPs per port (options 2/4).
- Trimming as a dependency. The design must work with or without trimming.
- Hardware implementation.

Anti-goals (would make the work a failure even if it "works")
- Using any internal/proprietary material, data, or figures. Public sources only.
- Internal switch names. Use ToR/Leaf, Spine, Super-spine.
- A baseline that is weaker than what UE 1.1 specifies (straw-man baseline).
- Results that cannot be reproduced bit-for-bit from a seed and config.
- Normative claims about UET cited only to secondary sources; cite UE 1.1 sections.

## 3. Constraints

- Spec: UE Specification 1.1 (2026-10-12); cite as "UE 1.1 §x.y".
  Local copy: ~/Downloads/UE-Specification-1.1.pdf (.txt for search).
- Public references: Alibaba HPN (SIGCOMM'24, doi:10.1145/3651890.3672265) §4;
  SHIFT (arXiv 2512.11094); UET design (arXiv 2508.08906); REPS (UE 1.1 ref [12]);
  OpenAI MRC; RFC 7938; RFC 6356 (MPTCP LIA); Meta RoCE (SIGCOMM'24);
  upstream Linux mlx5 source (lag/lag.c, infiniband/hw/mlx5/qp.c, infiniband/core/lag.c);
  author's own book: Wang, F. (2026), UET Architecture and Programming Model,
  Zenodo, doi:10.5281/zenodo.24880024 (background only, third-person citation).
- Failure-timing numbers come from parameter sweeps, not from measured internal data.
- Simulator in C (matches repo); plots in Python (matplotlib); paper in LaTeX + TikZ.

## 4. Approaches considered (simulator)

| Approach | Trade-off | Decision |
|---|---|---|
| A. Extend `cc_sim/` | Smallest change, but it runs on wall-clock time (non-reproducible) and models one queue; cannot express Leaf-Spine or hash polarization. | Rejected |
| B. New discrete-event simulator `mp_sim/` in this repo | Full control, deterministic, close to the reference code; must be written from scratch (~2–3K lines C) and validated by us. | **Chosen by user** |
| C. Extend htsim | Most familiar to UEC reviewers, has NSCC/REPS; large external C++ codebase, unclear fit for single-IP dual-ToR routing. | Rejected for now; core algorithms are kept simulator-independent so they can be ported later. |

### 4.1 Change from the earlier plan: NSCC baseline is re-implemented from the spec

Earlier we said the baseline would link `cc/uet_cc_st.c`. Reading it shows it cannot
serve as the paper's baseline as-is:
- It reads `clock_gettime(CLOCK_MONOTONIC)` internally (5 call sites), so it runs on
  wall-clock time, not simulated time.
- RTT is in integer microseconds; at 200–400 Gb/s with a ~5 µs base RTT this is too coarse.
- It is an earlier SMaRTTrack variant (ecn_alpha, fd, aggressive_decrease), not the
  UE 1.1 §3.6.13 NSCC pseudocode.
- EV selection is internal and has no port awareness.

Decision (builder's call, flagged for the user): implement NSCC directly from the
UE 1.1 §3.6.13.5–3.6.13.7 pseudocode in `mp_sim/src/nscc.c`, used by **both** the
baselines and the proposed scheme, so the comparison is fair. `cc/uet_cc_st.c` is used
only as a cross-check in validation (Section 6.7), driven through a time shim
(`-include sim_clock.h` redefining `clock_gettime`) without modifying the library.

## 5. Proposed design (paper §4) — working name PA-NSCC (port-aware NSCC)

### 5.1 Wire change: receive port in ACK
- The destination records the ingress port (0/1) of the data packet that triggered
  an ACK/NACK and returns it in ACK_CCX (`ccx_type` reserved for this; UE 1.1 §3.5.10.9).
- Coalesced ACK: carry the ingress port of the triggering packet only (same rule the
  spec uses for EV echo).
- Backward compatible: if the peer does not support it, the source falls back to
  baseline behaviour.

### 5.2 EV → receive-port map
- Key: destination FA (shared by all PDCs from this FEP to that FA), because Spine
  ECMP hashes headers, not PDC state.
- Entry per EV: learned rx port, last-seen time, confidence (count).
- Cold start: unclassified EVs form an "unknown" pool sent under the aggregate window;
  they move to a port pool when an ACK reports their rx port.
- EV → tx port is fixed by the sender (`tx_port = EV mod P_tx` by default), satisfying
  UE 1.1 §3.6.16.6.2.

### 5.3 Sender scheduling
- `GetSendParams(free_port_list)`: pick the rx-port sub-window that has window
  available (round-robin between eligible ones, weighted by available window), then
  pick an EV from that sub-window's pool whose tx port is in `free_port_list`.
- Within a pool, path-aware selection as in REPS (reuse EVs from unmarked ACKs, skip
  marked EVs for one RTT).
- Deterministic interleave across rx ports removes the ±1/√N short-window hash
  imbalance for the PDC's own traffic.

### 5.4 Per-rx-port NSCC sub-windows
- One PDC keeps one reliability context (PSN, SACK, retransmit unchanged); the CCC
  holds K = number of rx ports sub-windows (K=2).
- Each sub-window runs the UE 1.1 NSCC state machine with its own cwnd, inflight,
  base_rtt, average delay, quick_adapt state, and MaxWnd = per-port BDP
  (matches the Plane_BDP note in UE 1.1 §3.6.17).
- Inflight accounting by the sender: for every newly acked/lost PSN (from SACK
  bitmap, NACK, inferred loss), look up the EV it was sent with, map to rx port,
  charge that sub-window. `rcvd_bytes` stays as a per-PDC consistency check.
- Coupled increase: `fair_increase` constant `fi` and additive `eta` are scaled so that
  the sum over sub-windows is no more aggressive than one NSCC CCC on a shared
  bottleneck. Default: LIA-style (RFC 6356) coupling; a simpler 1/K scaling is an
  ablation.
- MD and quick_adapt apply only to the sub-window the signal belongs to.

### 5.5 Congestion-signal attribution
- Every EV-tagged signal (ECN-marked ACK via M flag, trim NACK, SACK-inferred loss,
  RTO) is mapped EV → rx port. No reliance on `UET_TRIMMED_LASTHOP`.
- Port-level clustering: if more than `port_mark_frac` (default 0.5) of the EVs of one
  rx port were marked within the last RTT while the other port's fraction is below
  `other_port_max` (default 0.25), treat it as receive-port congestion: shift new
  sends to the other port's sub-window for one RTT (rather than skipping single EVs).
- Otherwise treat marks as path congestion and use per-EV REPS behaviour.
- This replaces the spec's 50% "signal saturated" rule for the multi-port case, which
  would otherwise switch load balancing off exactly when one of two rx ports is congested.

### 5.6 Failure and map drift
- Drift: an ACK reports an rx port different from the learned one for an EV →
  update the entry; if more than `drift_frac` of EVs drift within a window, reset the map
  for that destination and reset both sub-windows' delay state.
- Rx-port failure: if all EVs mapped to one rx port time out or go silent for
  `port_dead_rtts` RTTs while the other port's EVs are acked, mark the rx port dead:
  move all its EVs to "unknown", stop scheduling to it, probe one EV per `probe_interval`.
- Local tx-port failure: the NIC reports it; remove the port from `free_port_list`
  and remap the EVs that used it (sender-visible, unlike RoCE LAG firmware remap).

## 6. Simulator `mp_sim` specification (paper §5)

### 6.1 Core
- Discrete-event engine, binary heap, integer time in picoseconds (`uint64_t`).
- Deterministic PRNG (xoshiro256**) seeded from config; one stream per component.
- Config in TOML using the repo's existing parser `imp_shim/tomlc17.c`.
- Output: CSV per run (time series + per-flow summary) into `results/<scenario>/<run>/`.

### 6.2 Topology (default, overridable)
- Two-tier Leaf-Spine. `num_tor_pairs` dual-ToR pairs (default 8 → 16 ToRs),
  `num_spines` (default 8), `hosts_per_pair` (default 16 → 128 hosts).
- Host: 2 ports × `port_gbps` (default 200; also run 50), port0 → ToR-A, port1 → ToR-B
  of its pair. One IP per host.
- ToR uplinks: 1:1 oversubscription by default (configurable).
- Link propagation delay per hop configurable (default 500 ns); base RTT derived.

### 6.3 Routing and hashing
- ToR → Spine: ECMP over uplinks, `hash(seed_tor, 5-tuple + EV) mod n`.
- Spine → destination host: the host's /32 is reachable via ToR-A and ToR-B
  (two next hops) → `hash(seed_spine, …) mod 2` selects the rx port.
- Same-pair traffic (source and destination under the same ToR pair): ToR forwards
  to the local port if the destination's port on that ToR is up, else via Spine.
  (Matches L3-only forwarding with ARP proxy.)
- Hash family: CRC32 with per-tier seed (independent) or shared seed and shared bit
  slice (polarized mode) to model hash polarization.
- UDP encapsulation: EV is the UDP source port; dst port 4793.

### 6.4 Switch queues
- Output-queued, per egress port, `buffer_bytes` limit.
- ECN: probabilistic RED at 0.2–0.8 × Plane_BDP or deterministic 0.5 × Plane_BDP
  (UE 1.1 §3.6.17), marked at dequeue.
- Trimming: on/off; trim at 1 × Plane_BDP into a high-priority queue; drop at the
  buffer limit (2–5 × Plane_BDP when trimming is off).

### 6.5 Host / NIC / PDS model
- Per-port transmit at line rate; scheduler calls the CCC `get_send_params` with the
  free-port list.
- Simplified RUD reliability: PSN per PDC, receiver ACKs every `ack_every` packets or
  on AR, ACK carries cumulative/SACK (64-bit bitmap), EV and M flag of the triggering
  packet, `rcvd_bytes`, service time, and (PA-NSCC only) rx port.
- Retransmit on trim NACK, SACK-inferred loss, and RTO (`rto` configurable).
- Baseline LAG behaviour: when a host detects its port down, packets whose EV maps to
  that port go out the other port silently (models RoCE-LAG-style firmware remap);
  the CCC is not told.

### 6.6 Failure model
- Events at time t: host-port link down/up, ToR down/up.
- Parameters: `t_detect_host` (LACP), `t_detect_tor`, `t_withdraw` (ARP aging →
  /32 withdrawal), `t_bgp` (Spine update). Swept, not fixed.
- One-sided failure: ToR detects, host does not (or the reverse).

### 6.7 Validation (must pass before any paper result)
- Engine/topology unit tests: event order, hashing determinism, route sets, link rates.
- NSCC single-port sanity: N senders to 1 receiver converge to fair share; queue
  stays near `target_qdelay`; matches the qualitative behaviour of `cc/uet_cc_st.c`
  run under the time shim on the same scenario.
- Reproducibility: same seed + config ⇒ identical CSV (checked in CI-style test).

### 6.8 Schemes compared
| Name | Description |
|---|---|
| ROCELAG | One port per PDC, single EV (per-QP-style pinning) — prior practice reference |
| NSCC-OBL | NSCC + oblivious spraying, `tx_port = EV mod 2` (spec baseline) |
| NSCC-REPS | NSCC + REPS path-aware spraying (stronger spec baseline) |
| PA-MAP | NSCC-REPS + rx-port map + interleaved scheduling only (ablation) |
| PA-NSCC | Full design (5.1–5.6) |
| ORACLE | Knows instantaneous rx-port queue depths (upper bound) |

### 6.9 Scenarios and metrics (paper §6)
| Scenario | Metrics |
|---|---|
| Steady permutation, all-to-all | goodput, rx-port imbalance (max/mean), CDF |
| Micro-incast (M senders → one rx port window) | p50/p99 FCT, peak queue depth |
| Host-port / ToR failure, `t_withdraw` sweep | goodput vs time, recovery time, lost bytes |
| One-sided failure | black-hole duration, retransmissions |
| Hash polarization (shared-seed mode) | rx-port load ratio |
| Coexistence with single-port flows | Jain fairness |
| Sensitivity: EV space, `port_mark_frac`, coupling | goodput, FCT |
Each point: ≥ 5 seeds, report mean and 95% CI.

## 7. Paper structure and figures

Sections: 1 Introduction · 2 Background (2.1 dual-homed access; 2.2 RoCE LAG;
2.3 UET multipath) · 3 Problem analysis (3.1–3.4 = challenges a–d, 3.5 motivation
results, Table 1) · 4 Design · 5 Implementation (mp_sim) · 6 Evaluation ·
7 Discussion (dual-plane, HW cost, spec revision proposals) · 8 Related work ·
9 Conclusion.

Figures (TikZ unless "data"):
1. Intro: UET on a dual-homed host — tx port chosen by sender, rx port chosen by
   Spine hash, one congested rx port slows the whole PDC; small inset contrasting
   RoCE LAG per-QP pinning. (Builder's call: problem-first with RoCE inset.)
2. §2.1 dual-homed topology: non-stacked dual-ToR, LACP, ARP→/32, BGP; (b) failure
   withdrawal.
3. §2.2 RoCE LAG: QP → logical port → `v2p_map` → physical port; remap on failure.
4. §2.3 UET send path: PDS scheduler → GetSendParams → CCC (EV, port) → ACK → process_ev,
   single cwnd; marks where the design changes things.
5. §3.1 sequence diagram: EV bound to port0, LAG remap moves it, ACK feedback now
   describes a different path.
6. §3.2 (a) EV hash to rx ports; (b) data: imbalance vs window size N, theory vs sim.
7. §3.3 failure timeline: detect → withdraw → BGP; what CCC sees vs should do;
   one-sided variant.
8. §3.4 NSCC decision flow (ECN × delay quadrants), mixed signals on one cwnd,
   50% saturation branch.
9. §3.5 data: baseline motivation (rx-port utilization, throughput gap, recovery).
10. §4 PA-NSCC architecture.
11. §4.5 signal attribution flow.
12. §4.6 drift / port-dead state machine.
13–19. §6 data figures per scenario table above.
Table 1: challenge × spec section × existing mechanism × gap.

## 8. Repository layout

On a dedicated branch (builder's call: `paper/dual-homed`, branched from current
`feature/multipath`), not intended for an upstream PR:

```
mp_sim/   Makefile, src/{engine,topo,switch,host,pds,nscc,lb,pa,traffic,failure,stats,config,main}.c,
          include/, configs/*.toml, tests/, scripts/run_all.sh
paper/    Makefile (latexmk), main.tex, sections/*.tex, figs/*.tex (TikZ),
          plots/*.py (CSV → PDF), refs.bib
```
`results/` is git-ignored; plot scripts read from it.

### 8.1 Paper format and arXiv packaging
- Template: ACM `acmart` `sigconf` (eases later SIGCOMM/HotNets submission).
- BibTeX (not biber); `main.bbl` is shipped. Code listings use `listings`, never `minted`.
- TikZ figures externalized to PDF (`\tikzexternalize`) for the submission.
- `make arxiv`: full latexmk build → externalize TikZ → copy only needed files
  (tex, bbl, figure PDFs, non-standard sty/cls; ASCII file names only) to a clean
  temp dir → rebuild there with plain `pdflatex`, no shell-escape → pack
  `paper/arxiv-submission.tar.gz`. The target fails if the clean rebuild fails.
- Submission (done by the author on arxiv.org): primary `cs.NI`, cross-list `cs.DC`;
  endorsement may be needed; license default arXiv non-exclusive.

## 9. Left to the builder
- Exact NSCC constants follow UE 1.1 Table 3-97 defaults scaled to the link speed.
- Data-structure choices, file split, CLI flags.
- Workload message-size distributions (use a published AI collective pattern and a
  web-search-like distribution; cite sources).
- TikZ styling.

## 10. Calls made without explicit user confirmation
1. NSCC re-implemented from spec; `cc/uet_cc_st.c` used only for validation (§4.1).
2. Fig. 1 is problem-first with a RoCE LAG inset.
3. Working scheme name "PA-NSCC".
4. Work lives on branch `paper/dual-homed`; `results/` not committed.
5. Default host ports 2×200G, with 2×50G runs as a second configuration.
