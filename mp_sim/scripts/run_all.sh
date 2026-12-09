#!/usr/bin/env bash
# Run every scenario x scheme x sweep x seed into results/. Usage:
#   scripts/run_all.sh [results_dir] [seeds]      (defaults: results, 5)
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-results}
SEEDS=${2:-5}
JOBS=${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || nproc)}
make -s all
ALL="rocelag nscc-obl nscc-reps nscc-reps-to pa-map pa-nscc oracle"
LIST=$(mktemp)
LONG=$(mktemp)
JOBS_LONG=${JOBS_LONG:-6}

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

SP="nscc-obl nscc-reps nscc-reps-to pa-map pa-nscc oracle"
job imbalanceN "nscc-obl nscc-reps pa-nscc" base
job motiv "$SP" sat0.5
job motiv "nscc-reps" sat1.0 --set lb.sat_frac=1.01
for c in lia none; do job motiv "pa-nscc" sat0.5-$c --set pa.coupling=$c; done
job steady "$ALL" base
for m in 2 4 8 16; do
	job incast "$ALL" M$m --set workload.incast_senders=$m
	# ablation: coupling rule of the sub-windows (default uniform)
	job incast "pa-nscc" M$m-none --set workload.incast_senders=$m --set pa.coupling=none
	job incast "pa-nscc" M$m-lia --set workload.incast_senders=$m --set pa.coupling=lia
done
# receive-port skew (partial polarization): one PDC, and the full fabric
for k in 0.5 0.65 0.75 0.9; do
	job skew "$SP" k$k --set topo.rx_skew=$k
	job skewperm "$SP" k$k --set topo.rx_skew=$k --set sample_interval_us=20
done
job polar "nscc-reps nscc-reps-to pa-map pa-nscc oracle" independent
job polar "nscc-reps nscc-reps-to pa-map pa-nscc oracle" polarized --set topo.hash_mode=polarized
# gray failure on one Spine->ToR link, and an undetected tx black hole
for d in 0.01 0.1 0.5; do
	job gray "$SP" d$d --set failure.drop_frac=$d
	# ablation: PA-NSCC without scattered-timeout quarantine
	job gray "pa-nscc" d$d-noq --set failure.drop_frac=$d --set pa.quarantine_max_frac=0
done
job txhole "nscc-obl nscc-reps nscc-reps-to pa-map pa-nscc" base
for c in lia uniform none; do job fair "pa-nscc" $c --set pa.coupling=$c; done
for e in 64 128 256 512; do job sens "pa-nscc" ev$e --set transport.ev_space=$e; done
for f in 0.3 0.5 0.7; do job sens "pa-nscc" pmf$f --set pa.port_mark_frac=$f; done
for a in 2 4 8 16; do job arsens "pa-nscc" ar$a --set pa.ar_every=$a; done
# hard failure, BGP convergence 1 ms .. 1 s (flow sized to outlast the run)
fail_job() {	# <list> <bgp_us> <sample_us>
	local list=$1 b=$2 smp=$3
	local dur=$((1000 + b + 2000))
	local bytes=$(( dur * 50000 ))		# 50 KB/us = 400 Gb/s
	LIST=$list job failure "$SP" bgp$b --set failure.bgp_us=$b --set duration_us=$dur \
		--set workload.flow_bytes=$bytes --set sample_interval_us=$smp
}
fail_job "$LIST" 1000 5
# sensitivity of NSCC-REPS+TO to its retirement time (default 1 s)
for b in 1000 10000; do
	for tr in 300 3000 30000 300000; do
		dur=$((1000 + b + 2000)); smp=$(( b == 1000 ? 5 : 20 ))	# as the default runs
		job failure "nscc-reps-to" bgp$b-tr$tr --set failure.bgp_us=$b --set duration_us=$dur \
			--set workload.flow_bytes=$((dur * 50000)) --set sample_interval_us=$smp --set lb.to_retire_us=$tr
	done
done
fail_job "$LIST" 10000 20
fail_job "$LONG" 100000 100
fail_job "$LONG" 1000000 100
job onesided "nscc-reps nscc-reps-to pa-map pa-nscc" never
LIST=$LONG job onesided "nscc-reps nscc-reps-to pa-map pa-nscc" tor10ms --set failure.detect_tor_us=10000 \
	--set failure.bgp_us=1000000 --set duration_us=15000 --set workload.flow_bytes=750000000 --set sample_interval_us=50

echo "$(wc -l <"$LIST") runs on $JOBS cores, $(wc -l <"$LONG") long runs on $JOBS_LONG"
xargs -P "$JOBS" -L 1 ./build/mp_sim <"$LIST" >"$OUT.log" 2>&1 || { tail "$OUT.log"; exit 1; }
xargs -P "$JOBS_LONG" -L 1 ./build/mp_sim <"$LONG" >>"$OUT.log" 2>&1 || { tail "$OUT.log"; exit 1; }
rm -f "$LIST" "$LONG"
echo "done: $OUT"
