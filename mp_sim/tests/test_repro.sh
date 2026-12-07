#!/usr/bin/env bash
# Same config + seed must give byte-identical CSVs; another seed must differ.
set -euo pipefail
cd "$(dirname "$0")/.."
B=build/repro
SET="--set topo.tor_pairs=4 --set topo.hosts_per_pair=4 --set duration_us=200 --set sample_interval_us=5"
for s in pa-nscc nscc-reps; do
	./build/mp_sim configs/steady.toml --scheme $s --seed 7 --out $B/$s/a $SET >/dev/null
	./build/mp_sim configs/steady.toml --scheme $s --seed 7 --out $B/$s/b $SET >/dev/null
	./build/mp_sim configs/steady.toml --scheme $s --seed 8 --out $B/$s/c $SET >/dev/null
	for f in summary.csv ports.csv meta.csv; do
		cmp -s $B/$s/a/$f $B/$s/b/$f || { echo "FAIL test_repro_identical_csv: $s/$f differs for equal seeds"; exit 1; }
	done
	if cmp -s $B/$s/a/summary.csv $B/$s/c/summary.csv; then
		echo "FAIL test_repro_identical_csv: $s seeds 7 and 8 identical"; exit 1
	fi
done
echo "PASS test_repro_identical_csv"
