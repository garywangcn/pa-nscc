/* Configuration registry: every key has a type and an offset. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "config.h"
#include "tomlc17.h"

enum ktype { K_INT, K_DBL, K_BOOL, K_US, K_U64, K_U32, K_STR, K_SCHEME, K_HASH, K_ECN, K_WL, K_COUPLE };

struct key { const char *name; enum ktype t; size_t off; };

#define F(f) offsetof(struct sim_cfg, f)
static const struct key keys[] = {
	{ "topo.tor_pairs", K_INT, F(tor_pairs) },
	{ "topo.spines", K_INT, F(spines) },
	{ "topo.hosts_per_pair", K_INT, F(hosts_per_pair) },
	{ "topo.port_gbps", K_DBL, F(port_gbps) },
	{ "topo.uplink_gbps", K_DBL, F(uplink_gbps) },
	{ "topo.uplinks_per_spine", K_INT, F(uplinks_per_spine) },
	{ "topo.hop_delay_us", K_US, F(hop_delay) },
	{ "topo.port1_delay_us", K_US, F(port1_delay) },
	{ "topo.hash_mode", K_HASH, F(hash_mode) },
	{ "topo.seed_tor", K_U32, F(seed_tor) },
	{ "topo.seed_spine", K_U32, F(seed_spine) },
	{ "topo.rx_skew", K_DBL, F(rx_skew) },
	{ "switch.ecn_mode", K_ECN, F(ecn_mode) },
	{ "switch.ecn_min_bdp", K_DBL, F(ecn_min_bdp) },
	{ "switch.ecn_max_bdp", K_DBL, F(ecn_max_bdp) },
	{ "switch.ecn_step_bdp", K_DBL, F(ecn_step_bdp) },
	{ "switch.trim", K_BOOL, F(trim) },
	{ "switch.trim_bdp", K_DBL, F(trim_bdp) },
	{ "switch.buffer_bdp", K_DBL, F(buffer_bdp) },
	{ "transport.mtu_payload", K_INT, F(mtu_payload) },
	{ "transport.hdr_bytes", K_INT, F(hdr_bytes) },
	{ "transport.ack_every", K_INT, F(ack_every) },
	{ "transport.ev_space", K_INT, F(ev_space) },
	{ "transport.rto_factor", K_DBL, F(rto_factor) },
	{ "transport.reorder_rtts", K_DBL, F(reorder_rtts) },
	{ "transport.rto_min_us", K_US, F(rto_min) },
	{ "transport.base_rtt_us", K_US, F(base_rtt) },
	{ "pa.port_mark_frac", K_DBL, F(port_mark_frac) },
	{ "pa.other_port_max", K_DBL, F(other_port_max) },
	{ "pa.drift_frac", K_DBL, F(drift_frac) },
	{ "pa.probe_interval_rtts", K_DBL, F(probe_interval_rtts) },
	{ "pa.port_dead_rtts", K_INT, F(port_dead_rtts) },
	{ "pa.coupling", K_COUPLE, F(coupling) },
	{ "pa.quarantine_rtts", K_DBL, F(quarantine_rtts) },
	{ "pa.quarantine_max_frac", K_DBL, F(quarantine_max_frac) },
	{ "pa.map_ttl_us", K_US, F(map_ttl) },
	{ "pa.ar_every", K_INT, F(ar_every) },
	{ "pa.unk_every", K_INT, F(unk_every) },
	{ "pa.block", K_INT, F(block) },
	{ "transport.ack_delay_us", K_US, F(ack_delay) },
	{ "pa.sub_maxwnd_ports", K_DBL, F(sub_maxwnd_ports) },
	{ "lb.sat_frac", K_DBL, F(sat_frac) },
	{ "lb.to_retire_us", K_US, F(to_retire) },
	{ "workload.mix_scheme", K_SCHEME, F(mix_scheme) },
	{ "scheme", K_SCHEME, F(scheme) },
	{ "seed", K_U64, F(seed) },
	{ "duration_us", K_US, F(duration) },
	{ "sample_interval_us", K_US, F(sample_interval) },
	{ "out_dir", K_STR, F(out_dir) },
	{ "workload.kind", K_WL, F(wl_kind) },
	{ "workload.flow_bytes", K_U64, F(flow_bytes) },
	{ "workload.burst_bytes", K_U64, F(burst_bytes) },
	{ "workload.incast_senders", K_INT, F(incast_senders) },
	{ "workload.incast_dst", K_INT, F(incast_dst) },
	{ "workload.pair_src", K_INT, F(pair_src) },
	{ "workload.pair_dst", K_INT, F(pair_dst) },
	{ "workload.flows_per_pair", K_INT, F(flows_per_pair) },
	{ "workload.bg_flow", K_BOOL, F(bg_flow) },
	{ "workload.start_jitter_us", K_US, F(start_jitter) },
	{ "workload.burst_start_us", K_US, F(burst_start) },
};
#undef F

static const char *scheme_names[SCH_COUNT] = {
	"rocelag", "nscc-obl", "nscc-reps", "pa-map", "pa-nscc", "oracle", "nscc-reps-to"
};

const char *scheme_name(enum scheme s) { return s < SCH_COUNT ? scheme_names[s] : "?"; }

int cfg_defaults(struct sim_cfg *c)
{
	memset(c, 0, sizeof(*c));
	c->tor_pairs = 8;
	c->spines = 8;
	c->hosts_per_pair = 16;
	c->port_gbps = 200;
	c->uplink_gbps = 400;
	c->uplinks_per_spine = 1;
	c->hop_delay = 500 * PS_PER_NS;
	c->hash_mode = HASH_INDEPENDENT;
	c->seed_tor = 0x1234567u;
	c->seed_spine = 0x89abcdefu;
	c->rx_skew = 0.5;
	c->ecn_mode = ECN_RED;
	c->ecn_min_bdp = 0.2;
	c->ecn_max_bdp = 0.8;
	c->ecn_step_bdp = 0.5;
	c->trim = true;
	c->trim_bdp = 1.0;
	c->buffer_bdp = 5.0;
	c->mtu_payload = 4096;
	c->hdr_bytes = 104;	/* 64 B transport overhead + 40 B (UE 1.1 Table 3-97 MTU) */
	c->ack_every = 4;
	c->ev_space = 256;
	c->rto_factor = 4.0;
	c->reorder_rtts = 3.0;		/* trimming reports congestion loss; RACK only covers drops */
	c->rto_min = 20 * PS_PER_US;
	c->port_mark_frac = 0.5;
	c->other_port_max = 0.25;
	c->drift_frac = 0.25;
	c->probe_interval_rtts = 2.0;
	c->port_dead_rtts = 4;
	c->coupling = COUPLE_UNIFORM;	/* paper §6.6: recommended rule */
	c->quarantine_rtts = 64;
	c->quarantine_max_frac = 0.25;
	c->map_ttl = 1 * PS_PER_MS;
	c->ar_every = 4;
	c->unk_every = 8;
	c->block = 1;
	c->ack_delay = 1 * PS_PER_US;
	c->sub_maxwnd_ports = 1.0;
	c->sat_frac = 0.5;
	c->to_retire = 1000000 * PS_PER_US;	/* BGP-scale: ~1 s */
	c->mix_scheme = SCH_NSCC_REPS;
	c->scheme = SCH_NSCC_REPS;
	c->seed = 1;
	c->duration = 2 * PS_PER_MS;
	c->sample_interval = 1 * PS_PER_US;
	snprintf(c->out_dir, sizeof(c->out_dir), "results/run");
	c->wl_kind = WL_PERMUTATION;
	c->flow_bytes = 64ull << 20;
	c->burst_bytes = 1ull << 20;
	c->incast_senders = 8;
	c->flows_per_pair = 1;
	return 0;
}

static int parse_enum(const char *v, const char *const *names, int n)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(v, names[i]))
			return i;
	return -1;
}

static int set_typed(struct sim_cfg *c, const struct key *k, const char *sval,
		     double dval, bool isnum, char *err, size_t errlen)
{
	static const char *hashn[] = { "independent", "polarized" };
	static const char *ecnn[] = { "red", "step" };
	static const char *wln[] = { "permutation", "alltoall", "incast", "pair", "mix" };
	static const char *coupn[] = { "lia", "uniform", "none" };
	char *p = (char *)c + k->off;
	int e;

	if (!isnum && sval && k->t != K_STR && k->t != K_SCHEME && k->t != K_HASH &&
	    k->t != K_ECN && k->t != K_WL && k->t != K_COUPLE && k->t != K_BOOL) {
		char *end;
		dval = strtod(sval, &end);
		if (*end) {
			snprintf(err, errlen, "%s: bad number '%s'", k->name, sval);
			return -1;
		}
	}
	switch (k->t) {
	case K_INT: *(int *)p = (int)dval; return 0;
	case K_DBL: *(double *)p = dval; return 0;
	case K_U64: *(uint64_t *)p = (uint64_t)dval; return 0;
	case K_U32: *(uint32_t *)p = (uint32_t)dval; return 0;
	case K_US: *(simtime_t *)p = dval < 0 ? SIMTIME_NEVER : S_TO_PS(dval * 1e-6); return 0;
	case K_BOOL:
		if (sval)
			*(bool *)p = !strcmp(sval, "true") || !strcmp(sval, "1");
		else
			*(bool *)p = dval != 0;
		return 0;
	case K_STR:
		snprintf(p, sizeof(c->out_dir), "%s", sval ? sval : "");
		return 0;
	case K_SCHEME: e = parse_enum(sval, scheme_names, SCH_COUNT); if (e < 0) break; *(enum scheme *)p = e; return 0;
	case K_HASH: e = parse_enum(sval, hashn, 2); if (e < 0) break; *(enum hash_mode *)p = e; return 0;
	case K_ECN: e = parse_enum(sval, ecnn, 2); if (e < 0) break; *(enum ecn_mode *)p = e; return 0;
	case K_WL: e = parse_enum(sval, wln, 5); if (e < 0) break; *(enum wl_kind *)p = e; return 0;
	case K_COUPLE: e = parse_enum(sval, coupn, 3); if (e < 0) break; *(enum coupling *)p = e; return 0;
	}
	snprintf(err, errlen, "%s: bad value '%s'", k->name, sval ? sval : "?");
	return -1;
}

static const struct key *find_key(const char *name)
{
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (!strcmp(keys[i].name, name))
			return &keys[i];
	return NULL;
}

/* "failure.<field>" applies to every configured failure. */
static int set_failure(struct sim_cfg *c, const char *f, const char *val, char *err, size_t errlen)
{
	double v = strtod(val, NULL);
	simtime_t t = v < 0 ? SIMTIME_NEVER : S_TO_PS(v * 1e-6);

	for (int i = 0; i < c->n_fail; i++) {
		struct fail_ev *e = &c->fails[i];

		if (!strcmp(f, "t_us")) e->t = t;
		else if (!strcmp(f, "detect_host_us")) e->detect_host = t;
		else if (!strcmp(f, "detect_tor_us")) e->detect_tor = t;
		else if (!strcmp(f, "withdraw_us")) e->withdraw = t;
		else if (!strcmp(f, "bgp_us")) e->bgp = t;
		else if (!strcmp(f, "mode")) e->mode = strcmp(val, "detour") ? FAILMODE_DROP : FAILMODE_DETOUR;
		else if (!strcmp(f, "drop_frac")) e->drop_frac = v;
		else {
			snprintf(err, errlen, "unknown key failure.%s", f);
			return -1;
		}
	}
	return 0;
}

int cfg_set(struct sim_cfg *c, const char *key, const char *val, char *err, size_t errlen)
{
	const struct key *k;

	if (!strncmp(key, "failure.", 8))
		return set_failure(c, key + 8, val, err, errlen);
	k = find_key(key);

	if (!k) {
		snprintf(err, errlen, "unknown key %s", key);
		return -1;
	}
	return set_typed(c, k, val, 0, false, err, errlen);
}

static int apply_datum(struct sim_cfg *c, const char *name, toml_datum_t d, char *err, size_t errlen)
{
	const struct key *k = find_key(name);

	if (!k) {
		snprintf(err, errlen, "unknown key %s", name);
		return -1;
	}
	switch (d.type) {
	case TOML_STRING: return set_typed(c, k, d.u.s, 0, false, err, errlen);
	case TOML_INT64: return set_typed(c, k, NULL, (double)d.u.int64, true, err, errlen);
	case TOML_FP64: return set_typed(c, k, NULL, d.u.fp64, true, err, errlen);
	case TOML_BOOLEAN: return set_typed(c, k, NULL, d.u.boolean, true, err, errlen);
	default:
		snprintf(err, errlen, "%s: unsupported type", name);
		return -1;
	}
}

static double num(toml_datum_t d, double dflt)
{
	if (d.type == TOML_INT64) return (double)d.u.int64;
	if (d.type == TOML_FP64) return d.u.fp64;
	return dflt;
}

static simtime_t us_or_never(toml_datum_t d, double dflt_us)
{
	double v = num(d, dflt_us);

	return v < 0 ? SIMTIME_NEVER : S_TO_PS(v * 1e-6);
}

static int load_failures(struct sim_cfg *c, toml_datum_t arr, char *err, size_t errlen)
{
	static const char *allowed[] = { "t_us", "restore_us", "kind", "host", "port", "tor", "spine", "drop_frac",
		"detect_host_us", "detect_tor_us", "withdraw_us", "bgp_us", "mode" };

	if (arr.type != TOML_ARRAY) {
		snprintf(err, errlen, "failure must be an array of tables");
		return -1;
	}
	for (int i = 0; i < arr.u.arr.size; i++) {
		toml_datum_t t = arr.u.arr.elem[i];
		struct fail_ev *f;
		toml_datum_t v;

		if (c->n_fail >= MAX_FAIL || t.type != TOML_TABLE) {
			snprintf(err, errlen, "failure[%d]: too many or not a table", i);
			return -1;
		}
		for (int j = 0; j < t.u.tab.size; j++) {
			bool ok = false;
			for (size_t a = 0; a < sizeof(allowed) / sizeof(allowed[0]); a++)
				ok |= !strcmp(t.u.tab.key[j], allowed[a]);
			if (!ok) {
				snprintf(err, errlen, "unknown key failure.%s", t.u.tab.key[j]);
				return -1;
			}
		}
		f = &c->fails[c->n_fail++];
		f->t = us_or_never(toml_get(t, "t_us"), 0);
		f->restore = us_or_never(toml_get(t, "restore_us"), -1);
		v = toml_get(t, "kind");
		f->kind = FAIL_HOST_LINK;
		if (v.type == TOML_STRING && !strcmp(v.u.s, "tor"))
			f->kind = FAIL_TOR;
		else if (v.type == TOML_STRING && !strcmp(v.u.s, "host_tx"))
			f->kind = FAIL_HOST_TX;
		else if (v.type == TOML_STRING && !strcmp(v.u.s, "spine_gray"))
			f->kind = FAIL_SPINE_GRAY;
		f->spine = (int)num(toml_get(t, "spine"), 0);
		f->drop_frac = num(toml_get(t, "drop_frac"), 0);
		f->host = (int)num(toml_get(t, "host"), 0);
		f->port = (int)num(toml_get(t, "port"), 0);
		f->tor = (int)num(toml_get(t, "tor"), 0);
		f->detect_host = us_or_never(toml_get(t, "detect_host_us"), 1);
		f->detect_tor = us_or_never(toml_get(t, "detect_tor_us"), 1);
		f->withdraw = us_or_never(toml_get(t, "withdraw_us"), 0);
		f->bgp = us_or_never(toml_get(t, "bgp_us"), 50);
		v = toml_get(t, "mode");
		f->mode = (v.type == TOML_STRING && !strcmp(v.u.s, "detour")) ? FAILMODE_DETOUR : FAILMODE_DROP;
	}
	return 0;
}

static int walk(struct sim_cfg *c, toml_datum_t tab, const char *prefix, char *err, size_t errlen)
{
	for (int i = 0; i < tab.u.tab.size; i++) {
		const char *k = tab.u.tab.key[i];
		toml_datum_t v = tab.u.tab.value[i];
		char name[128];

		if (!*prefix && !strcmp(k, "failure")) {
			if (load_failures(c, v, err, errlen))
				return -1;
			continue;
		}
		snprintf(name, sizeof(name), "%s%s%s", prefix, *prefix ? "." : "", k);
		if (v.type == TOML_TABLE) {
			if (walk(c, v, name, err, errlen))
				return -1;
		} else if (apply_datum(c, name, v, err, errlen)) {
			return -1;
		}
	}
	return 0;
}

int cfg_load(struct sim_cfg *c, const char *path, char *err, size_t errlen)
{
	toml_result_t r;
	int rc;

	cfg_defaults(c);
	r = toml_parse_file_ex(path);
	if (!r.ok) {
		snprintf(err, errlen, "%s: %s", path, r.errmsg);
		toml_free(r);
		return -1;
	}
	rc = walk(c, r.toptab, "", err, errlen);
	toml_free(r);
	return rc;
}
