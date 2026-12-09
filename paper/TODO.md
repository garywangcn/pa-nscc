# Paper review TODO

## Wording
- [x] Abstract: "detects port failures as single events" is ambiguous (reads as if the
      rx port in ACKs detects failures). Proposed: "declares a receive port failed when
      all of its EVs stop being acknowledged, instead of retiring them one at a time".
      Check intro/§4.6/conclusion for the same phrasing. (raised 2026-12-07)

## Hash polarization (decided 2026-12-07: don't fix polarization itself, mitigate its harm)
- [x] Add a partial-polarization model to mp_sim: Spine hash partially correlated with the
      ToR hash so that the EV->rx-port map rho is skewed per (src, dst) pair. Skew levels:
      50/50, 65/35, 75/25 (~HPN's 3x), 90/10.
- [x] Experiment: baselines vs PA-NSCC under each skew — goodput, rx-port load ratio, p99.
      Expectation: PA-NSCC rebalances via per-rx-port EV selection (class A harm).
- [x] Full polarization (class B: half of Spine->ToR downlinks carry no traffic): find why
      PA-NSCC is below NSCC-REPS (227 vs 248 Gb/s); target at least parity.
- [x] Paper: state PA-NSCC does not remove polarization but removes the rx-port skew it
      causes; capacity loss from fully correlated hashing needs per-tier independent hashing.
- [x] New TikZ figure: hash polarization diagram. Server 1 (ports -> ToR-A/ToR-B), 8 Spines,
      Server 2 (ports -> ToR-C/ToR-D); same hash h at ToR (h mod 8) and Spine (h mod 2):
      even Spines only reach ToR-C, odd Spines only ToR-D, the other 8 Spine->ToR links idle
      (class B); plus partial correlation giving a skewed rx-port split (class A).
      Place in §3.2 (polarization paragraph) or §6.3.

## Micro-incast from rx-port imbalance (author: it does have impact — do not claim the buffer hides it)
- [x] §3.2 micro-incast paragraph: explain the 2:1 case precisely, e.g. server1 port0 -> ToR-A
      -> Spine1 -> ToR-C and server1 port1 -> ToR-B -> Spine1 -> ToR-C: Spine1->ToR-C (400G)
      is fine, the 2:1 is at ToR-C -> server2 port0 (200G). Total load <= receiver capacity,
      yet one rx port is overloaded while the other idles.
- [x] Quantify with the §3.6.17 thresholds (200G, base RTT ~4.5 us, Plane_BDP ~113 KB, queue
      grows ~25 KB/us under 2:1): ECN starts ~0.9 us, all marked ~3.6 us, trim ~4.5 us
      (~1 RTT), drop at 5 BDP ~23 us without trim. Buffer absorbs < ~1 us; longer episodes
      add queueing delay, ECN marks (NSCC reacts >= 1 RTT later) and trims/retransmissions.
- [x] Experiment (combine with partial-polarization skews 50/50, 65/35, 75/25, 90/10):
      2 senders (or 1 sender's two ports) to one receiver, total = receiver capacity.
      Metrics: per-rx-port ToR queue (peak, p99), duration distribution of overload
      episodes, ECN mark rate, trims, p99 packet delay / FCT. Schemes: OBL, REPS, PA-MAP,
      PA-NSCC, ORACLE. State honestly that PA-NSCC can only react (~1 RTT) to cross-sender
      coincidences, but removes sender-side and skew-induced imbalance.

## Soft failures / gray failure (author 2026-12-07: BGP recovery ~1 s; soft breaks such as a
## switch data-plane black hole with a healthy routing protocol are the hard case)
- [x] References to read, verify (authors/venue from the source page) and cite in §2.1/§3.3/§8:
      - Huang et al., "Gray Failure: The Achilles' Heel of Cloud-Scale Systems", HotOS 2017
        (silent drops; routing does not reroute; differential observability).
      - Tan et al., NetBouncer, NSDI 2019 (probing to localize gray link/device failures).
      - Arzani et al., 007, NSDI 2018 (end-host diagnosis of packet drops).
      - FANcY, SIGCOMM 2022 (data-plane counters to detect gray failures; ISP focus).
      - FlowPulse, HotNets 2025 (silent faults in per-packet load-balanced networks).
      - SprayCheck, arXiv 2605.03702 (gray failures in adaptive-routing / spraying networks;
        preprint).
- [x] Failure sweep: real BGP convergence is ~1 s (ms-to-s, not the current 20/100/500 us);
      extend the sweep and run length accordingly.
- [x] Our "one-sided, never detected" case models a host-link black hole with healthy routing.
      Consider adding a switch-internal gray failure (a Spine/ToR link dropping a fraction of
      packets while BGP stays up): affects some EVs on any rx port, so it exercises per-EV
      avoidance rather than PA-NSCC's port-dead logic.

## Failure-domain inference from aggregated EV timeouts (author: essential for us)
- [x] Rationale for the paper: with trimming, congestion loss is reported by NACKs, so RTOs
      come almost only from failures — a clean failure signal; aggregation also answers
      UE 1.1 §3.6.16.5's caution about removing too many EVs.
- [x] Design: group EVs by (tau(e), rho(e)) = 4 groups and infer the failure domain from
      where timeouts concentrate (persistently, over N RTTs):
      - all rho=r EVs time out            -> rx port r / its ToR dead (implemented today)
      - all tau=k EVs time out            -> local tx port k black-holed, host unaware
                                             -> disable tx port k, rebind EVs (NOT implemented)
      - only one (tau, rho) group         -> that path segment -> disable that group
      - scattered EVs, no port pattern    -> fabric gray failure (partial drops in Spine/ToR)
                                             -> per-EV quarantine much longer than REPS's 1 RTT,
                                                with a cap on quarantined EVs
- [x] Simulator: add tx-direction one-sided black hole, switch-internal partial-drop gray
      failure, and BGP convergence on the ~1 s scale; evaluate against REPS.
- [x] Paper: promote "rx-port dead detection" to "failure-domain inference from aggregated EV
      timeouts" as a core contribution (§4.6, abstract, intro).

## Burst FCT
- [x] Find the cause of PA-NSCC's higher p99 burst FCT into a shared port (+36% at M=2,4);
      suspects: map-learning phase per short PDC, per-port max window. Fix or document.

## Design text
- [x] §4.1: state explicitly that a NACK for a trimmed packet also returns the ingress port,
      encoded via NACK_CCX nccx_type (UE 1.1 §3.5.10.13), consistent with §7. Already
      implemented in mp_sim (transport.c rx_data trimmed branch; ccc_pa.c pa_loss learns it).

- [x] Table 2 / §6 intro: say NSCC-OBL and NSCC-REPS are our labels and explain them briefly:
      - NSCC-OBL: NSCC (UE 1.1 §3.6.13) + oblivious spraying (§3.6.16.3) — EVs used in a
        pseudo-random full-cycle order, no feedback.
      - NSCC-REPS: NSCC + path-aware spraying per REPS (§3.6.16.4, option 1; Bonato et al.,
        arXiv 2407.21625) — reuse EVs of unmarked ACKs, skip marked EVs for one RTT, stop
        skipping when >= 50% are marked.
      Both are combinations UE 1.1 permits (§3.6.12 process_ev). Also list our implementation
      choices: tau(e) = e mod 2, 8-entry recycle ring, RACK-style loss window of 3 RTTs.

- [x] §4.3 per-port ACK requests: state the cost and the alternative.
      Change size: sender CCC only (per-rx-port counter + NSCC.AckRequest); no wire change
      (pds.flags.ar, GetSendParams ack_req, UE 1.1 §3.6.12); receiver unchanged.
      Measured (64 MB, 2x200G): ACKs per data packet 0.253 (NSCC-REPS) vs 0.378 (PA-MAP),
      0.397 (PA-NSCC) = +50-57% ACKs; reverse bandwidth ~0.6% of data; real cost is NIC
      packet rate. Alternatives: receiver coalesces per ingress port (ACK every 4 packets per
      port) -> zero extra ACKs, needs receiver support but no wire change; or sender AR every
      8 packets per port (about half the extra ACKs, slower per-port feedback).
      Consider evaluating the receiver per-port coalescing variant in mp_sim.

- [x] Wire encoding of the rx port — make explicit in §4.1 (solution) and the design spec:
      - Spec baseline: no ACK format carries the ingress port (ACK, ACK_CC, ACK_CCX); NSCC needs
        ACK_CC and/or ACK_CCX (§3.5.10.8-9), so ACK_CCX support is NOT mandatory in UE 1.1;
        today's ccx_types are NSCC_CSIG (0) and RCCC_CSIG (Tables 3-94/3-95).
      - Our scheme: rx port carried ONLY in ACK_CCX with a new ccx_type, and in NACK_CCX with a
        new nccx_type; basic ACK and ACK_CC do not carry it (ACK_CC cc_flags rsvd bits = only an
        alternative, mention in one sentence). Both ends MUST support the new types to get
        PA-NSCC; otherwise fall back to single-window NSCC.
      - Coalesced ACK / SACK: only the triggering PSN's port is reported; other PSNs covered by
        CACK/SACK get their port inferred from the sender's PSN->EV record and rho-hat (state it
        is inference, wrong while rho-hat is stale). Optional exact variant: 64-bit port bitmap
        aligned with sack_bitmap, or per-port byte counters.
      - Bit budget: lay out the 128-bit ack_ccx_state of the new ccx_type — NSCC fields
        (rcvd_bytes, ooo_count, rc, rcvr_cwnd_pend), port bits, optional CSIG, optional
        64-bit port bitmap — and check it fits.
      - How endpoints agree on the ACK type (configuration vs negotiation); UE 1.1 has no
        negotiation procedure for it.
      - Note the simulator abstracts the encoding (ack_rx_port field on every ACK/NACK).

## Open items
- [x] Author affiliation (only remaining \pending in the PDF).
- [x] Verify in the body text: SHIFT's statement on dual-port NICs / dual-ToR cost;
      Multi-Plane HyperX "requires NICs to spray across ports".
- [x] Author to confirm presenting "ingress port in ACK" as own design.
- [x] Final independent review of the simulator (plan 2) and the updated paper text (done in plan 4).

## ACK_CCX / NACK_CCX overhead (raised 2026-12-07)
- [x] §6.5: besides ACK count (0.306 -> 0.423 ACK/pkt), report the per-ACK size: NSCC-REPS sends
      every ACK as ACK_CC (12+20 = 32 B), PA-NSCC every ACK as ACK_CCX (12+28 = 40 B)
      (UE 1.1 §3.5.10.8/9): PDS-header bytes 0.23% -> 0.40% of data (4200 B packets);
      lower-layer headers are the same per ACK for both.
- [x] Report NACK (= trim) counts: steady state negligible (PA-NSCC 0, NSCC-REPS 0.0001/pkt);
      incast M=8 with shared port PA-NSCC 0.103 vs NSCC-REPS 0.060 NACK/pkt (+70%), same cause
      as the burst-FCT cost (coupled per-port sub-windows).
- [x] Model ACK sizes per format in mp_sim: not needed. Each scheme uses one format for all ACKs
      (baseline ACK_CC, PA-NSCC ACK_CCX; NACKs likewise NACK / NACK_CCX), so the byte overhead
      is exactly ACK count x header size; the reverse path is < 1% loaded, so the size has no
      effect on the forward results. (decided 2026-12-08)
- [x] Note rx_trims counts trims at ToR->host ports only.

## Receive-port state machine (raised 2026-12-07)
States per (PDC, rx port r): L learning -> A alive <-> V avoid (1 RTT congestion) ;
A -> D dead/black hole (group silence) ; D -> A when an ACK/NACK REPORTS rx_port = r ;
D -> R routed-away when probe/ACKs for r's EVs report rx_port = o (routing converged) ;
R -> A when EVs report rx_port = r again and fresh mapped(r) >= 8 ; any -> L on map reset/aging.
- [x] Fix D exit: leave D only on an ACK/NACK whose reported ingress port is r (today any ACK
      of a psn in group (tau, r) clears dead[r], wrongly after BGP convergence).
- [x] Add state R: no EVs map to r after convergence; stop probing; do not fall back to
      learning mode (today mapped(r)=0 keeps the PDC in learning: every packet unknown + AR).
- [x] Stop probes once R is entered; R -> A detected passively via drift (ACK rx_port = r).
- [x] Sender port down/up (host-detected and inferred tx_dead) and switch cases documented
      against the FSM: receiver ToR = rx port failure; sender ToR = tx port; Spine = scattered
      timeouts -> quarantine expiry re-tests EVs, ECMP rehash -> drift / reset; idle-time
      changes -> map aging.
- [x] Tests: test_rx_dead_to_routed_after_convergence (no probes, no learning storm),
      test_routed_to_alive_on_restore, test_dead_exit_requires_rx_port_r.
- [x] Paper: redraw Fig. 12 with L/A/V/D/R and the transitions above; §4.6 text.
- [x] Rerun failure / onesided / txhole scenarios after the fix; update figures and numbers.

## Final review findings (2026-12-07, plan 4: docs/superpowers/plans/2026-12-08-review-fixes.md)
- [x] C1 spec-faithful baseline NSCC-REPS+TO (UE 1.1 3.6.16.5: with trimming, avoid a timed-out EV
      until routing reconverges, uncapped); §3.3/§4.6 restated.
- [x] C1 results: add NSCC-REPS+TO to every result and rewrite the claims from the new numbers.
- [x] I1 "5 us" -> never below 90% + measured detection latency (~20 us).
- [x] I2 gray-failure attribution (map + per-port scheduling vs quarantine; noq ablation run).
- [x] I3 dead-port entries frozen (no aging), probes from frozen entries.
- [x] I4 failure-domain inference + quarantine only with trimming; stated in §4.6.
- [x] I5 validation numbers from validation.txt; I6 run count; I7 "NSCC-REPS"; I8 uniform default.
- [x] Minors in §4 text (no confirmation count, strict alternation, listing, avoid+skip, SHOULD,
      dedicated tx-probe EVs, shared tau, credit cleared on DEAD), Table 1, Fig 1, §2.3 ack_req,
      drops 9-23 us.
- [x] Minors depending on numbers: polarization "partly", incast ablations from the suite.

## Deferred minors from the plan-4 final review (2026-12-08)
- [x] NSCC-REPS+TO retirement not gated on trim (no no-trim runs use it).
- [x] evpool_marked_frac counts retired EVs in the denominator.
- [x] ccc_base: explicit scheme checks instead of `!= NSCC_OBL`.
- [x] Shared tx_dead with per-PDC probe timers (N x probes, per-PDC stats under-report).
- [x] PDC B stays DEAD when PDC A goes ROUTED and clears shared entries.
- [x] test_reps_to_retires_timed_out_ev does not check reuse after expiry.
- [x] NSCC-REPS+TO not in the polar scenario; to_retire sensitivity sweep.
(ACK overhead resolved: ACK_CC 32 B, ACK_CCX 40 B -> 0.23% vs 0.40%, in results_numbers.)

## Notes (2026-12-07)
- Micro-incast experiment: implemented as the receive-port skew scenarios (one PDC, total =
  receiver capacity; and full fabric). The "time above ECN threshold" metric was dropped:
  NSCC operates above the ECN start threshold by design whenever the link is full.
- FANcY (SIGCOMM 2022): verified from the author's PDF and cited in §8 (related work). arXiv 2605.03702 is
  SpraySense (NSDI 2027), not "SprayCheck".
- Burst FCT gap and full-polarization deficit: caused by coupled per-port sub-windows at
  shared bottlenecks (PA-MAP matches the baseline); documented, not fixed.
- Author: no affiliation ("Independent Researcher"); ingress-port-in-ACK presented as the
  author's design; SHIFT sentence no longer claims extra configuration.
