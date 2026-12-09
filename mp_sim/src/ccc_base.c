/* Baseline CCCs: ROCELAG (one port, one EV), NSCC with oblivious spraying,
 * NSCC with REPS. Transmit port of an EV is ev % 2 (UE 1.1 §3.6.16.6). */
#include <stdlib.h>
#include "ccc.h"
#include "nscc.h"
#include "lb.h"

struct base {
	struct ccc c;
	enum scheme s;
	struct nscc n;
	struct evpool pool;
	uint16_t fixed_ev;
	uint8_t fixed_port;
	simtime_t rtt, to_retire;
	double mtu, ack_trig;
	bool trim;
};

/* schemes that use REPS (UE 1.1 3.6.16.4) for EV selection */
static bool uses_reps(enum scheme s) { return s == SCH_NSCC_REPS || s == SCH_NSCC_REPS_TO; }

static bool port_ok(void *arg, uint16_t ev) { return (*(uint8_t *)arg >> (ev % 2)) & 1; }

static bool b_gsp(struct ccc *c, uint8_t mask, simtime_t now, struct send_params *sp)
{
	struct base *b = (struct base *)c;
	int e;

	if (!nscc_can_send(&b->n))
		return false;
	b->n.inflight += b->mtu;		/* AckRequest sees this packet in flight */
	sp->probe = false;
	sp->ack_req = nscc_ack_request(&b->n, b->ack_trig);
	b->n.inflight -= b->mtu;
	if (b->s == SCH_ROCELAG) {
		if (!((mask >> b->fixed_port) & 1))
			return false;
		sp->port = b->fixed_port;
		sp->ev = b->fixed_ev;
		return true;
	}
	e = uses_reps(b->s) ? evpool_next_reps(&b->pool, now, port_ok, &mask)
			    : evpool_next_oblivious(&b->pool, port_ok, &mask);
	if (e < 0)
		return false;
	sp->ev = (uint16_t)e;
	sp->port = (uint8_t)(e % 2);
	return true;
}

static void b_send(struct ccc *c, uint32_t psn, uint16_t ev, uint8_t port, uint32_t bytes, simtime_t now)
{
	(void)psn; (void)ev; (void)port; (void)now;
	nscc_on_send(&((struct base *)c)->n, bytes);
}

static void b_ack(struct ccc *c, const struct ack_info *a, simtime_t now)
{
	struct base *b = (struct base *)c;

	nscc_on_ack(&b->n, a->newly_rcvd, a->m, a->rtt, PS_TO_S(now));
	if (uses_reps(b->s))
		evpool_feedback(&b->pool, a->trig_ev, a->m, now, b->rtt);
}

static void b_loss(struct ccc *c, const struct loss_info *l, simtime_t now)
{
	struct base *b = (struct base *)c;

	if (l->trimmed)
		nscc_on_nack(&b->n, l->r->bytes, true, -1, PS_TO_S(now));
	else
		nscc_on_inferred_loss(&b->n, l->r->bytes);
	if (uses_reps(b->s))
		evpool_feedback(&b->pool, l->r->ev, true, now, b->rtt);
	/* UE 1.1 §3.6.16.5: with trimming, congestion is reported by NACKs, so a
	 * timeout or inferred loss points at a failure; avoid the EV until routing
	 * has reconverged. No cap: the "too many EVs" caution is for no trimming.
	 * Without trimming a timeout may be congestion: no retirement (plain REPS). */
	if (b->s == SCH_NSCC_REPS_TO && b->trim && !l->trimmed)
		evpool_retire(&b->pool, l->r->ev, now + b->to_retire);
}

static void b_port(struct ccc *c, uint8_t port, bool up, simtime_t now)
{
	(void)c; (void)port; (void)up; (void)now;	/* not port-aware */
}

static double b_inflight(const struct ccc *c) { return ((const struct base *)c)->n.inflight; }
static void b_free(struct ccc *c) { free(c); }

static const struct ccc_ops base_ops = { b_gsp, b_send, b_ack, b_loss, b_port, b_inflight, b_free };

const struct nscc *ccc_base_nscc(struct ccc *c) { return &((struct base *)c)->n; }

struct ccc *ccc_base_new(enum scheme s, const struct ccc_env *env)
{
	struct base *b = calloc(1, sizeof(*b));
	struct nscc_params p;
	struct rng r;
	uint16_t evs[EV_MAX];
	int nports = s == SCH_ROCELAG ? 1 : 2;

	b->c.ops = &base_ops;
	b->s = s;
	b->rtt = env->base_rtt;
	b->to_retire = env->cfg->to_retire;
	b->trim = env->cfg->trim;
	b->mtu = env->mtu;
	b->ack_trig = env->cfg->ack_every * env->mtu;	/* ACK_Gen_Trigger */
	rng_seed(&r, env->seed);
	/* CCC BDP spans the sprayed ports (UE 1.1 §3.6.17 informative note) */
	nscc_params_default(&p, env->port_Bps * nports, PS_TO_S(env->base_rtt), env->mtu, env->cfg->trim);
	nscc_init(&b->n, &p, 0);
	for (int i = 0; i < env->cfg->ev_space; i++)
		evs[i] = (uint16_t)i;
	evpool_init(&b->pool, evs, (uint16_t)env->cfg->ev_space, &r);
	b->pool.sat_frac = env->cfg->sat_frac;
	b->fixed_ev = (uint16_t)rng_below(&r, (uint32_t)env->cfg->ev_space);
	b->fixed_port = (uint8_t)(env->force_port >= 0 ? env->force_port : (int)(env->pdc_id % 2));
	return &b->c;
}
