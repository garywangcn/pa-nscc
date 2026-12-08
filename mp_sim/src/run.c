/* Workloads, failure injection, sampling and CSV output. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include "run.h"
#include "pa.h"
#include "topo.h"
#include "transport.h"
#include "link.h"

enum { TAG_FLOW, TAG_BURST, TAG_BG };

struct run {
	struct sim_cfg c;
	struct sim *s;
	struct topo *t;
	struct transport *tr;
	struct rng rng;
	uint8_t *tag;
	int ntag;
	FILE *ports;
	uint64_t *last_rx, *last_tx;
};

static int mkdir_p(const char *path)
{
	char buf[512];

	snprintf(buf, sizeof(buf), "%s", path);
	for (char *p = buf + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			if (mkdir(buf, 0755) && errno != EEXIST)
				return -1;
			*p = '/';
		}
	return (mkdir(buf, 0755) && errno != EEXIST) ? -1 : 0;
}

static void tag_pdc(struct run *R, struct pdc *p, uint8_t tag)
{
	uint32_t id = pdc_id(p);

	if ((int)id >= R->ntag) {
		int n = R->ntag ? R->ntag : 64;
		while (n <= (int)id)
			n *= 2;
		R->tag = realloc(R->tag, (size_t)n);
		memset(R->tag + R->ntag, 0, (size_t)(n - R->ntag));
		R->ntag = n;
	}
	R->tag[id] = tag;
}

static simtime_t jitter(struct run *R)
{
	return R->c.start_jitter ? (simtime_t)(rng_unif(&R->rng) * (double)R->c.start_jitter) : 0;
}

/* ---------- workloads ---------- */

static void wl_permutation(struct run *R)
{
	int H = topo_hosts(R->t), *perm = malloc((size_t)H * sizeof(int));

	for (int i = 0; i < H; i++)
		perm[i] = i;
	/* random derangement that also avoids the source's own ToR pair */
	for (int tries = 0; tries < 1000; tries++) {
		bool ok = true;
		for (int i = H - 1; i > 0; i--) {
			int j = (int)rng_below(&R->rng, (uint32_t)i + 1), t = perm[i];
			perm[i] = perm[j];
			perm[j] = t;
		}
		for (int i = 0; i < H && ok; i++)
			ok = topo_pair_of(R->t, perm[i]) != topo_pair_of(R->t, i);
		if (ok)
			break;
	}
	for (int i = 0; i < H; i++)
		for (int f = 0; f < R->c.flows_per_pair; f++)
			tag_pdc(R, pdc_open(R->tr, i, perm[i], R->c.flow_bytes, jitter(R), NULL, NULL), TAG_FLOW);
	free(perm);
}

static void wl_alltoall(struct run *R)
{
	int H = topo_hosts(R->t);

	for (int i = 0; i < H; i++)
		for (int j = 0; j < H; j++)
			if (i != j)
				tag_pdc(R, pdc_open(R->tr, i, j, R->c.flow_bytes, jitter(R), NULL, NULL), TAG_FLOW);
}

/* Hosts of ToR pair 0 send to the same-index host of pair 1; every other
 * PDC uses mix_scheme, so both schemes share the senders' ToR uplinks. */
static void wl_mix(struct run *R)
{
	int hpp = R->c.hosts_per_pair;

	for (int i = 0; i < hpp; i++)
		for (int f = 0; f < R->c.flows_per_pair; f++) {
			enum scheme s = ((i * R->c.flows_per_pair + f) % 2) ? R->c.mix_scheme : R->c.scheme;
			tag_pdc(R, pdc_open_ex(R->tr, i, hpp + i, R->c.flow_bytes, jitter(R), s, -1, NULL, NULL),
				TAG_FLOW);
		}
}

static void wl_incast(struct run *R)
{
	int H = topo_hosts(R->t), dst = R->c.incast_dst, n = 0;

	if (R->c.bg_flow) {
		/* background flow pinned to the receiver's port 1 from a host under
		 * the same ToR pair (forwarded locally by ToR-B) */
		int bg = (dst % R->c.hosts_per_pair) ? dst - 1 : dst + 1;
		tag_pdc(R, pdc_open_ex(R->tr, bg, dst, R->c.flow_bytes, 0, SCH_ROCELAG, 1, NULL, NULL), TAG_BG);
	}
	for (int h = 0; h < H && n < R->c.incast_senders; h++) {
		if (topo_pair_of(R->t, h) == topo_pair_of(R->t, dst))
			continue;
		tag_pdc(R, pdc_open(R->tr, h, dst, R->c.burst_bytes, R->c.burst_start + jitter(R), NULL, NULL),
			TAG_BURST);
		n++;
	}
}

/* ---------- failures ---------- */

struct fev { struct run *R; const struct fail_ev *f; int what; bool up; };
enum { F_PHYS, F_HOSTDET, F_TORDET, F_SPINE };

static void ev_fail(void *ctx, void *arg, simtime_t now)
{
	struct fev *e = arg;
	struct run *R = ctx;
	const struct fail_ev *f = e->f;

	(void)now;
	if (f->kind == FAIL_HOST_TX) {
		topo_host_tx_gray(R->t, f->host, f->port, e->up ? 0.0 : 1.0);
	} else if (f->kind == FAIL_SPINE_GRAY) {
		topo_link_gray(R->t, f->spine, f->tor, e->up ? 0.0 : f->drop_frac);
	} else if (f->kind == FAIL_HOST_LINK) {
		switch (e->what) {
		case F_PHYS: topo_link_phys(R->t, f->host, f->port, e->up); break;
		case F_HOSTDET: transport_host_port_state(R->tr, f->host, f->port, e->up); break;
		case F_TORDET: topo_tor_local_route(R->t, f->host, f->port, e->up, f->mode); break;
		case F_SPINE: topo_spine_route(R->t, f->host, f->port, e->up); break;
		}
	} else {
		int hpp = R->c.hosts_per_pair, base = (f->tor / 2) * hpp, port = f->tor % 2;
		switch (e->what) {
		case F_PHYS: topo_tor_phys(R->t, f->tor, e->up); break;
		case F_HOSTDET:
			for (int i = 0; i < hpp; i++)
				transport_host_port_state(R->tr, base + i, port, e->up);
			break;
		case F_TORDET: break;
		case F_SPINE:
			for (int i = 0; i < hpp; i++)
				topo_spine_route(R->t, base + i, port, e->up);
			break;
		}
	}
	free(e);
}

static void sched(struct run *R, const struct fail_ev *f, simtime_t at, int what, bool up)
{
	struct fev *e;

	if (at == SIMTIME_NEVER)
		return;
	e = malloc(sizeof(*e));
	*e = (struct fev){ R, f, what, up };
	sim_at(R->s, at, ev_fail, R, e);
}

static simtime_t add(simtime_t a, simtime_t b)
{
	return (a == SIMTIME_NEVER || b == SIMTIME_NEVER) ? SIMTIME_NEVER : a + b;
}

static void failures(struct run *R)
{
	for (int i = 0; i < R->c.n_fail; i++) {
		const struct fail_ev *f = &R->c.fails[i];
		simtime_t tor_det = add(f->t, f->detect_tor);

		if (f->kind == FAIL_HOST_TX || f->kind == FAIL_SPINE_GRAY) {
			/* gray: nothing detects it, routing never changes */
			sched(R, f, f->t, F_PHYS, false);
			if (f->restore != SIMTIME_NEVER)
				sched(R, f, f->restore, F_PHYS, true);
			continue;
		}

		sched(R, f, f->t, F_PHYS, false);
		sched(R, f, add(f->t, f->detect_host), F_HOSTDET, false);
		sched(R, f, tor_det, F_TORDET, false);
		sched(R, f, add(add(tor_det, f->withdraw), f->bgp), F_SPINE, false);
		if (f->restore != SIMTIME_NEVER) {
			simtime_t up_det = add(f->restore, f->detect_tor);
			sched(R, f, f->restore, F_PHYS, true);
			sched(R, f, add(f->restore, f->detect_host), F_HOSTDET, true);
			sched(R, f, up_det, F_TORDET, true);
			sched(R, f, add(add(up_det, f->withdraw), f->bgp), F_SPINE, true);
		}
	}
}

/* ---------- sampling ---------- */

static void ev_sample(void *ctx, void *arg, simtime_t now)
{
	struct run *R = ctx;
	int H = topo_hosts(R->t);

	(void)arg;
	for (int h = 0; h < H; h++)
		for (int k = 0; k < 2; k++) {
			uint64_t rx = transport_rx_bytes(R->tr, h, k), tx = transport_tx_bytes(R->tr, h, k);
			fprintf(R->ports, "%llu,%d,%d,%llu,%llu,%llu\n", (unsigned long long)now, h, k,
				(unsigned long long)(rx - R->last_rx[h * 2 + k]),
				(unsigned long long)(tx - R->last_tx[h * 2 + k]),
				(unsigned long long)topo_rxq_bytes(R->t, h, k));
			R->last_rx[h * 2 + k] = rx;
			R->last_tx[h * 2 + k] = tx;
		}
	if (now + R->c.sample_interval <= R->c.duration)
		sim_at(R->s, now + R->c.sample_interval, ev_sample, R, NULL);
}

/* ---------- output ---------- */

static void write_summary(struct run *R, struct run_result *res)
{
	char path[600];
	FILE *f;
	int n = transport_npdcs(R->tr);

	snprintf(path, sizeof(path), "%s/summary.csv", R->c.out_dir);
	f = fopen(path, "w");
	fprintf(f, "pdc,tag,src,dst,bytes,start_ps,end_ps,fct_ps,goodput_gbps,rcvd_bytes,retx,done,scheme,acks\n");
	for (int i = 0; i < n; i++) {
		struct pdc *p = transport_pdc(R->tr, i);
		bool d = pdc_done(p);
		simtime_t end = d ? pdc_end(p) : R->c.duration;
		simtime_t dur = end > pdc_start(p) ? end - pdc_start(p) : 1;
		uint8_t tag = i < R->ntag ? R->tag[i] : TAG_FLOW;

		fprintf(f, "%d,%s,%d,%d,%llu,%llu,%llu,%llu,%.3f,%llu,%llu,%d,%s,%llu\n", i,
			tag == TAG_BURST ? "burst" : tag == TAG_BG ? "bg" : "flow", pdc_src(p), pdc_dst(p),
			(unsigned long long)pdc_bytes(p), (unsigned long long)pdc_start(p),
			(unsigned long long)(d ? pdc_end(p) : 0), (unsigned long long)(d ? dur : 0),
			(double)pdc_rcvd_bytes(p) * 8 / PS_TO_S(dur) / 1e9,
			(unsigned long long)pdc_rcvd_bytes(p), (unsigned long long)pdc_retx(p), d,
			scheme_name(pdc_scheme(p)),
			(unsigned long long)(pdc_acks_rx_port(p, 0) + pdc_acks_rx_port(p, 1)));
		res->pdcs++;
		res->pdcs_done += d;
		if (tag == TAG_BURST) {
			res->bursts++;
			res->bursts_done += d;
		}
	}
	fclose(f);
}

static void write_meta(struct run *R, const struct run_result *res)
{
	char path[600];
	FILE *f;

	snprintf(path, sizeof(path), "%s/meta.csv", R->c.out_dir);
	f = fopen(path, "w");
	fprintf(f, "key,value\n");
	fprintf(f, "scheme,%s\nseed,%llu\nhosts,%d\nport_gbps,%.1f\nbase_rtt_ps,%llu\nplane_bdp,%.0f\n",
		scheme_name(R->c.scheme), (unsigned long long)R->c.seed, topo_hosts(R->t), R->c.port_gbps,
		(unsigned long long)topo_base_rtt(R->t), topo_plane_bdp(R->t));
	{
		uint64_t trims = 0, marks = 0;
		for (int h = 0; h < topo_hosts(R->t); h++)
			for (int k = 0; k < 2; k++) {
				struct link *l = topo_tor_down_link(R->t, h, k);
				trims += l->trims;
				marks += l->marks;
			}
		fprintf(f, "rx_trims,%llu\nrx_marks,%llu\n", (unsigned long long)trims, (unsigned long long)marks);
	}
	if (ccc_port_aware(R->c.scheme)) {	/* PA inference counters, summed over PDCs */
		uint64_t rxd = 0, txd = 0, grd = 0, rtd = 0, prb = 0, unk = 0, qua = 0, dead_t = 0;
		for (int i = 0; i < transport_npdcs(R->tr); i++) {
			struct pdc *pd = transport_pdc(R->tr, i);
			struct pa_stats st;
			if (pdc_scheme(pd) != R->c.scheme || !pdc_ccc(pd))
				continue;
			pa_get_stats(pdc_ccc(pd), &st);
			rxd += st.rx_dead_events; txd += st.tx_dead_events; grd += st.grp_dead_events;
			rtd += st.routed_events; prb += st.probes; unk += st.unk_sends; qua += st.quarantined;
			if (st.rx_dead_events && (!dead_t || st.rx_dead_t < dead_t))
				dead_t = st.rx_dead_t;
		}
		fprintf(f, "pa_rx_dead,%llu\npa_tx_dead,%llu\npa_grp_dead,%llu\npa_routed,%llu\n"
			"pa_probes,%llu\npa_unk_sends,%llu\npa_quarantined,%llu\npa_first_rx_dead_ps,%llu\n",
			(unsigned long long)rxd, (unsigned long long)txd, (unsigned long long)grd,
			(unsigned long long)rtd, (unsigned long long)prb, (unsigned long long)unk,
			(unsigned long long)qua, (unsigned long long)dead_t);
	}
	fprintf(f, "duration_ps,%llu\nevents,%llu\ndrops,%llu\npdcs,%d\npdcs_done,%d\n",
		(unsigned long long)R->c.duration, (unsigned long long)res->events,
		(unsigned long long)res->drops, res->pdcs, res->pdcs_done);
	fclose(f);
}

int mp_run(const struct sim_cfg *c, struct run_result *res)
{
	struct run R;
	char path[600];

	memset(res, 0, sizeof(*res));
	memset(&R, 0, sizeof(R));
	R.c = *c;
	if (mkdir_p(c->out_dir)) {
		fprintf(stderr, "cannot create %s\n", c->out_dir);
		return -1;
	}
	rng_seed(&R.rng, c->seed ^ 0x3017);
	R.s = sim_new();
	R.t = topo_build(c, R.s);
	R.tr = transport_new(c, R.s, R.t);
	res->base_rtt = topo_base_rtt(R.t);
	switch (c->wl_kind) {
	case WL_PERMUTATION: wl_permutation(&R); break;
	case WL_ALLTOALL: wl_alltoall(&R); break;
	case WL_INCAST: wl_incast(&R); break;
	case WL_MIX: wl_mix(&R); break;
	case WL_PAIR:
		tag_pdc(&R, pdc_open(R.tr, c->pair_src, c->pair_dst, c->flow_bytes, 0, NULL, NULL), TAG_FLOW);
		break;
	}
	failures(&R);
	if (c->sample_interval) {
		int H = topo_hosts(R.t);
		snprintf(path, sizeof(path), "%s/ports.csv", c->out_dir);
		R.ports = fopen(path, "w");
		fprintf(R.ports, "t_ps,host,port,rx_bytes,tx_bytes,torq_bytes\n");
		R.last_rx = calloc((size_t)H * 2, sizeof(uint64_t));
		R.last_tx = calloc((size_t)H * 2, sizeof(uint64_t));
		sim_at(R.s, c->sample_interval, ev_sample, &R, NULL);
	}
	sim_run(R.s, c->duration);
	res->events = sim_events(R.s);
	res->drops = topo_drops(R.t);
	write_summary(&R, res);
	write_meta(&R, res);
	if (R.ports)
		fclose(R.ports);
	free(R.last_rx);
	free(R.last_tx);
	free(R.tag);
	transport_free(R.tr);
	topo_free(R.t);
	sim_free(R.s);
	return 0;
}
