/* Port-aware CCCs (paper §4):
 *  PA-NSCC: EV->rx-port map learned from ACKs (shared per destination),
 *           one NSCC sub-window per receive port with LIA-coupled increase,
 *           port-level congestion classification, dead-port detection with
 *           probing, drift reset.
 *  PA-MAP:  map + alternating scheduling + REPS per port pool, one NSCC.
 *  ORACLE:  like PA-NSCC, but the map comes from the topology and the
 *           receive port with the shorter queue is chosen. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "pa.h"
#include "nscc.h"
#include "lb.h"
#include "topo.h"

#define MIN_MAPPED 8			/* per port, before leaving learning mode */
#define WIN_MIN 8			/* ACKs needed to trust a mark fraction */

struct pa_map { int n; int8_t rho[EV_MAX]; };

void *pa_dst_state_new(int ev_space)
{
	struct pa_map *m = calloc(1, sizeof(*m));

	m->n = ev_space;
	memset(m->rho, -1, sizeof(m->rho));
	return m;
}
void pa_dst_state_free(void *st) { free(st); }
int pa_map_get(void *st, uint16_t ev) { return ((struct pa_map *)st)->rho[ev]; }
void pa_map_set(void *st, uint16_t ev, int rx) { ((struct pa_map *)st)->rho[ev] = (int8_t)rx; }

struct markwin { simtime_t start; uint32_t marked, total; double prev; };

struct pa {
	struct ccc c;
	enum scheme s;
	const struct sim_cfg *cfg;
	struct topo *topo;
	int src, dst;
	struct pa_map *map;
	struct nscc sub[2];		/* PA-NSCC / ORACLE */
	struct nscc agg;		/* PA-MAP */
	struct evpool pool[2], unk;
	uint8_t tau[EV_MAX];
	bool tx_up[2];
	simtime_t rtt;
	double mtu, unk_inflight;
	uint8_t rr;
	int8_t pending;			/* sub chosen by the last get_send_params */
	bool pending_probe;
	int8_t *psn_sub;
	uint32_t psn_cap;
	struct markwin mw[2];
	simtime_t avoid[2], last_ack[2], next_probe[2];
	bool dead[2], sent_any[2];
	int since_ar[2];			/* packets to rx port r since last AR */
	double credit[2];		/* acked bytes awaiting a signal from their own port */
	simtime_t drift_start;
	int drift_cnt;
	struct pa_stats st;
};

static bool subwin(const struct pa *p) { return p->s != SCH_PA_MAP; }

/* ---------- map ---------- */

static int oracle_rx(const struct pa *p, uint16_t ev)
{
	struct pkt k = { 0 };
	int tor;

	k.src = (uint16_t)p->src; k.dst = (uint16_t)p->dst; k.ev = ev;
	tor = 2 * topo_pair_of(p->topo, p->src) + p->tau[ev];
	if (topo_tor_local(p->topo, tor, &k))
		return p->tau[ev];
	tor = topo_spine_down(p->topo, topo_tor_uplink(p->topo, tor, &k), &k);
	return tor < 0 ? -1 : tor % 2;
}

static int rho(const struct pa *p, uint16_t ev)
{
	return p->s == SCH_ORACLE ? oracle_rx(p, ev) : p->map->rho[ev];
}

static int mapped(const struct pa *p, int r)
{
	int n = 0;

	for (int e = 0; e < p->map->n; e++)
		n += rho(p, (uint16_t)e) == r;
	return n;
}

static void reset_map(struct pa *p)
{
	memset(p->map->rho, -1, sizeof(p->map->rho));
	for (int r = 0; r < 2; r++) {
		p->sub[r].have_delay = false;
		p->sub[r].avg_delay = 0;
	}
	p->st.resets++;
	p->drift_cnt = 0;
}

static void learn(struct pa *p, uint16_t ev, int rx, simtime_t now)
{
	int old;

	if (p->s == SCH_ORACLE || rx < 0 || rx > 1)
		return;
	old = p->map->rho[ev];
	if (old == rx)
		return;
	p->map->rho[ev] = (int8_t)rx;
	if (old < 0 || p->s == SCH_PA_MAP)
		return;
	/* drift: routing changed for this EV */
	p->st.drifts++;
	if (now > p->drift_start + p->rtt) {
		p->drift_start = now;
		p->drift_cnt = 0;
	}
	if (++p->drift_cnt > p->cfg->drift_frac * p->map->n)
		reset_map(p);
}

/* ---------- coupling ---------- */

double pa_lia_k(const double *w, const double *rtt, int n, int i)
{
	double W = 0, mx = 0, den = 0, alpha;

	for (int j = 0; j < n; j++) {
		W += w[j];
		if (w[j] / (rtt[j] * rtt[j]) > mx)
			mx = w[j] / (rtt[j] * rtt[j]);
		den += w[j] / rtt[j];
	}
	if (W <= 0 || den <= 0)
		return 1;
	alpha = W * mx / (den * den);
	return fmin(1.0, alpha * w[i] / W);
}

static void update_coupling(struct pa *p)
{
	double w[2], r[2];
	int n = 0, idx[2];

	for (int i = 0; i < 2; i++)
		if (!p->dead[i]) {
			w[n] = p->sub[i].cwnd;
			r[n] = p->sub[i].base_rtt + p->sub[i].avg_delay;
			idx[n++] = i;
		}
	for (int j = 0; j < n; j++) {
		double k = 1;

		if (p->cfg->coupling == COUPLE_LIA && n > 1)
			k = pa_lia_k(w, r, n, j);
		else if (p->cfg->coupling == COUPLE_UNIFORM)
			k = 1.0 / n;
		p->sub[idx[j]].inc_scale = k;
	}
}

/* ---------- port health ---------- */

static void markwin_add(struct markwin *m, bool marked, simtime_t now, simtime_t rtt)
{
	if (now >= m->start + rtt) {
		if (m->total)
			m->prev = (double)m->marked / m->total;
		m->start = now;
		m->marked = m->total = 0;
	}
	m->total++;
	m->marked += marked;
}

static double markfrac(const struct markwin *m)
{
	return m->total >= WIN_MIN ? (double)m->marked / m->total : m->prev;
}

static void check_dead(struct pa *p, simtime_t now)
{
	simtime_t lim = (simtime_t)p->cfg->port_dead_rtts * p->rtt;

	if (!subwin(p))
		return;
	for (int r = 0; r < 2; r++) {
		int o = 1 - r;

		if (p->dead[r] || !p->sent_any[r] || p->sub[r].inflight <= 0)
			continue;
		if (now > p->last_ack[r] + lim && now <= p->last_ack[o] + 2 * p->rtt) {
			p->dead[r] = true;
			p->st.dead[r] = true;
			p->next_probe[r] = now + (simtime_t)(p->cfg->probe_interval_rtts * (double)p->rtt);
		}
	}
}

static void port_alive(struct pa *p, int r, simtime_t now)
{
	p->last_ack[r] = now;
	if (p->dead[r]) {
		p->dead[r] = false;
		p->st.dead[r] = false;
	}
}

/* ---------- scheduling ---------- */

struct okarg { struct pa *p; int r; uint8_t mask; };

static bool ok_port(void *a, uint16_t ev)
{
	struct okarg *o = a;

	return ((o->mask >> o->p->tau[ev]) & 1) && rho(o->p, ev) == o->r;
}

static bool can_sub(const struct pa *p, int r)
{
	return subwin(p) ? nscc_can_send(&p->sub[r]) : true;
}

static bool pa_gsp(struct ccc *c, uint8_t mask, simtime_t now, struct send_params *sp)
{
	struct pa *p = (struct pa *)c;
	bool learning;
	int order[2], cand[2], nc = 0, e = -1, r = -1;

	sp->ack_req = false;
	sp->probe = false;
	check_dead(p, now);
	p->pending_probe = false;
	/* probe a dead receive port */
	for (int i = 0; i < 2 && sp->new_data; i++)
		if (p->dead[i] && now >= p->next_probe[i]) {
			struct okarg oa = { p, i, mask };

			e = evpool_next_oblivious(&p->pool[i], ok_port, &oa);
			if (e >= 0) {
				p->next_probe[i] = now + (simtime_t)(p->cfg->probe_interval_rtts * (double)p->rtt);
				p->pending = (int8_t)i;
				p->pending_probe = true;
				p->st.probes++;
				sp->ack_req = true;
				sp->probe = true;
				sp->ev = (uint16_t)e;
				sp->port = p->tau[e];
				return true;
			}
		}
	if (!subwin(p) && !nscc_can_send(&p->agg))
		return false;
	learning = p->s != SCH_ORACLE && (mapped(p, 0) < MIN_MAPPED || mapped(p, 1) < MIN_MAPPED);
	if (learning) {
		struct okarg oa = { p, -1, mask };
		double room = 0;

		if (subwin(p))
			room = p->sub[0].cwnd + p->sub[1].cwnd - p->sub[0].inflight - p->sub[1].inflight -
			       p->unk_inflight;
		else
			room = p->mtu;
		if (room >= p->mtu) {
			e = evpool_next_oblivious(&p->unk, ok_port, &oa);
			if (e >= 0) {
				p->pending = -1;
				p->st.unk_sends++;
				sp->ack_req = true;	/* learn the map quickly */
				sp->ev = (uint16_t)e;
				sp->port = p->tau[e];
				return true;
			}
		}
	}
	order[0] = p->rr;
	order[1] = 1 - p->rr;
	for (int pass = 0; pass < 2 && nc == 0; pass++)
		for (int i = 0; i < 2; i++) {
			int q = order[i];

			if (p->dead[q] || !can_sub(p, q))
				continue;
			if (pass == 0 && now < p->avoid[q])
				continue;
			cand[nc++] = q;
		}
	if (!nc)
		return false;
	if (p->s == SCH_ORACLE && nc == 2) {
		uint64_t q0 = topo_rxq_bytes(p->topo, p->dst, cand[0]);
		uint64_t q1 = topo_rxq_bytes(p->topo, p->dst, cand[1]);
		if (q1 < q0) {
			int t = cand[0]; cand[0] = cand[1]; cand[1] = t;
		}
	}
	for (int i = 0; i < nc && e < 0; i++) {
		struct okarg oa = { p, cand[i], mask };

		e = evpool_next_reps(&p->pool[cand[i]], now, ok_port, &oa);
		r = cand[i];
	}
	if (e < 0)
		return false;
	p->rr = (uint8_t)(1 - r);
	p->pending = (int8_t)r;
	p->st.sends[r]++;
	/* Coalesced ACKs carry the EV, mark and RTT of one packet only; with
	 * alternating ports they could all come from one port. Request an ACK
	 * on every ack_every-th packet of each receive port. */
	if (++p->since_ar[r] >= p->cfg->ack_every) {
		p->since_ar[r] = 0;
		sp->ack_req = true;
	}
	{
		struct nscc *n = subwin(p) ? &p->sub[r] : &p->agg;

		n->inflight += p->mtu;
		if (nscc_ack_request(n, p->cfg->ack_every * p->mtu)) {
			sp->ack_req = true;
			p->since_ar[r] = 0;
		}
		n->inflight -= p->mtu;
	}
	sp->ev = (uint16_t)e;
	sp->port = p->tau[e];
	return true;
}

static void pa_send(struct ccc *c, uint32_t psn, uint16_t ev, uint8_t port, uint32_t bytes, simtime_t now)
{
	struct pa *p = (struct pa *)c;
	int r = p->pending;

	(void)ev; (void)port;
	if (psn >= p->psn_cap) {
		uint32_t ncap = p->psn_cap ? p->psn_cap * 2 : 4096;
		while (ncap <= psn)
			ncap *= 2;
		p->psn_sub = realloc(p->psn_sub, ncap);
		memset(p->psn_sub + p->psn_cap, -2, ncap - p->psn_cap);
		p->psn_cap = ncap;
	}
	p->psn_sub[psn] = (int8_t)r;
	if (!subwin(p)) {
		nscc_on_send(&p->agg, bytes);
	} else if (r < 0) {
		p->unk_inflight += bytes;
	} else {
		nscc_on_send(&p->sub[r], bytes);
		if (!p->sent_any[r]) {
			p->sent_any[r] = true;
			p->last_ack[r] = now;	/* baseline for dead detection */
		}
	}
}

static int8_t charged(const struct pa *p, uint32_t psn)
{
	return psn < p->psn_cap ? p->psn_sub[psn] : -2;
}

static void pa_ack(struct ccc *c, const struct ack_info *a, simtime_t now)
{
	struct pa *p = (struct pa *)c;
	double by[2] = { 0, 0 };
	int tr = a->rx_port, o;
	double s = PS_TO_S(now);

	learn(p, a->trig_ev, a->rx_port, now);
	if (!subwin(p)) {
		nscc_on_ack(&p->agg, a->newly_rcvd, a->m, a->rtt, s);
		if (tr >= 0)
			evpool_feedback(&p->pool[tr], a->trig_ev, a->m, now, p->rtt);
		return;
	}
	for (int i = 0; i < a->n_acked; i++) {
		int8_t r = charged(p, a->acked[i].psn);

		if (r >= 0)
			by[r] += a->acked[i].bytes;
		else if (r == -1)
			p->unk_inflight -= a->acked[i].bytes;
	}
	if (tr < 0 || tr > 1)
		tr = rho(p, a->trig_ev);
	for (int r = 0; r < 2; r++)
		if (by[r] > 0)
			port_alive(p, r, now);	/* this ACK covered data sent to r */
	/* An ACK carries the mark and RTT of its triggering packet only. Bytes
	 * it covers on the other port leave flight now, but their increase
	 * credit waits for the next signal from that port (NSCC ties every
	 * window change to a measured signal). */
	for (int r = 0; r < 2; r++) {
		if (r == tr) {
			p->sub[r].inflight += p->credit[r];	/* already removed */
			nscc_on_ack(&p->sub[r], by[r] + p->credit[r], a->m, a->rtt, s);
			p->credit[r] = 0;
		} else if (by[r] > 0) {
			p->sub[r].inflight -= by[r];
			p->credit[r] += by[r];
		}
	}
	if (tr < 0 || tr > 1)
		return;
	port_alive(p, tr, now);
	markwin_add(&p->mw[tr], a->m, now, p->rtt);
	o = 1 - tr;
	if (markfrac(&p->mw[tr]) > p->cfg->port_mark_frac && markfrac(&p->mw[o]) < p->cfg->other_port_max)
		p->avoid[tr] = now + p->rtt;
	evpool_feedback(&p->pool[tr], a->trig_ev, a->m, now, p->rtt);
	update_coupling(p);
	check_dead(p, now);
}

static void pa_loss(struct ccc *c, const struct loss_info *l, simtime_t now)
{
	struct pa *p = (struct pa *)c;
	int8_t r = charged(p, l->r->psn);
	int rx = l->rx_port >= 0 ? l->rx_port : rho(p, l->r->ev);
	double s = PS_TO_S(now);

	if (l->rx_port >= 0)
		learn(p, l->r->ev, l->rx_port, now);
	if (!subwin(p)) {
		if (l->trimmed)
			nscc_on_nack(&p->agg, l->r->bytes, true, -1, s);
		else
			nscc_on_inferred_loss(&p->agg, l->r->bytes);
	} else if (r >= 0) {
		if (l->trimmed)
			nscc_on_nack(&p->sub[r], l->r->bytes, true, -1, s);
		else
			nscc_on_inferred_loss(&p->sub[r], l->r->bytes);
	} else if (r == -1) {
		p->unk_inflight -= l->r->bytes;
	}
	if (rx < 0 || rx > 1)
		return;
	if (subwin(p))
		markwin_add(&p->mw[rx], true, now, p->rtt);
	evpool_feedback(&p->pool[rx], l->r->ev, true, now, p->rtt);
	check_dead(p, now);
}

static void pa_port(struct ccc *c, uint8_t port, bool up, simtime_t now)
{
	struct pa *p = (struct pa *)c;

	(void)now;
	p->tx_up[port] = up;
	for (int e = 0; e < p->map->n; e++) {
		uint8_t want = (uint8_t)(e % 2);
		uint8_t t = p->tx_up[want] ? want : (uint8_t)(1 - want);

		if (t != p->tau[e]) {
			p->tau[e] = t;
			if (p->s != SCH_ORACLE)
				p->map->rho[e] = -1;	/* rho is valid for (e, tau(e)) only */
		}
	}
}

static double pa_inflight(const struct ccc *c)
{
	const struct pa *p = (const struct pa *)c;

	return subwin(p) ? p->sub[0].inflight + p->sub[1].inflight + p->unk_inflight : p->agg.inflight;
}

static void pa_free(struct ccc *c)
{
	struct pa *p = (struct pa *)c;

	free(p->psn_sub);
	free(p);
}

static const struct ccc_ops pa_ops = { pa_gsp, pa_send, pa_ack, pa_loss, pa_port, pa_inflight, pa_free };

struct ccc *ccc_pa_new(enum scheme s, const struct ccc_env *env)
{
	struct pa *p = calloc(1, sizeof(*p));
	struct nscc_params np;
	struct rng rg;
	uint16_t evs[EV_MAX];
	int n = env->cfg->ev_space;

	p->c.ops = &pa_ops;
	p->s = s;
	p->cfg = env->cfg;
	p->topo = env->topo;
	p->src = env->src;
	p->dst = env->dst;
	p->map = env->dst_state;
	p->rtt = env->base_rtt;
	p->mtu = env->mtu;
	p->tx_up[0] = p->tx_up[1] = true;
	rng_seed(&rg, env->seed);
	for (int e = 0; e < n; e++) {
		evs[e] = (uint16_t)e;
		p->tau[e] = (uint8_t)(e % 2);
	}
	for (int r = 0; r < 2; r++) {
		evpool_init(&p->pool[r], evs, (uint16_t)n, &rg);
		p->pool[r].sat_frac = env->cfg->sat_frac;
	}
	evpool_init(&p->unk, evs, (uint16_t)n, &rg);
	/* Increase constants (fi, eta, alpha) come from the CCC's aggregate BDP,
	 * as for any NSCC CCC spraying over both ports; LIA's alpha assumes each
	 * sub-flow's uncoupled increase equals a single flow's. Only the window
	 * cap is one port's BDP (paper §4.4). */
	nscc_params_default(&np, env->port_Bps * 2, PS_TO_S(env->base_rtt), env->mtu, env->cfg->trim);
	nscc_init(&p->agg, &np, 0);
	np.linkspeed = env->port_Bps;
	np.bdp = env->port_Bps * PS_TO_S(env->base_rtt);
	np.max_wnd = 1.5 * np.bdp;
	for (int r = 0; r < 2; r++)
		nscc_init(&p->sub[r], &np, 0);
	return &p->c;
}

void pa_get_stats(struct ccc *c, struct pa_stats *st) { *st = ((struct pa *)c)->st; }
double pa_sub_cwnd(struct ccc *c, int r) { return ((struct pa *)c)->sub[r].cwnd; }
double pa_sub_inflight(struct ccc *c, int r) { return ((struct pa *)c)->sub[r].inflight; }
const struct nscc *pa_sub(struct ccc *c, int r) { return &((struct pa *)c)->sub[r]; }
