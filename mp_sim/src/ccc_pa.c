/* Port-aware CCCs (paper §4):
 *  PA-NSCC: the receiver coalesces ACKs per receive port and reports the
 *           port in every ACK and NACK, so the sender sets ev->rx port
 *           directly from each acknowledged packet (shared per destination);
 *           blocks of pa.block packets per receive port, one NSCC sub-window
 *           per receive port with coupled increase, port-level congestion
 *           classification, failure-domain inference from aggregated EV
 *           timeouts (rx port, tx port, (tx,rx) group, scattered EVs) with
 *           probing.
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

#define MIN_MAPPED 8			/* fresh EVs per port before leaving learning mode */
#define WIN_MIN 8			/* ACKs needed to trust a mark fraction */
#define F_TXPROBE 1			/* psn sent on a suspected-dead tx port */
#define TXP_EVS 4			/* reserved probe EVs per transmit port */

/* ---------- shared EV -> receive-port map ---------- */

/* Shared by all PDCs from one source to one destination: the learned map,
 * and the transmit binding tau with the inferred transmit-port state, so
 * that one PDC's inference holds for the others (tau and rho go together). */
struct pa_map {
	int n;
	int8_t rho[EV_MAX];
	simtime_t seen[EV_MAX];		/* last time an ACK/NACK confirmed rho */
	uint8_t tau[EV_MAX];
	bool tx_dead[2];		/* inferred from timeouts */
	simtime_t tx_next_probe[2];	/* one probe stream per destination */
	uint32_t tx_probes;		/* rotates the reserved probe EVs */
};

void *pa_dst_state_new(int ev_space)
{
	struct pa_map *m = calloc(1, sizeof(*m));

	m->n = ev_space;
	memset(m->rho, -1, sizeof(m->rho));
	for (int e = 0; e < EV_MAX; e++)
		m->tau[e] = (uint8_t)(e % 2);
	/* EVs n .. n+2*TXP_EVS-1: transmit-port probes only, never data; probe
	 * EVs of port k have tau = k (one port per EV) and rotate, so a probe
	 * does not depend on a single path. */
	if (ev_space + 2 * TXP_EVS > EV_MAX)
		abort();
	for (int i = 0; i < 2 * TXP_EVS; i++)
		m->tau[ev_space + i] = (uint8_t)(i % 2);
	return m;
}
void pa_dst_state_free(void *st) { free(st); }
int pa_map_get(void *st, uint16_t ev) { return ((struct pa_map *)st)->rho[ev]; }
void pa_map_set(void *st, uint16_t ev, int rx)
{
	((struct pa_map *)st)->rho[ev] = (int8_t)rx;
	((struct pa_map *)st)->seen[ev] = 0;
}

struct markwin { simtime_t start; uint32_t marked, total; double prev; };

/* Liveness of one (tau, rho) group: ACK times and the oldest packet sent
 * since the last ACK. Silent = packets outstanding for the whole window
 * with no ACK at all. */
struct grp {
	simtime_t last_ack;
	simtime_t first_unacked;	/* first send since the last ACK/NACK (valid if pending) */
	bool pending;			/* a packet was sent since the last ACK/NACK */
	simtime_t next_probe;
	bool dead;
};

struct psninfo { int8_t sub, grp; uint8_t flags; };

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
	bool tx_host_up[2];		/* host's own view of its ports */
	simtime_t q_until[EV_MAX];	/* scattered-timeout quarantine */
	simtime_t rtt;
	double mtu, unk_inflight;
	uint8_t rr;
	struct psninfo pending;
	struct psninfo *pi;
	uint32_t pi_cap;
	struct markwin mw[2];
	simtime_t avoid[2], next_probe[2];
	/* receive-port state (paper §4.6): ALIVE, DEAD (black hole: EVs frozen,
	 * probed) or ROUTED (routing converged away: no EVs, no probes) */
	bool dead[2], routed[2];
	struct grp g[4];
	int since_unk;
	int blk_port, blk_left;		/* current block: receive port, packets left */
	struct pa_stats st;
};

static bool subwin(const struct pa *p) { return p->s != SCH_PA_MAP; }
static simtime_t win(const struct pa *p) { return (simtime_t)p->cfg->port_dead_rtts * p->rtt; }
static simtime_t probe_iv(const struct pa *p)
{
	return (simtime_t)(p->cfg->probe_interval_rtts * (double)p->rtt);
}

static int oracle_rx(const struct pa *p, uint16_t ev)
{
	struct pkt k = { 0 };
	int tor;

	k.src = (uint16_t)p->src; k.dst = (uint16_t)p->dst; k.ev = ev;
	tor = 2 * topo_pair_of(p->topo, p->src) + p->map->tau[ev];
	if (topo_tor_local(p->topo, tor, &k))
		return p->map->tau[ev];
	tor = topo_spine_down(p->topo, topo_tor_uplink(p->topo, tor, &k), &k);
	return tor < 0 ? -1 : tor % 2;
}

static bool rx_usable(const struct pa *p, int r) { return !p->dead[r] && !p->routed[r]; }

/* Effective receive port of an EV: -1 if unknown or stale. */
static int rho_at(const struct pa *p, uint16_t ev, simtime_t now)
{
	if (p->s == SCH_ORACLE)
		return oracle_rx(p, ev);
	(void)now;
	return p->map->rho[ev];		/* refreshed by every acknowledgement */
}

static int mapped(const struct pa *p, int r, simtime_t now)
{
	int n = 0;

	for (int e = 0; e < p->map->n; e++)
		n += rho_at(p, (uint16_t)e, now) == r;
	return n;
}

/* Every acknowledged packet reports its receive port: set the entry. */
static void learn(struct pa *p, uint16_t ev, int rx, simtime_t now)
{
	if (p->s == SCH_ORACLE || rx < 0 || rx > 1 || ev >= p->map->n)
		return;
	p->map->seen[ev] = now;
	if (p->map->rho[ev] >= 0 && p->map->rho[ev] != rx)
		p->st.drifts++;			/* routing moved this EV */
	p->map->rho[ev] = (int8_t)rx;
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
		if (rx_usable(p, i)) {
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

/* ---------- congestion classification ---------- */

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

/* ---------- failure-domain inference ---------- */

static bool g_silent(const struct pa *p, int g, simtime_t now)
{
	const struct grp *x = &p->g[g];

	/* every ACK/NACK of the group clears pending, so no further check of
	 * last_ack is needed (an ACK and the send it clocks can share a time) */
	return x->pending && now > x->first_unacked + win(p);
}

static bool g_alive(const struct pa *p, int g, simtime_t now)
{
	return p->g[g].last_ack && now <= p->g[g].last_ack + 2 * p->rtt;
}

static void set_tau_from_state(struct pa *p)
{
	for (int e = 0; e < p->map->n; e++) {
		uint8_t want = (uint8_t)(e % 2);
		bool ok = p->tx_host_up[want] && !p->map->tx_dead[want];
		uint8_t t = ok ? want : (uint8_t)(1 - want);

		/* rho(e) is not reset: the next acknowledgement of e reports
		 * where the new transmit port leads */
		if (t != p->map->tau[e])
			p->map->tau[e] = t;
	}
}

/* Where do the silent groups cluster? Evaluated on every ACK, loss and send. */
static void infer(struct pa *p, simtime_t now)
{
	bool sil[4], alv[4];

	/* Without trimming, congestion also drops packets and timeouts stop
	 * meaning failure; the inference is defined only with trimming. */
	if (!subwin(p) || !p->cfg->trim)
		return;
	for (int g = 0; g < 4; g++) {
		sil[g] = g_silent(p, g, now);
		alv[g] = g_alive(p, g, now);
	}
	/* receive port r: every used group toward r silent, port 1-r alive */
	for (int r = 0; r < 2; r++) {
		int o = 1 - r;
		bool used = sil[r] || sil[2 + r];
		bool any_alive = alv[r] || alv[2 + r];

		if (rx_usable(p, r) && used && !any_alive && (alv[o] || alv[2 + o]) &&
		    p->sub[r].inflight > 0) {
			p->dead[r] = p->st.dead[r] = true;
			p->st.rx_dead_events++;
			p->st.rx_dead_t = now;
			p->next_probe[r] = now + probe_iv(p);
		}
	}
	/* local transmit port k: every used group from k silent, port 1-k alive */
	for (int k = 0; k < 2; k++) {
		int o = 1 - k;
		bool used = sil[2 * k] || sil[2 * k + 1];
		bool any_alive = alv[2 * k] || alv[2 * k + 1];

		if (!p->map->tx_dead[k] && used && !any_alive && (alv[2 * o] || alv[2 * o + 1]) &&
		    !(p->dead[0] || p->dead[1])) {
			p->map->tx_dead[k] = p->st.tx_dead[k] = true;
			p->st.tx_dead_events++;
			p->map->tx_next_probe[k] = now + probe_iv(p);
			set_tau_from_state(p);
		}
	}
	/* one (tau, rho) group silent while the other three are fine */
	for (int g = 0; g < 4; g++) {
		int others_alive = 0, others_silent = 0;

		for (int h = 0; h < 4; h++)
			if (h != g) {
				others_alive += alv[h];
				others_silent += sil[h];
			}
		if (!p->g[g].dead && sil[g] && !alv[g] && others_silent == 0 && others_alive >= 2 &&
		    !p->dead[g % 2] && !p->map->tx_dead[g / 2]) {
			p->g[g].dead = p->st.grp_dead[g] = true;
			p->st.grp_dead_events++;
			p->g[g].next_probe = now + probe_iv(p);
		}
	}
}

/* Liveness of a group. A dead group is revived only by an acknowledgement
 * that reports the group's own receive port for its triggering packet. */
static void grp_ack(struct pa *p, int g, bool revive, simtime_t now)
{
	if (g < 0)
		return;
	p->g[g].last_ack = now;
	p->g[g].pending = false;
	if (revive && p->g[g].dead)
		p->g[g].dead = p->st.grp_dead[g] = false;
}

/* DEAD(r) -> ROUTED: stop probing r, forget the silence of r's groups and
 * the (shared) entries mapped to r, which routing no longer delivers there. */
static void to_routed(struct pa *p, int r)
{
	p->dead[r] = p->st.dead[r] = false;
	p->routed[r] = p->st.routed[r] = true;
	p->st.routed_events++;
	for (int k = 0; k < 2; k++) {
		p->g[2 * k + r] = (struct grp){ 0 };
		p->st.grp_dead[2 * k + r] = false;
	}
	/* r's map entries stay; its EVs are explored again (ok_port) and
	 * their acknowledgements rewrite them */
}

/* Receive-port transitions driven by the ingress port an ACK/NACK reports
 * for its triggering packet (paper §4.6, Fig. FSM):
 *   DEAD/ROUTED(r) -> ALIVE    when a packet is reported on r;
 *   DEAD(r)        -> ROUTED   when an EV mapped to r is reported on 1-r:
 *                              routing has converged, r's EVs are relearned. */
static void rx_report(struct pa *p, uint16_t ev, int rep)
{
	int raw;

	if (p->s == SCH_ORACLE || rep < 0 || rep > 1)
		return;
	if (!rx_usable(p, rep)) {
		p->dead[rep] = p->st.dead[rep] = false;
		p->routed[rep] = p->st.routed[rep] = false;
	}
	if (ev >= p->map->n)
		return;
	raw = p->map->rho[ev];
	if (raw >= 0 && raw != rep && p->dead[raw])
		to_routed(p, raw);
}

static void quarantine(struct pa *p, uint16_t ev, simtime_t now)
{
	int q = 0;

	for (int e = 0; e < p->map->n; e++)
		q += p->q_until[e] > now;
	if (q >= p->cfg->quarantine_max_frac * p->map->n)
		return;				/* cap: never retire too many EVs */
	p->q_until[ev] = now + (simtime_t)(p->cfg->quarantine_rtts * (double)p->rtt);
	p->st.quarantined++;
}

/* ---------- scheduling ---------- */

struct okarg { struct pa *p; int r; uint8_t mask; simtime_t now; };

static bool ev_usable(const struct pa *p, uint16_t ev, uint8_t mask, simtime_t now)
{
	int g;

	if (ev >= p->map->n || !((mask >> p->map->tau[ev]) & 1) || p->q_until[ev] > now)
		return false;
	g = rho_at(p, ev, now);
	if (g >= 0 && p->g[2 * p->map->tau[ev] + g].dead)
		return false;
	return true;
}

static bool ok_port(void *a, uint16_t ev)
{
	struct okarg *o = a;

	int r = rho_at(o->p, ev, o->now);

	if (!ev_usable(o->p, ev, o->mask, o->now))
		return false;
	if (o->r < 0)			/* exploration: unknown, or on a routed-away port */
		return r < 0 || o->p->routed[r];
	return r == o->r;
}

static bool can_sub(const struct pa *p, int r)
{
	return subwin(p) ? nscc_can_send(&p->sub[r]) : true;
}

/* The acknowledgement-request policy (paper §4.3, Table "AR policy"). */
enum ar_reason { AR_NONE, AR_UNKNOWN, AR_PROBE, AR_PERIODIC, AR_WINDOW };

static void need_ar(struct pa *p, struct send_params *sp, enum ar_reason why)
{
	if (why == AR_NONE || sp->ack_req)
		return;
	sp->ack_req = true;
	switch (why) {
	case AR_UNKNOWN: p->st.ar_unknown++; break;
	case AR_PROBE: p->st.ar_probe++; break;
	case AR_PERIODIC: p->st.ar_periodic++; break;
	case AR_WINDOW: p->st.ar_window++; break;
	default: break;
	}
}

static bool send_unknown(struct pa *p, uint8_t mask, simtime_t now, struct send_params *sp)
{
	struct okarg oa = { p, -1, mask, now };
	double room = p->mtu;
	int e;

	if (subwin(p))
		room = p->sub[0].cwnd + p->sub[1].cwnd - p->sub[0].inflight - p->sub[1].inflight -
		       p->unk_inflight;
	if (room < p->mtu)
		return false;
	e = evpool_next_oblivious(&p->unk, ok_port, &oa);
	if (e < 0)
		return false;
	p->pending = (struct psninfo){ -1, -1, 0 };
	p->st.unk_sends++;
	sp->ev = (uint16_t)e;
	sp->port = p->map->tau[e];
	return true;
}

static bool pa_gsp(struct ccc *c, uint8_t mask, simtime_t now, struct send_params *sp)
{
	struct pa *p = (struct pa *)c;
	bool learning;
	int order[2], cand[2], nc = 0, e = -1, r = -1;

	sp->ack_req = false;
	sp->probe = false;
	infer(p, now);
	/* probes: dead receive port, dead (tau,rho) group, dead tx port */
	for (int i = 0; i < 2 && sp->new_data; i++)
		if (p->dead[i] && now >= p->next_probe[i]) {
			struct okarg oa = { p, i, mask, now };


			e = evpool_next_oblivious(&p->pool[i], ok_port, &oa);
			if (e >= 0) {
				p->next_probe[i] = now + probe_iv(p);
				p->pending = (struct psninfo){ (int8_t)i, (int8_t)(2 * p->map->tau[e] + i), 0 };
				p->st.probes++;
				sp->probe = true;
				need_ar(p, sp, AR_PROBE);
				sp->ev = (uint16_t)e;
				sp->port = p->map->tau[e];
				return true;
			}
		}
	for (int k = 0; k < 2 && sp->new_data; k++)
		if (p->map->tx_dead[k] && p->tx_host_up[k] && now >= p->map->tx_next_probe[k] && ((mask >> k) & 1)) {
			/* send on port k with a reserved EV; the ACK only tells whether k works */
			p->map->tx_next_probe[k] = now + probe_iv(p);
			p->pending = (struct psninfo){ -1, -1, F_TXPROBE };
			p->st.probes++;
			sp->probe = true;
			need_ar(p, sp, AR_PROBE);
			sp->ev = (uint16_t)(p->map->n + k + 2 * (int)(p->map->tx_probes++ % TXP_EVS));
			sp->port = (uint8_t)k;
			return true;
		}
	for (int g = 0; g < 4 && sp->new_data; g++)
		if (p->g[g].dead && now >= p->g[g].next_probe && ((mask >> (g / 2)) & 1)) {
			for (int ev = 0; ev < p->map->n; ev++)
				if (p->map->tau[ev] == g / 2 && rho_at(p, (uint16_t)ev, now) == g % 2) {
					p->g[g].next_probe = now + probe_iv(p);
					p->pending = (struct psninfo){ (int8_t)(g % 2), (int8_t)g, 0 };
					p->st.probes++;
					sp->probe = true;
					need_ar(p, sp, AR_PROBE);
					sp->ev = (uint16_t)ev;
					sp->port = (uint8_t)(g / 2);
					return true;
				}
		}
	if (!subwin(p) && !nscc_can_send(&p->agg))
		return false;
	/* Use an EV whose receive port is not known yet while a usable port has
	 * fewer than MIN_MAPPED known EVs, and one in every unk_every sends to
	 * keep spreading over the EV space. No AR: its ACK reports the port. */
	learning = false;
	for (int q = 0; q < 2 && p->s != SCH_ORACLE; q++)
		learning |= rx_usable(p, q) && mapped(p, q, now) < MIN_MAPPED;
	if ((learning || ++p->since_unk >= p->cfg->unk_every) && p->s != SCH_ORACLE) {
		p->since_unk = 0;
		if (send_unknown(p, mask, now, sp))
			return true;
	}
	/* Blocks: up to pa.block consecutive packets toward one receive port, so
	 * that the receiver's per-port ACK coalescing covers them; a block ends
	 * early when its port cannot send, and the next one goes to the other
	 * port when it can. */
	if (p->blk_left > 0 && rx_usable(p, p->blk_port) && can_sub(p, p->blk_port) && now >= p->avoid[p->blk_port]) {
		cand[nc++] = p->blk_port;
	} else {
		order[0] = 1 - p->blk_port;
		order[1] = p->blk_port;
		for (int pass = 0; pass < 2 && nc == 0; pass++)
			for (int i = 0; i < 2; i++) {
				int q = order[i];

				if (!rx_usable(p, q) || !can_sub(p, q))
					continue;
				if (pass == 0 && now < p->avoid[q])
					continue;
				cand[nc++] = q;
			}
		if (p->s == SCH_ORACLE && nc == 2) {
			uint64_t q0 = topo_rxq_bytes(p->topo, p->dst, cand[0]);
			uint64_t q1 = topo_rxq_bytes(p->topo, p->dst, cand[1]);
			if (q1 < q0) {
				int t = cand[0]; cand[0] = cand[1]; cand[1] = t;
			}
		}
	}
	if (!nc)
		return false;
	for (int i = 0; i < nc && e < 0; i++) {
		struct okarg oa = { p, cand[i], mask, now };

		e = evpool_next_reps(&p->pool[cand[i]], now, ok_port, &oa);
		r = cand[i];
	}
	if (e < 0)
		return send_unknown(p, mask, now, sp);
	if (r != p->blk_port || p->blk_left <= 0) {
		p->blk_port = r;
		p->blk_left = p->cfg->block;
	}
	p->blk_left--;
	p->pending = (struct psninfo){ (int8_t)r, (int8_t)(2 * p->map->tau[e] + r), 0 };
	p->st.sends[r]++;
	sp->ev = (uint16_t)e;
	sp->port = p->map->tau[e];
	/* the receiver ACKs every ack_every packets of one port; request an ACK
	 * also when the sub-window's NSCC.AckRequest() asks for one */
	{
		struct nscc *n = subwin(p) ? &p->sub[r] : &p->agg;

		n->inflight += p->mtu;
		if (nscc_ack_request(n, p->cfg->ack_every * p->mtu))
			need_ar(p, sp, AR_WINDOW);
		n->inflight -= p->mtu;
	}
	return true;
}

static void pa_send(struct ccc *c, uint32_t psn, uint16_t ev, uint8_t port, uint32_t bytes, simtime_t now)
{
	struct pa *p = (struct pa *)c;
	struct psninfo x = p->pending;

	(void)ev; (void)port;
	if (psn >= p->pi_cap) {
		uint32_t ncap = p->pi_cap ? p->pi_cap * 2 : 4096;
		while (ncap <= psn)
			ncap *= 2;
		p->pi = realloc(p->pi, ncap * sizeof(*p->pi));
		for (uint32_t i = p->pi_cap; i < ncap; i++)
			p->pi[i] = (struct psninfo){ -2, -1, 0 };
		p->pi_cap = ncap;
	}
	p->pi[psn] = x;
	if (!subwin(p))
		nscc_on_send(&p->agg, bytes);
	else if (x.sub < 0)
		p->unk_inflight += bytes;
	else
		nscc_on_send(&p->sub[x.sub], bytes);
	if (x.grp >= 0 && !p->g[x.grp].pending) {
		p->g[x.grp].pending = true;
		p->g[x.grp].first_unacked = now;
	}
}

static struct psninfo info(const struct pa *p, uint32_t psn)
{
	return psn < p->pi_cap ? p->pi[psn] : (struct psninfo){ -2, -1, 0 };
}

static void tx_alive(struct pa *p, int k)
{
	if (p->map->tx_dead[k]) {
		p->map->tx_dead[k] = p->st.tx_dead[k] = false;
		set_tau_from_state(p);
	}
}

static void pa_ack(struct ccc *c, const struct ack_info *a, simtime_t now)
{
	struct pa *p = (struct pa *)c;
	double by = 0;
	int tr = a->rx_port, o;
	double s = PS_TO_S(now);

	for (int i = 0; i < a->n_acked; i++) {
		const struct resolved *r = &a->acked[i];
		struct psninfo x = info(p, r->psn);
		bool known = r->port_known && tr >= 0 && tr < 2;

		/* A packet covered only by CACK and sent toward the other port is
		 * ambiguous: a lost ACK of that port may have reported it. Release
		 * its bytes, but take no port information from it. */
		if (known && r->by_cack && x.sub >= 0 && x.sub != tr)
			known = false;

		if (x.flags & F_TXPROBE)
			tx_alive(p, r->tx_port);
		/* liveness: a group is revived only by a packet reported on the
		 * group's own receive port */
		grp_ack(p, x.grp, known && x.grp % 2 == tr, now);
		if (known && !(x.flags & F_TXPROBE)) {
			rx_report(p, r->ev, tr);
			learn(p, r->ev, tr, now);
		}
		if (!subwin(p))
			continue;
		/* bytes leave the window they were charged to; the increase goes to
		 * the port they actually arrived on */
		if (x.sub >= 0)
			p->sub[x.sub].inflight -= r->bytes;
		else if (x.sub == -1)
			p->unk_inflight -= r->bytes;
		if (known) {
			p->sub[tr].inflight += r->bytes;
			by += r->bytes;
		}
	}
	if (tr >= 0 && tr < 2 && a->n_acked == 0)
		rx_report(p, a->trig_ev, tr);
	if (!subwin(p)) {
		nscc_on_ack(&p->agg, a->newly_rcvd, a->m, a->rtt, s);
		if (tr >= 0 && tr < 2 && a->trig_ev < p->map->n)
			evpool_feedback(&p->pool[tr], a->trig_ev, a->m, now, p->rtt);
		return;
	}
	if (tr < 0 || tr > 1)
		return;
	nscc_on_ack(&p->sub[tr], by, a->m, a->rtt, s);
	markwin_add(&p->mw[tr], a->m, now, p->rtt);
	o = 1 - tr;
	if (markfrac(&p->mw[tr]) > p->cfg->port_mark_frac && markfrac(&p->mw[o]) < p->cfg->other_port_max)
		p->avoid[tr] = now + p->rtt;
	if (a->trig_ev < p->map->n)
		evpool_feedback(&p->pool[tr], a->trig_ev, a->m, now, p->rtt);
	update_coupling(p);
	infer(p, now);
}

static void pa_loss(struct ccc *c, const struct loss_info *l, simtime_t now)
{
	struct pa *p = (struct pa *)c;
	struct psninfo x = info(p, l->r->psn);
	int rx = l->rx_port >= 0 ? l->rx_port : rho_at(p, l->r->ev, now);
	double s = PS_TO_S(now);

	if (l->rx_port >= 0) {
		rx_report(p, l->r->ev, l->rx_port);
		if (!(x.flags & F_TXPROBE))
			learn(p, l->r->ev, l->rx_port, now);
	}
	if (l->trimmed)			/* a NACK proves the path delivers */
		grp_ack(p, x.grp, x.grp % 2 == l->rx_port, now);
	if (!subwin(p)) {
		if (l->trimmed)
			nscc_on_nack(&p->agg, l->r->bytes, true, -1, s);
		else
			nscc_on_inferred_loss(&p->agg, l->r->bytes);
	} else if (x.sub >= 0) {
		if (l->trimmed)
			nscc_on_nack(&p->sub[x.sub], l->r->bytes, true, -1, s);
		else
			nscc_on_inferred_loss(&p->sub[x.sub], l->r->bytes);
	} else if (x.sub == -1) {
		p->unk_inflight -= l->r->bytes;
	}
	infer(p, now);
	/* a timeout not explained by a dead port or group: quarantine the EV */
	if (subwin(p) && p->cfg->trim && l->timeout && !(x.flags & F_TXPROBE)) {
		bool explained = (rx >= 0 && p->dead[rx]) || p->map->tx_dead[l->r->tx_port] ||
				 (x.grp >= 0 && p->g[x.grp].dead);
		if (!explained)
			quarantine(p, l->r->ev, now);
	}
	/* a loss without a port report, of a packet sent while its EV was
	 * unknown, is attributed to no port: its bytes left the unknown pool
	 * above, and it changes no window, marked fraction or EV pool */
	if (l->rx_port < 0 && x.sub == -1)
		return;
	if (rx < 0 || rx > 1)
		return;
	if (subwin(p))
		markwin_add(&p->mw[rx], true, now, p->rtt);
	if (l->r->ev < p->map->n)
		evpool_feedback(&p->pool[rx], l->r->ev, true, now, p->rtt);
}

static void pa_port(struct ccc *c, uint8_t port, bool up, simtime_t now)
{
	struct pa *p = (struct pa *)c;

	(void)now;
	p->tx_host_up[port] = up;
	if (up)
		p->map->tx_dead[port] = p->st.tx_dead[port] = false;
	set_tau_from_state(p);
}

static double pa_inflight(const struct ccc *c)
{
	const struct pa *p = (const struct pa *)c;

	return subwin(p) ? p->sub[0].inflight + p->sub[1].inflight + p->unk_inflight : p->agg.inflight;
}

static void pa_free(struct ccc *c)
{
	struct pa *p = (struct pa *)c;

	free(p->pi);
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
	p->tx_host_up[0] = p->tx_host_up[1] = true;
	rng_seed(&rg, env->seed);
	for (int e = 0; e < n; e++) {
		evs[e] = (uint16_t)e;
	}
	for (int r = 0; r < 2; r++) {
		evpool_init(&p->pool[r], evs, (uint16_t)n, &rg);
		p->pool[r].sat_frac = env->cfg->sat_frac;
	}
	evpool_init(&p->unk, evs, (uint16_t)n, &rg);
	/* Increase constants from the CCC's aggregate BDP; window cap per port
	 * (paper §4.4). */
	nscc_params_default(&np, env->port_Bps * 2, PS_TO_S(env->base_rtt), env->mtu, env->cfg->trim);
	nscc_init(&p->agg, &np, 0);
	np.linkspeed = env->port_Bps;
	np.bdp = env->port_Bps * PS_TO_S(env->base_rtt);
	np.max_wnd = 1.5 * np.bdp * env->cfg->sub_maxwnd_ports;
	for (int r = 0; r < 2; r++)
		nscc_init(&p->sub[r], &np, 0);
	return &p->c;
}

void pa_get_stats(struct ccc *c, struct pa_stats *st)
{
	const struct pa *p = (const struct pa *)c;

	*st = p->st;
	for (int k = 0; k < 2; k++)	/* tx state is per destination (shared) */
		st->tx_dead[k] = p->map->tx_dead[k];
}
double pa_sub_cwnd(struct ccc *c, int r) { return ((struct pa *)c)->sub[r].cwnd; }
double pa_sub_inflight(struct ccc *c, int r) { return ((struct pa *)c)->sub[r].inflight; }
uint32_t pa_marked_count(struct ccc *c, int r) { return ((struct pa *)c)->mw[r].marked; }
const struct nscc *pa_sub(struct ccc *c, int r) { return &((struct pa *)c)->sub[r]; }
