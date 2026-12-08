# Review TODOs (Paper + Simulator) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Resolve every author-independent item in `paper/TODO.md`: failure-domain inference, polarization skew, gray failures, realistic BGP times, AR policy, map aging, the open performance gaps, and all paper text items.

**Architecture:** Extend `mp_sim` (topology hash correlation, gray-failure links, PA-NSCC failure-domain inference + AR policy + map aging), add scenarios to `run_all.sh`, extend `make_figs.py`, and update the LaTeX sections. Existing interfaces stay; new behavior is behind config keys with defaults equal to today's behavior unless the item says otherwise.

**Tech Stack:** C99 (mp_sim), Python/matplotlib, LaTeX/TikZ.

**Spec:** `docs/superpowers/specs/2026-12-06-uet-dual-homed-design.md`; item list `paper/TODO.md`; decisions in the conversation of 2026-12-07 (author): don't fix polarization itself, mitigate its harm (skews 50/50, 65/35, 75/25, 90/10); micro-incast has impact (don't claim the buffer hides it); BGP convergence ~1 s; soft data-plane failures are the hard case; aggregated EV-timeout inference is essential; §6.2 keeps the UET single-path competitor (no TCP).

## Global Constraints
- All existing 57 tests + repro test stay green; every new mechanism gets unit tests first.
- Determinism unchanged (same seed ⇒ identical CSV).
- No invented numbers: every number in the paper comes from `paper/figs/data/results_numbers.txt`.
- Bib entries only with a `verified` field from the source page.
- Commit with explicit paths.

## Review Focus
1. Failure-domain inference misfiring on congestion (must not disable ports under plain incast): test `test_fdi_no_false_positive_under_incast`.
2. Map aging making steady state worse (revalidation storms): test `test_aging_no_extra_ar_when_fresh`.
3. Partial-polarization model not producing the requested skew: test `test_skew_matches_config`.
4. Long-BGP runs too slow: scenario sizes bounded so the full suite stays < 1 h.
5. Paper numbers drifting from data: `check.sh` + regenerate numbers file.

---

### Task 1: Partial-polarization (rho skew) model
**Files:** `mp_sim/src/topo.c`, `mp_sim/include/config.h`, `mp_sim/src/config.c`, `mp_sim/tests/test_topo.c`
- Config `topo.rx_skew` (fraction of EVs whose Spine choice of receive ToR is forced to ToR-A side, per (src,dst) pair; 0.5 = independent). Implement in `topo_spine_down`: draw u = hash(seed_skew, tuple)/2^32; pick port 0 if u < rx_skew else port 1 (only when hash_mode = independent; polarized unchanged).
- [ ] Test `test_skew_matches_config` (0.75 ⇒ 75%±6% of 256 EVs to port 0 for 4 (src,dst) pairs); RED → GREEN; commit.

### Task 2: Gray failures and tx-direction black hole
**Files:** `mp_sim/src/topo.c`, `mp_sim/include/topo.h`, `mp_sim/src/run.c`, `mp_sim/src/config.c`, `mp_sim/tests/test_scenarios.c`
- Failure kinds: `spine_gray` (Spine→ToR link drops fraction `drop_frac` of packets, routes stay up), `host_tx_blackhole` (host→ToR direction drops everything, host link stays up, ToR never withdraws).
- [ ] Tests `test_gray_drop_fraction` (≈drop_frac of packets lost on that link), `test_tx_blackhole_runs` (PDC completes for PA-NSCC); RED → GREEN; commit.

### Task 3: PA-NSCC failure-domain inference, AR policy, map aging, rebind relearn
**Files:** `mp_sim/src/ccc_pa.c`, `mp_sim/include/pa.h`, `mp_sim/src/config.c`, `mp_sim/tests/test_pa.c`
- Per (tau,rho) group g: timeout counter and last-ack time. Rules evaluated on every loss/ack (window = `port_dead_rtts` RTTs, require inflight > 0):
  - rx port dead (existing).
  - tx port dead: all groups with tau=k silent while tau=1-k acked ⇒ rebind tau, mark k unusable, probe with AR.
  - group dead: one (tau,rho) group silent, others acked ⇒ exclude that group, probe.
  - scattered timeouts ⇒ per-EV quarantine `quarantine_rtts` (default 64) with cap `quarantine_max_frac` (0.25).
- AR policy (single function `pa_need_ar()`): unknown EV; revalidation of stale entry; probe; per-rx-port every `ar_every` (default = cfg.ack_every); NSCC.AckRequest.
- Map aging: `seen[e]` updated when an ACK/NACK reports e; entry stale if now − seen > `map_ttl` (default 1 ms); stale EVs are sent as unknown with AR; if > 50% stale on resume ⇒ reset to learning.
- Rebind relearn fix: unknown EVs are usable whenever available (not only in learning mode), charged to the aggregate window.
- [ ] Tests: `test_fdi_tx_port_dead`, `test_fdi_group_dead`, `test_fdi_scattered_quarantine_capped`, `test_fdi_no_false_positive_under_incast`, `test_aging_revalidates_after_idle`, `test_aging_no_extra_ar_when_fresh`, `test_rebind_relearns`; RED → GREEN; commit.

### Task 4: Diagnose PA-NSCC gaps (burst FCT, full polarization)
- [ ] Instrument with the existing NSCC counters; isolate cause of +36% p99 (learning phase vs per-port max window) via ablation runs; fix if a defect, else record cause.
- [ ] Same for full polarization (227 vs 248 Gb/s).
- [ ] Ledger rulings with measured evidence; commit any fix with a test.

### Task 5: Scenarios, runs, figures
**Files:** `mp_sim/configs/*.toml`, `mp_sim/scripts/run_all.sh`, `paper/plots/make_figs.py`
- New scenarios: `skew` (permutation + 2→1 micro-incast at total = capacity, rx_skew ∈ {0.5,0.65,0.75,0.9}); `gray` (spine_gray drop 1%,10%,50%); `txhole` (host_tx_blackhole); `failure_long` (bgp ∈ {1,10,100,1000} ms, small topology, duration ≥ bgp + 50 ms); AR sensitivity (`ar_every` ∈ {2,4,8,16}).
- Metrics: goodput, per-rx-port queue peak/p99, overload-episode durations, ECN marks, trims, p99 FCT/delay, ACKs per data packet.
- [ ] Run suite; regenerate all figures and `results_numbers.txt`; commit configs, scripts, figures.

### Task 6: Paper text
**Files:** `paper/sections/*.tex`, `paper/figs/fig-polarization.tex`, `paper/refs.bib`
- [ ] Wording: abstract "single events" → failure-domain inference phrasing; intro/conclusion consistent.
- [ ] §3.2: micro-incast 2:1 example + threshold quantification; polarization classes A/B + new TikZ figure.
- [ ] §3.3/§2.1/§8: gray-failure references (verify each), BGP ~1 s, soft failures.
- [ ] §4.1: wire encoding (ACK_CCX new ccx_type, NACK_CCX nccx_type, ACK_CC alternative, coalesced ACK/SACK inference, bit budget, ACK-type agreement, sim abstraction).
- [ ] §4.3: AR policy table (+ cost numbers, spec basis §3.5.11.8.3, ACK_Gen_Trigger default 16 KB, tunable).
- [ ] §4.6: failure-domain inference (4 groups), map aging; update Fig. 12 state machine.
- [ ] Table 2/§6: NSCC-OBL/NSCC-REPS definitions + implementation choices.
- [ ] §6: new results (skew, micro-incast, gray, tx black hole, long BGP, AR sensitivity); update existing numbers.
- [ ] Gate: `bash paper/check.sh` no FAIL; commit.

### Task 7: Final independent review
- [ ] Review package of the branch since plan 2 start; fresh reviewer (opus); one fix pass; update `paper/TODO.md` checkboxes; push.
