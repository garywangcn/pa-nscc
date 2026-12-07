/* Adapter: drives the reference CC library (cc/uet_cc_st.c) as a CCC. */
#include <stdlib.h>
#include "ccc.h"
#include "../../../cc/uet_cc_st.h"

uint64_t ref_sim_now_ps;

struct refc {
	struct ccc c;
	struct uet_cc_ctx *cc;
	bool ready;
	double inflight;
	double mtu;
	uint32_t base_us;
};

void uet_cc_state_update(void *handle, bool can_send) { ((struct refc *)handle)->ready = can_send; }

static bool r_gsp(struct ccc *c, uint8_t mask, simtime_t now, struct send_params *sp)
{
	struct refc *r = (struct refc *)c;
	uint32_t e;

	sp->ack_req = false;
	sp->probe = false;

	ref_sim_now_ps = now;
	if (!r->ready)
		return false;
	e = uet_cc_send_complete(r->cc, (uint32_t)r->mtu, false);
	sp->ev = (uint16_t)e;
	sp->port = (uint8_t)(e % 2);
	if (!((mask >> sp->port) & 1))
		sp->port = (uint8_t)(1 - sp->port);
	r->inflight += r->mtu;
	return true;
}

static void r_send(struct ccc *c, uint32_t psn, uint16_t ev, uint8_t p, uint32_t b, simtime_t now)
{ (void)psn; (void)c; (void)ev; (void)p; (void)b; (void)now; }

static void r_ack(struct ccc *c, const struct ack_info *a, simtime_t now)
{
	struct refc *r = (struct refc *)c;
	uint16_t ev = a->trig_ev;
	uint32_t rtt_us = a->rtt >= 0 ? (uint32_t)(a->rtt * 1e6 + 0.5) : r->base_us;

	ref_sim_now_ps = now;
	r->inflight -= a->newly_rcvd;
	uet_cc_process_ack(r->cc, &ev, a->m, rtt_us, -(int32_t)a->newly_rcvd);
}

static void r_loss(struct ccc *c, const struct loss_info *l, simtime_t now)
{
	struct refc *r = (struct refc *)c;
	uint16_t ev = l->r->ev;

	ref_sim_now_ps = now;
	r->inflight -= l->r->bytes;
	uet_cc_process_loss(r->cc, l->r->bytes, &ev,
			    l->trimmed ? UET_CC_LOSS_TYPE_NACK :
			    l->timeout ? UET_CC_LOSS_TYPE_TIMEOUT : UET_CC_LOSS_TYPE_SACK, false);
}

static void r_port(struct ccc *c, uint8_t p, bool up, simtime_t now) { (void)c; (void)p; (void)up; (void)now; }
static double r_inflight(const struct ccc *c) { return ((const struct refc *)c)->inflight; }
static void r_free(struct ccc *c) { struct refc *r = (struct refc *)c; uet_cc_free_ctx(r->cc); free(r); }

static const struct ccc_ops ref_ops = { r_gsp, r_send, r_ack, r_loss, r_port, r_inflight, r_free };

struct ccc *ref_ccc_new(const struct ccc_env *env)
{
	struct refc *r = calloc(1, sizeof(*r));

	r->c.ops = &ref_ops;
	r->mtu = env->mtu;
	r->base_us = (uint32_t)(PS_TO_S(env->base_rtt) * 1e6 + 0.5);
	if (!r->base_us)
		r->base_us = 1;
	r->cc = uet_cc_alloc_ctx(UET_CC_SELECTIVE_SPRAY, env->cfg->trim, (uint16_t)env->mtu,
				 (uint32_t)(env->port_Bps * 2 * 8 / 1e6), r->base_us,
				 (uint16_t)env->cfg->ev_space, r);
	uet_cc_req_to_send(r->cc, 1u << 30);
	return &r->c;
}
