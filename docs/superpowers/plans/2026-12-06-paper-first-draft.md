# Paper First Draft Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A complete first draft of the arXiv paper (all sections, all diagrams, bibliography, `make arxiv`), with simulation results marked as pending placeholders.

**Architecture:** LaTeX paper in `paper/` using ACM `acmart` `sigconf`; one `.tex` file per section; TikZ diagrams one file per figure under `paper/figs/`; a `check.sh` gate that builds the paper and enforces the content rules (no undefined refs, no internal names, placeholders counted). The simulator is a separate plan (Plan 2) and fills the placeholders later.

**Tech Stack:** TeX Live 2025 (`pdflatex`, `bibtex`), `acmart`, TikZ, `listings`, GNU make, bash.

**Spec:** `docs/superpowers/specs/2026-12-06-uet-dual-homed-design.md`

## Global Constraints

- Paper language English; Chinese only in chat.
- Cite the spec as "UE 1.1 §x.y"; every section number MUST be checked against `~/Downloads/UE-Specification-1.1.txt` before it is written.
- No internal/proprietary material: forbidden tokens in `paper/` (case-sensitive, word-bounded): `LA`, `LC`, `CUF`, `XGW`, `IDC 7`, `jumbo`. Use ToR/Leaf, Spine, Super-spine.
- Public sources only; every bib entry's authors/title/venue/year verified from the source page (no recall).
- Author's book cited in third person, at most twice, background only: `wang2026uet`.
- No result numbers invented. Every pending result uses `\pending{...}`; every pending data figure uses `\pendingfig{...}`.
- arXiv rules: BibTeX not biber, `main.bbl` shipped, no `minted`/shell-escape, ASCII file names.
- Never stage untracked repo-root files: commit with explicit paths only (repo root holds internal files that must never be committed).
- Scheme name: PA-NSCC. Baselines: ROCELAG, NSCC-OBL, NSCC-REPS, PA-MAP, ORACLE.

## Review Focus

1. **Hallucinated or wrong citations** — a reader expects every reference to resolve to a real paper with correct authors. Task 1 adds `check_bib_verified` (every `@` entry carries a `note = {verified: <URL>}` field).
2. **Wrong UE 1.1 section numbers** — a reviewer checks them against the spec. Task 1 adds `check_spec_refs`: every `UE 1.1 §x.y` in `paper/sections/*.tex` must appear as a heading `x.y ` in the spec text file.
3. **Internal data leaking in** — Task 1 `check_forbidden` greps the forbidden tokens.
4. **arXiv clean build fails** though the local build works — Task 6 rebuilds in a clean dir with plain pdflatex and no shell-escape.
5. **Placeholder results mistaken for real ones** — `\pending`/`\pendingfig` render in red with a "PENDING" label; `check.sh` prints their count and `make arxiv` refuses to pack while count > 0 unless `ALLOW_PENDING=1`.

---

### Task 1: Branch, toolchain, paper skeleton and check gate

**Files:**
- Create: `paper/Makefile`, `paper/main.tex`, `paper/macros.tex`, `paper/refs.bib`, `paper/sections/{abstract,intro,background,problem,design,impl,eval,discussion,related,conclusion}.tex`, `paper/check.sh`, `paper/.gitignore`
- Modify: `.git/info/exclude` (local only, not committed)

**Interfaces:**
- Produces: `make -C paper` → `paper/main.pdf`; `paper/check.sh` exit 0 = pass; macros `\pending{text}`, `\pendingfig{caption-text}{label}`, `\uespec{x.y}` (prints "UE 1.1 §x.y"), `\panscc` (prints "PA-NSCC").

- [ ] **Step 1: Create branch and protect internal files**
```bash
git switch -c paper/dual-homed
printf '%s\n' '*.pptx' '*架构*.pdf' 'results/' >> .git/info/exclude
git status --short   # internal pptx/pdf no longer listed
```

- [ ] **Step 2: Install TeX packages (user runs; needs sudo)**
```bash
sudo tlmgr update --self && sudo tlmgr install latexmk acmart totpages environ trimspaces ncctools comment hyperxmp ifmtarg xstring libertine newtx inconsolata preprint xkeyval fontaxes kastrup
kpsewhich acmart.cls    # prints a path
```

- [ ] **Step 3: Write `paper/check.sh` (the failing gate)**
Functions, each printing `FAIL <name>: <detail>` and setting exit 1:
`check_build` (`make -C paper` succeeds), `check_undefined` (main.log has no `undefined` reference/citation warnings), `check_forbidden` (`grep -nwE 'LA|LC|CUF|XGW|IDC 7|jumbo' paper/sections paper/figs paper/main.tex`), `check_spec_refs` (extract `\uespec{x.y}` args; each must match `^x\.y ` in `$UE_SPEC_TXT`, default `~/Downloads/UE-Specification-1.1.txt`), `check_bib_verified` (every `@type{` entry in refs.bib has `note = {verified:`), `check_ascii_names` (`find paper -name '*[! -~]*'` empty). Finally print `PENDING: <n>` = count of `\pending{` + `\pendingfig{`.

- [ ] **Step 4: Run gate, expect failure**
Run: `bash paper/check.sh`  Expected: `FAIL check_build` (no main.tex yet).

- [ ] **Step 5: Write skeleton**
`main.tex`: `\documentclass[sigconf,nonacm]{acmart}`, `\input{macros}`, title "Spraying over Dual-Homed Hosts: Multi-Port Load Balancing and Congestion Control for Ultra Ethernet Transport", author F. Wang (affiliation left as `\pending{affiliation}`), `\input` each section in order, `\bibliographystyle{ACM-Reference-Format}`, `\bibliography{refs}`. Each section file holds only its `\section{}` heading. `Makefile`: target `all` runs pdflatex, bibtex, pdflatex ×2 (latexmk optional); `clean`. `.gitignore`: LaTeX aux files, `*.pdf` except `figs/**/*.pdf`, `arxiv-build/`, `*.tar.gz`.
`refs.bib` starts with the two entries already verified in this session:
`qian2024hpn` (Qian, Xi, Cao, Gao, Xu, Guan, Fu, Shi, Zhu, Miao, Wang C., Wang P., Zhang, Zeng, Ruan, Yao, Zhai, Cai; "Alibaba HPN: A Data Center Network for Large Language Model Training"; SIGCOMM 2024; doi 10.1145/3651890.3672265; `note={verified: https://ennanzhai.github.io/pub/sigcomm24-hpn.pdf}`) and `wang2026uet` (as in spec §3; `note={verified: https://doi.org/10.5281/zenodo.24880024}`), plus `uespec11` (Ultra Ethernet Consortium, "Ultra Ethernet Specification v1.1", 2026-10-12; `note={verified: local copy UE-Specification-1.1.pdf}`).

- [ ] **Step 6: Run gate, expect pass**
Run: `bash paper/check.sh`  Expected: no `FAIL`, `PENDING: 1`.

- [ ] **Step 7: Commit**
```bash
git add paper/ docs/superpowers/specs/2026-12-06-uet-dual-homed-design.md docs/superpowers/plans/2026-12-06-paper-first-draft.md
git commit -m "paper: skeleton, build and content gate for dual-homed UET paper"
```

### Task 2: §1 Introduction and §2 Background with Figs 1–4

**Files:**
- Modify: `paper/sections/intro.tex`, `paper/sections/background.tex`, `paper/refs.bib`
- Create: `paper/figs/fig1-overview.tex`, `fig2-dualhomed.tex`, `fig3-rocelag.tex`, `fig4-uet-sendpath.tex`

**Interfaces:**
- Consumes: Task 1 macros.
- Produces: labels `fig:overview`, `fig:dualhomed`, `fig:rocelag`, `fig:sendpath`, `sec:bg-dualhomed`, `sec:bg-rocelag`, `sec:bg-uet`.

Content each paragraph must carry (sources in brackets):
- Intro: dual-homed single-IP access is common in cloud and AI DCs [qian2024hpn §4: two ports, same IP and MAC, two independent ToRs; >40% of critical failures from stacked dual-ToR]; UET sprays per packet; UE 1.1 fully specifies only multi-plane (\uespec{3.6.16.6}); four challenges a–d; three contributions (analysis, PA-NSCC, mp_sim evaluation `\pending{headline result}`).
- §2.1 non-stacked dual-ToR: LACP sysID from 00:00:5E:00:01:01 + portID offset; ARP proxy; ARP→/32 host routes in BGP; withdrawal on failure [qian2024hpn §4.2]; BGP-only DC routing [rfc7938].
- §2.2 RoCE LAG from upstream mlx5 source: per-QP `lag_tx_port_affinity` (round-robin at RESET→INIT, or bond hash via `xmit_slave`); firmware `v2p_map` logical→physical; on lower-state change the driver remaps (`mlx5_infer_tx_affinity_mapping`, MODIFY_LAG), QP untouched; bond must contain exactly all PF ports. Cite a bib entry `linux-mlx5-lag` (`@misc`, torvalds/linux path `drivers/net/ethernet/mellanox/mlx5/core/lag/lag.c`, note verified with the GitHub URL).
- §2.3 UET multipath: EV, GetSendParams(free\_port\_list) (\uespec{3.6.12}), oblivious vs path-aware spraying and REPS (\uespec{3.6.16}), EV→port MUST be consistent (\uespec{3.6.16.6}), NSCC single cwnd (\uespec{3.6.13}); background pointer to wang2026uet (third person).
- Figures as in spec §7 items 1–4 (Fig 1 problem-first with RoCE LAG inset).

- [ ] **Step 1: Add bib entries `rfc7938`, `linux-mlx5-lag`, `reps`, `uet-design-arxiv` (arXiv 2508.08906) — open each source URL, copy authors/title/venue/year exactly, add `note={verified: URL}`**
- [ ] **Step 2: Write the four TikZ figures and the two sections**
- [ ] **Step 3: Run gate** — Run: `bash paper/check.sh` Expected: no `FAIL`; open `paper/main.pdf` pages 1–3 and confirm Figs 1–4 render without overlapping text.
- [ ] **Step 4: Commit** — `git add paper/ && git commit -m "paper: introduction and background with figures 1-4"`

### Task 3: §3 Problem analysis with Figs 5–9 and Table 1

**Files:**
- Modify: `paper/sections/problem.tex`
- Create: `paper/figs/fig5-remap-seq.tex`, `fig6a-ev-hash.tex`, `fig7-failure-timeline.tex`, `fig8-nscc-flow.tex`, `paper/tables/tab1-gaps.tex`

**Interfaces:**
- Produces: labels `sec:prob-a`…`sec:prob-d`, `sec:prob-motiv`, `fig:remap`, `fig:evhash`, `fig:imbalanceN` (pending), `fig:timeline`, `fig:nsccflow`, `fig:motiv` (pending), `tab:gaps`.

Content:
- 3.1 (a) tx port: GetSendParams leaves EV→port policy open; host-side LAG remap silently breaks EV→port consistency (Fig 5).
- 3.2 (b) rx port chosen by Spine ECMP over two /32 next hops; sender blind; short-window imbalance ≈ ±1/√N with N packets in window — derive: rx-port count ~ Binomial(N, ½), std = √N/2, relative deviation 1/√N; hash polarization when tiers share hash bits [qian2024hpn §1 on polarization]; multi-sender micro-incast. Fig 6b data = `\pendingfig`.
- 3.3 (c) failure timeline: detect → /32 withdraw → BGP convergence; CCC sees scattered EV timeouts (\uespec{3.6.16.5}); one-sided failure; withdrawal delay treated as a swept parameter (no measured numbers).
- 3.4 (d) NSCC: single cwnd (\uespec{3.6.13}); ECN×delay quadrants; mixed per-port signals; quick\_adapt sets cwnd from achieved goodput; OnNACK treats last-hop congestion as not load-balanceable (\uespec{3.6.12}); 50 % saturation default (\uespec{3.6.16.4}) coincides with one-of-two rx ports congested — stated as hypothesis to be tested.
- 3.5 motivation: `\pendingfig{Baseline NSCC: rx-port utilization, throughput gap, recovery}{fig:motiv}`.
- Table 1: rows a–d; columns spec section, existing mechanism, gap.

- [ ] **Step 1: Re-verify every § number used against the spec text** — Run: `UE_SPEC_TXT=~/Downloads/UE-Specification-1.1.txt bash paper/check.sh` after writing; `check_spec_refs` must pass.
- [ ] **Step 2: Write figures, table and section**
- [ ] **Step 3: Run gate** — Expected: no `FAIL`.
- [ ] **Step 4: Commit** — `git add paper/ && git commit -m "paper: problem analysis with figures 5-9 and table 1"`

### Task 4: §4 Design with Figs 10–12

**Files:**
- Modify: `paper/sections/design.tex`
- Create: `paper/figs/fig10-pansc-arch.tex`, `fig11-attribution.tex`, `fig12-drift-fsm.tex`

**Interfaces:**
- Produces: labels `sec:design-ack`, `sec:design-map`, `sec:design-sched`, `sec:design-subwin`, `sec:design-attr`, `sec:design-fail`, `fig:arch`, `fig:attr`, `fig:fsm`; `algorithm` pseudocode blocks via `listings` (no `algorithm2e` dependency).

Content: spec §5.1–5.6 verbatim in substance, including parameter names and defaults `port_mark_frac=0.5`, `other_port_max=0.25`, `drift_frac`, `port_dead_rtts`, `probe_interval`; LIA coupling [rfc6356]; per-sub-window MaxWnd = per-port BDP (\uespec{3.6.17}); ACK\_CCX extension (\uespec{3.5.10.9}); backward compatibility. One pseudocode listing for GetSendParams and one for OnAck/OnSignal attribution.

- [ ] **Step 1: Add bib `rfc6356` (verified)**
- [ ] **Step 2: Write figures, listings, section**
- [ ] **Step 3: Run gate** — Expected: no `FAIL`.
- [ ] **Step 4: Commit** — `git add paper/ && git commit -m "paper: PA-NSCC design with figures 10-12"`

### Task 5: §5–§9 and abstract

**Files:**
- Modify: `paper/sections/{impl,eval,discussion,related,conclusion,abstract}.tex`, `paper/refs.bib`

**Interfaces:**
- Produces: labels `sec:impl`, `sec:eval`, `fig:eval-steady` … `fig:eval-sens` (all `\pendingfig`, Figs 13–19), `tab:schemes`.

Content:
- §5 mp_sim: spec §6.1–6.7 (ps-integer time, xoshiro256**, TOML config, topology defaults 8 ToR pairs/8 Spines/128 hosts/2×200G, per-tier hash seeds and polarized mode, ECN/trim thresholds per \uespec{3.6.17}, simplified RUD, failure parameters, validation incl. cross-check with the repo's reference CC library under a time shim).
- §6: schemes table (spec §6.8); one subsection per scenario (spec §6.9) with method text and `\pendingfig` + `\pending{finding}`; ≥5 seeds, mean and 95 % CI.
- §7 discussion: relation to dual-plane (HPN Tier2 port0→port0), HW cost of per-port sub-windows, proposed spec revisions (rx port in ACK\_CCX; per-port saturation rule).
- §8 related work: dual-ToR/failure (qian2024hpn, shift), spraying/LB (reps, mrc, multiplane-hyperx 2604.23519, spraying-challenge 2407.00550), multipath CC (rfc6356), RoCE at scale (meta-roce-sigcomm24), UET (uet-design-arxiv, wang2026uet).
- Abstract ≤ 200 words, headline result `\pending{}`.

- [ ] **Step 1: Add and verify bib entries `shift`, `mrc`, `multiplane-hyperx`, `spraying-challenge`, `meta-roce-sigcomm24`**
- [ ] **Step 2: Write sections**
- [ ] **Step 3: Run gate** — Expected: no `FAIL`; `PENDING:` count printed (expected > 0).
- [ ] **Step 4: Commit** — `git add paper/ && git commit -m "paper: implementation, evaluation plan, discussion, related work"`

### Task 6: `make arxiv` packaging

**Files:**
- Modify: `paper/Makefile`, `paper/main.tex` (add `\usetikzlibrary{external}` + `\tikzexternalize[prefix=figs/ext/]` guarded by `\ifdefined\ARXIVBUILD`)
- Create: `paper/scripts/pack_arxiv.sh`

**Interfaces:**
- Produces: `make -C paper arxiv` → `paper/arxiv-submission.tar.gz`; exits non-zero if clean rebuild fails or PENDING > 0 without `ALLOW_PENDING=1`.

- [ ] **Step 1: Run the target before it exists** — `make -C paper arxiv` Expected: `No rule to make target 'arxiv'`.
- [ ] **Step 2: Implement `pack_arxiv.sh`**: full build (externalized TikZ PDFs) → copy `main.tex macros.tex sections/ tables/ figs/ext/*.pdf main.bbl` and non-standard sty/cls into `arxiv-build/` → in that dir run `pdflatex -no-shell-escape main.tex` twice → on success `tar czf arxiv-submission.tar.gz -C arxiv-build .`.
- [ ] **Step 3: Verify** — Run: `ALLOW_PENDING=1 make -C paper arxiv && tar tzf paper/arxiv-submission.tar.gz | head` Expected: `main.tex`, `main.bbl`, `figs/ext/*.pdf` listed, no `.aux/.log`. Run without `ALLOW_PENDING`: expected non-zero exit with `PENDING: <n>`.
- [ ] **Step 4: Commit** — `git add paper/Makefile paper/main.tex paper/scripts/pack_arxiv.sh && git commit -m "paper: make arxiv packaging with clean rebuild check"`

---

Plan 2 (`mp_sim` simulator, spec §6) is written after this draft is reviewed; it replaces every `\pending`/`\pendingfig`.
