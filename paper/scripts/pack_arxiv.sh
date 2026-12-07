#!/usr/bin/env bash
# Build an arXiv submission tarball and prove it compiles in a clean
# directory with plain pdflatex and no shell-escape.
set -euo pipefail
cd "$(dirname "$0")/.."

pending=$( { grep -rhoE '\\pending(fig)?\{' main.tex sections figs tables || true; } | wc -l | tr -d ' ')
if [ "$pending" -gt 0 ] && [ "${ALLOW_PENDING:-0}" != 1 ]; then
	echo "PENDING: $pending placeholders remain; refusing to pack (set ALLOW_PENDING=1 for a draft)" >&2
	exit 1
fi

TEX="pdflatex -interaction=nonstopmode -halt-on-error"

# 1. Full local build so main.bbl is current. TikZ figures ship as source:
#    arXiv's TeX Live compiles them, and externalization proved unreliable.
make -s all

# 2. Copy only what arXiv needs into a clean directory.
B=arxiv-build
rm -rf "$B" && mkdir -p "$B/figs"
cp main.tex macros.tex main.bbl "$B/"
cp -R sections tables "$B/"
cp figs/*.tex "$B/figs/"
mkdir -p "$B/figs/data" && cp figs/data/*.pdf "$B/figs/data/"

# 3. Rebuild there exactly as arXiv would: pdflatex, no shell-escape, no bibtex.
( cd "$B" && $TEX -no-shell-escape main.tex >/dev/null && $TEX -no-shell-escape main.tex >/dev/null ) || {
	echo "clean rebuild failed; see $B/main.log" >&2; exit 1; }
if grep -qE "(Reference|Citation).*undefined" "$B/main.log"; then
	echo "clean rebuild has undefined references" >&2; exit 1
fi

# 4. Pack sources only (no aux/log/pdf outputs of the test build).
rm -f arxiv-submission.tar.gz
tar czf arxiv-submission.tar.gz -C "$B" main.tex macros.tex main.bbl sections tables figs
echo "OK: paper/arxiv-submission.tar.gz ($pending pending placeholders)"
