/* Run configuration: defaults from the design spec, overrides from TOML. */
#ifndef MP_CONFIG_H
#define MP_CONFIG_H
#include "sim.h"

#define SIMTIME_NEVER UINT64_MAX
#define MAX_FAIL 8

enum scheme { SCH_ROCELAG, SCH_NSCC_OBL, SCH_NSCC_REPS, SCH_PA_MAP, SCH_PA_NSCC, SCH_ORACLE, SCH_NSCC_REPS_TO, SCH_COUNT };
enum hash_mode { HASH_INDEPENDENT, HASH_POLARIZED };
enum ecn_mode { ECN_RED, ECN_STEP };
enum wl_kind { WL_PERMUTATION, WL_ALLTOALL, WL_INCAST, WL_PAIR, WL_MIX };
/* HOST_TX: host->ToR direction drops everything while the link looks up (never detected).
 * SPINE_GRAY: Spine->ToR link drops a fraction of packets; routing stays up. */
enum fail_kind { FAIL_HOST_LINK, FAIL_TOR, FAIL_HOST_TX, FAIL_SPINE_GRAY };
enum fail_mode { FAILMODE_DROP, FAILMODE_DETOUR };
enum coupling { COUPLE_LIA, COUPLE_UNIFORM, COUPLE_NONE };

struct fail_ev {
	simtime_t t;			/* failure time */
	simtime_t restore;		/* SIMTIME_NEVER = stays down */
	enum fail_kind kind;
	int host, port, tor, spine;
	double drop_frac;		/* SPINE_GRAY */
	simtime_t detect_host;		/* delays after t; NEVER = one-sided */
	simtime_t detect_tor;
	simtime_t withdraw;		/* after ToR detection */
	simtime_t bgp;			/* after withdrawal */
	enum fail_mode mode;
};

struct sim_cfg {
	/* topology */
	int tor_pairs, spines, hosts_per_pair;
	double port_gbps, uplink_gbps;
	int uplinks_per_spine;
	simtime_t hop_delay;
	simtime_t port1_delay;		/* extra one-way delay on every host's port-1 access links */
	enum hash_mode hash_mode;
	uint32_t seed_tor, seed_spine;
	double rx_skew;			/* share of EVs whose Spine picks the port-0 ToR (0.5 = independent) */
	/* switch */
	enum ecn_mode ecn_mode;
	double ecn_min_bdp, ecn_max_bdp, ecn_step_bdp;
	bool trim;
	double trim_bdp, buffer_bdp;
	/* transport */
	int mtu_payload, hdr_bytes, ack_every, ev_space;
	double rto_factor;
	double reorder_rtts;		/* RACK-style loss inference window */
	simtime_t rto_min;
	simtime_t base_rtt;		/* 0 = derive from topology */
	/* PA-NSCC */
	double port_mark_frac, other_port_max, drift_frac, probe_interval_rtts;
	int port_dead_rtts;
	enum coupling coupling;
	double quarantine_rtts, quarantine_max_frac;
	simtime_t map_ttl;		/* rho-hat entries older than this are revalidated */
	int ar_every, unk_every;
	int block;			/* PA: packets per receive-port block */
	simtime_t ack_delay;		/* per-port ACK coalescing timer */
	double sub_maxwnd_ports;		/* sub-window cap in port BDPs (x 1.5) */	/* per-rx-port AR interval; relearn one unknown EV every N sends */
	simtime_t to_retire;		/* NSCC-REPS+TO: avoid a timed-out EV this long */
	double sat_frac;		/* REPS: stop skipping marked EVs at this fraction */
	enum scheme mix_scheme;		/* WL_MIX: scheme of every other PDC */
	/* run */
	enum scheme scheme;
	uint64_t seed;
	simtime_t duration, sample_interval;
	char out_dir[256];
	/* workload */
	enum wl_kind wl_kind;
	uint64_t flow_bytes, burst_bytes;
	int incast_senders, incast_dst, pair_src, pair_dst, flows_per_pair;
	bool bg_flow;
	simtime_t start_jitter, burst_start;
	/* failures */
	int n_fail;
	struct fail_ev fails[MAX_FAIL];
};

int cfg_defaults(struct sim_cfg *c);
int cfg_load(struct sim_cfg *c, const char *path, char *err, size_t errlen);
/* Set one dotted key (e.g. "pa.port_mark_frac") from a string value. */
int cfg_set(struct sim_cfg *c, const char *key, const char *val, char *err, size_t errlen);
const char *scheme_name(enum scheme s);

#endif
