#!/usr/bin/env bash
# Run every scenario x scheme x sweep x seed into results/. Usage:
#   scripts/run_all.sh [results_dir] [seeds]      (defaults: results, 5)
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-results}
SEEDS=${2:-5}
JOBS=${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || nproc)}
make -s all
ALL="rocelag nscc-obl nscc-reps pa-map pa-nscc oracle"
LIST=$(mktemp)

# job <config> <schemes> <tag> [--set k=v ...]
job() {
	local cfg=$1 schemes=$2 tag=$3; shift 3
	for s in $schemes; do
		for seed in $(seq 1 "$SEEDS"); do
			# resumable: skip runs that already finished
			[ -f "$OUT/$cfg/$s/$tag/$seed/meta.csv" ] && continue
			# no trailing blank: xargs -L would join it with the next line
			echo "configs/$cfg.toml --scheme $s --seed $seed --out $OUT/$cfg/$s/$tag/$seed${*:+ $*}"
		done
	done >>"$LIST"
}

job imbalanceN "nscc-obl nscc-reps pa-nscc" base
job motiv "nscc-obl nscc-reps pa-map pa-nscc oracle" sat0.5
job motiv "nscc-reps" sat1.0 --set lb.sat_frac=1.01
job steady "$ALL" base
for m in 2 4 8 16; do job incast "$ALL" M$m --set workload.incast_senders=$m; done
for b in 20 100 500; do
	for mode in drop detour; do
		job failure "nscc-obl nscc-reps pa-map pa-nscc oracle" bgp${b}_$mode \
			--set failure.bgp_us=$b --set failure.mode=$mode
	done
done
job onesided "nscc-reps pa-map pa-nscc" never
job onesided "nscc-reps pa-map pa-nscc" arp500 --set failure.detect_tor_us=500
job polar "nscc-reps pa-nscc oracle" independent
job polar "nscc-reps pa-nscc oracle" polarized --set topo.hash_mode=polarized
for c in lia uniform none; do job fair "pa-nscc" $c --set pa.coupling=$c; done
for e in 64 128 256 512; do job sens "pa-nscc" ev$e --set transport.ev_space=$e; done
for f in 0.3 0.5 0.7; do job sens "pa-nscc" pmf$f --set pa.port_mark_frac=$f; done

echo "$(wc -l <"$LIST") runs on $JOBS cores"
xargs -P "$JOBS" -L 1 ./build/mp_sim <"$LIST" >"$OUT.log" 2>&1 || { tail "$OUT.log"; exit 1; }
rm -f "$LIST"
echo "done: $OUT"
