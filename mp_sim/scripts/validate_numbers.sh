#!/usr/bin/env bash
# Record the validation numbers the paper quotes (§5) from the current build.
# Usage: scripts/validate_numbers.sh [out]   (default ../paper/figs/data/validation.txt)
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-../paper/figs/data/validation.txt}
make -s build/test_all
LOG=$(mktemp)
./build/test_all >"$LOG" 2>&1
{
	echo "tests = $(sed -nE 's/^PASS ([0-9]+)\/[0-9]+$/\1/p' "$LOG") (+ repro)"
	grep -E '^\s+\[nscc-reps(\+ref)?\] jain=' "$LOG" | sed -E 's/^ +//'
} >"$OUT"
rm -f "$LOG"
cat "$OUT"
