# Review Fixes (C1, I1-I8, minors, rx-port FSM) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix every finding of the 2026-12-07 final review and the open TODO items, rerun the suite, and report results as they come out (author: "实事求是", regardless of effect on PA-NSCC).

**Architecture:** Simulator changes in `ccc_base.c` (new spec-faithful baseline), `ccc_pa.c` (receive-port FSM L/A/V/D/R, frozen dead EVs, trim-gated inference, dedicated probe EVs, shared tau, credit reset), config defaults (uniform coupling); suite rerun; paper text corrections.

**Tech Stack:** C99, Python/matplotlib, LaTeX.

**Spec:** review report (ledger `.superpowers/sdd/2026-12-07-review-todos/`), `paper/TODO.md`, UE 1.1 §3.6.16.5 text: with trimming, a source "might choose to avoid reusing an EV that resulted in a timeout ... for some significant period of time, long enough for routing to have reconverged"; the "take care removing too many EVs" caution applies when trimming is not used.

## Global Constraints
- Report numbers as measured; no claim survives without a number in `results_numbers.txt`.
- All tests + repro stay green; new behaviour gets tests first.
- Commit with explicit paths only.

## Review Focus
1. New baseline must follow §3.6.16.5 exactly (timeout-only, long, uncapped with trimming; separate from ECN skipping and the 50% saturation rule): `test_reps_to_retires_timed_out_ev`.
2. FSM must not oscillate D<->A after convergence: `test_dead_exit_requires_rx_port_r`.
3. Learning storm after convergence must be gone: `test_rx_dead_to_routed_after_convergence`.
4. No-trim misfire: `test_fdi_off_without_trim`.
5. Paper numbers regenerated from the new suite only.

---

### Task 1: Spec-faithful baseline NSCC-REPS+TO (C1)
**Files:** `mp_sim/src/ccc_base.c`, `mp_sim/include/config.h`, `mp_sim/src/config.c`, `mp_sim/src/ccc.c`, `mp_sim/tests/test_lb.c`
- Scheme `SCH_NSCC_REPS_TO` ("nscc-reps-to"): NSCC-REPS plus: on a timeout or SACK-inferred loss (not on trims/ECN), the EV is retired for `lb.to_retire_us` (default 1 000 000 us, i.e. BGP-scale), no cap; retirement is separate from REPS skipping and from the saturation count.
- [ ] Test `test_reps_to_retires_timed_out_ev` (retired EV not chosen for 1 s, chosen after); RED → GREEN; commit.

### Task 2: Receive-port FSM, frozen dead EVs, gating, probes, shared tau (I3, I4, minors 5,6,10, FSM TODO)
**Files:** `mp_sim/src/ccc_pa.c`, `mp_sim/include/pa.h`, `mp_sim/tests/test_pa.c`
- Per rx port state: ALIVE, DEAD (black hole), ROUTED (routing converged away from r).
- DEAD entered as today. DEAD -> ALIVE only on an ACK/NACK whose reported ingress port is r. DEAD -> ROUTED when an ACK for an EV whose raw map entry is r reports port 1-r; on entry: stop probing r, reset entries mapped to r to unknown. ROUTED -> ALIVE on any ACK reporting port r.
- Entries of a DEAD port (and of dead groups) are frozen: exempt from aging; learning-mode count considers only ALIVE ports; probes pick frozen entries (raw map), not aged ones.
- Failure-domain inference and quarantine only when `cfg.trim` is on.
- Tx-port probes use a dedicated EV per port (`ev_space + k`) that is never used for data, keeping the one-port-per-EV rule; excluded from map learning and from REPS feedback.
- tau and tx_dead live in the shared per-destination state (consistent across PDCs).
- credit[r] cleared when r goes DEAD.
- [ ] Tests: `test_dead_exit_requires_rx_port_r`, `test_rx_dead_to_routed_after_convergence`, `test_routed_to_alive_on_restore`, `test_dead_entries_not_aged`, `test_fdi_off_without_trim`, `test_tx_probe_uses_dedicated_ev`; RED → GREEN; commit.

### Task 3: Defaults and suite
**Files:** `mp_sim/src/config.c`, `mp_sim/scripts/run_all.sh`, `paper/plots/make_figs.py`, `mp_sim/scripts/validate_numbers.sh`
- Default coupling = uniform (I8; LIA and none stay as the fairness ablation).
- Add NSCC-REPS+TO to every scheme list; incast ablations (pa-nscc coupling none, lia) into the suite (minor 1).
- `validate_numbers.sh` writes validation outputs (Jain, util, qdelay, ref lib, 0.5 ms window range) to `paper/figs/data/validation.txt` (I5); run count written to results_numbers (I6).
- Rerun suite; regenerate figures and numbers; detection latency measured separately (I1) from the PA stats/ports data (time from failure to dead flag), recorded in numbers.
- [ ] Commit configs, scripts, figures.

### Task 4: Paper corrections
- [ ] C1: §3.3 and §4.6 restate §3.6.16.5 correctly; add NSCC-REPS+TO to Table 2 and every failure result; rewrite claims from the new numbers.
- [ ] I1: "never falls below 90%…" + detection latency; I2: gray attribution; I5 validation numbers; I6 run count; I7 "NSCC-REPS"; I8 coupling default stated.
- [ ] Minors: Fig 1 caption; §2.3 ack_req; Table 1 row (c); drops 9-23 us; SHOULD; design-text/code consistency (no confirmation count, strict alternation, listing unknown branch, avoid+skip); "partly" for polarization; ACK_CCX/NACK_CCX overhead in §6.5 (TODO); Fig 12 redrawn with L/A/V/D/R; abstract/intro/conclusion numbers.
- [ ] Gate: `bash paper/check.sh`; commit.

### Task 5: Final review and push
- [ ] Fresh reviewer on the branch range of this plan; one fix pass; update TODO.md; push.
