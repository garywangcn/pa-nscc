/* Simplified RUD transport and per-host port scheduler. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "transport.h"

enum { TX_UNSENT, TX_INFLIGHT, TX_ACKED, TX_LOST };

struct txrec {
	simtime_t tx_time;
	uint32_t bytes;
	uint16_t ev;
	uint8_t lport, pport, state, rtx_count;
};

struct pdc {
	struct transport *tr;
	uint32_t id;
	int src, dst;
	uint64_t bytes;
	uint32_t npkts, next_new, s_cack, n_acked;
	simtime_t newest_acked_tx;	/* RACK: latest tx_time among acked packets */
	struct txrec *rec;
	uint32_t *rtxq;
	uint32_t rtx_head, rtx_n;
	uint64_t last_rcvd;
	simtime_t start, end;
	bool started, done, rto_armed;
	uint64_t retx;
	struct ccc *ccc;
	enum scheme scheme;
	pdc_done_fn done_cb;
	void *arg;
	/* receiver side */
	uint8_t *got;			/* 0: missing; port-aware: 1 + ingress port */
	uint8_t *rep;			/* port-aware: already acknowledged to the sender */
	uint32_t r_cack;
	uint32_t r_rep_cack;		/* CACK last sent; never beyond r_cack */
	uint64_t r_rcvd;
	int r_since_ack;
	uint64_t acks_rx[2];
	/* per-port ACK coalescing (port-aware PDCs): the PSNs received on
	 * one port since that port's last ACK */
	struct portgrp {
		uint32_t base, hi;
		uint64_t bits;
		int n;
		uint32_t gen;		/* for the coalescing timer */
		struct { uint32_t psn; uint16_t ev; bool m, retx; } trig;
	} g[2];				/* one open group per ingress port */
};

struct host {
	struct pdc **pdcs;
	int n, cap, rr;
	bool up_det[2];
	uint64_t tx_bytes[2], rx_bytes[2];
};

struct transport {
	struct sim_cfg c;
	struct sim *s;
	struct topo *t;
	struct host *hosts;
	int H;
	struct pdc **pdcs;
	uint32_t npdcs, cap;
	void **dst_state;		/* [H*H] PA shared maps */
	simtime_t rto, reorder;
	uint32_t test_drop_psn;
	ctrl_tap_fn test_tap;
};

static void host_kick(struct transport *tr, int h, simtime_t now);

static uint32_t pkt_payload(const struct pdc *p, uint32_t psn)
{
	uint64_t off = (uint64_t)psn * p->tr->c.mtu_payload;
	uint64_t left = p->bytes - off;

	return (uint32_t)(left < (uint64_t)p->tr->c.mtu_payload ? left : (uint64_t)p->tr->c.mtu_payload);
}

static struct resolved mkres(const struct pdc *p, uint32_t psn)
{
	const struct txrec *r = &p->rec[psn];

	return (struct resolved){ psn, r->ev, r->lport, r->bytes, r->tx_time, r->rtx_count > 0, false, false };
}

/* ---------- sending ---------- */

static bool has_data(struct pdc *p)
{
	while (p->rtx_n && p->rec[p->rtxq[p->rtx_head]].state != TX_LOST) {
		p->rtx_head = (p->rtx_head + 1) % p->npkts;
		p->rtx_n--;
	}
	return p->started && !p->done && (p->rtx_n || p->next_new < p->npkts);
}

static void ev_rto(void *ctx, void *arg, simtime_t now);

static void arm_rto(struct pdc *p, simtime_t at)
{
	if (p->rto_armed)
		return;
	p->rto_armed = true;
	sim_at(p->tr->s, at, ev_rto, p->tr, p);
}

static void send_one(struct pdc *p, uint8_t pport, const struct send_params *sp, simtime_t now)
{
	struct transport *tr = p->tr;
	uint32_t psn;
	struct txrec *r;
	struct pkt *k;
	bool retx = false;
	uint8_t lport = sp->port;
	uint16_t ev = sp->ev;

	/* A probe toward a possibly dead port carries new data when there is
	 * any, so it never holds up the retransmission blocking CACK. */
	if (p->rtx_n && !(sp->probe && p->next_new < p->npkts)) {
		psn = p->rtxq[p->rtx_head];
		p->rtx_head = (p->rtx_head + 1) % p->npkts;
		p->rtx_n--;
		retx = true;
	} else {
		psn = p->next_new++;
	}
	r = &p->rec[psn];
	r->ev = ev;
	r->lport = lport;
	r->pport = pport;
	r->tx_time = now;
	r->bytes = pkt_payload(p, psn) + (uint32_t)tr->c.hdr_bytes;
	r->state = TX_INFLIGHT;
	if (retx) {
		r->rtx_count++;
		p->retx++;
	}
	p->ccc->ops->on_send(p->ccc, psn, ev, lport, r->bytes, now);
	tr->hosts[p->src].tx_bytes[pport] += r->bytes;
	arm_rto(p, now + tr->rto);
	if (!retx && psn == tr->test_drop_psn) {
		/* test hook: occupy the port but lose the packet */
		k = calloc(1, sizeof(*k));
		k->type = PKT_DATA; k->src = (uint16_t)p->src; k->dst = (uint16_t)p->src;
		k->size = r->bytes; k->ttl = 0; k->pdc = UINT32_MAX;
		topo_host_send(tr->t, p->src, pport, k);
		return;
	}
	k = calloc(1, sizeof(*k));
	k->type = PKT_DATA;
	k->src = (uint16_t)p->src;
	k->dst = (uint16_t)p->dst;
	k->pdc = p->id;
	k->psn = psn;
	k->ev = ev;
	k->tx_port = pport;
	k->size = r->bytes;
	k->payload = pkt_payload(p, psn);
	k->retx = retx;
	k->ar = sp->ack_req || psn == p->npkts - 1;
	k->tx_time = now;
	topo_host_send(tr->t, p->src, pport, k);
}

static uint8_t phys_of(const struct host *h, uint8_t lport)
{
	if (h->up_det[lport] || !h->up_det[1 - lport])
		return lport;
	return (uint8_t)(1 - lport);		/* silent LAG remap */
}

static void host_kick(struct transport *tr, int hi, simtime_t now)
{
	struct host *h = &tr->hosts[hi];

	for (int guard = 0; guard < 4; guard++) {
		bool idle[2], sent = false;
		uint8_t amask = 0, lmask = 0;	/* port-aware / logical (LAG) views */

		for (int k = 0; k < 2; k++)
			idle[k] = topo_host_port_idle(tr->t, hi, k);
		for (int k = 0; k < 2; k++) {
			if (idle[k] && h->up_det[k])
				amask |= (uint8_t)(1 << k);
			if (idle[phys_of(h, (uint8_t)k)])
				lmask |= (uint8_t)(1 << k);
		}
		if (!(amask | lmask) || !h->n)
			return;
		for (int i = 0; i < h->n && !sent; i++) {
			struct pdc *p = h->pdcs[(h->rr + i) % h->n];
			struct send_params sp;
			uint8_t pport;

			bool aware = ccc_port_aware(p->scheme);

			if (!has_data(p))
				continue;
			sp.new_data = p->next_new < p->npkts;
			if (!p->ccc->ops->get_send_params(p->ccc, aware ? amask : lmask, now, &sp))
				continue;
			pport = aware ? sp.port : phys_of(h, sp.port);
			if (!idle[pport])
				continue;
			send_one(p, pport, &sp, now);
			h->rr = (h->rr + i + 1) % h->n;
			sent = true;
		}
		if (!sent)
			return;
	}
}

/* ---------- loss detection ---------- */

static void mark_lost(struct pdc *p, uint32_t psn, bool trimmed, bool timeout, int8_t rx_port,
		      bool m, simtime_t now)
{
	struct txrec *r = &p->rec[psn];
	struct resolved res;
	struct loss_info li;

	if (r->state != TX_INFLIGHT)
		return;
	r->state = TX_LOST;
	p->rtxq[(p->rtx_head + p->rtx_n) % p->npkts] = psn;
	p->rtx_n++;
	res = mkres(p, psn);
	li = (struct loss_info){ &res, trimmed, timeout, rx_port, m };
	p->ccc->ops->on_loss(p->ccc, &li, now);
}

static void ev_rto(void *ctx, void *arg, simtime_t now)
{
	struct transport *tr = ctx;
	struct pdc *p = arg;
	simtime_t next = SIMTIME_NEVER;

	p->rto_armed = false;
	if (p->done)
		return;
	for (uint32_t psn = p->s_cack; psn < p->next_new; psn++) {
		struct txrec *r = &p->rec[psn];

		if (r->state != TX_INFLIGHT)
			continue;
		if (r->tx_time + tr->rto <= now)
			mark_lost(p, psn, false, true, -1, false, now);
		else if (r->tx_time + tr->rto < next)
			next = r->tx_time + tr->rto;
	}
	if (next != SIMTIME_NEVER)
		arm_rto(p, next);
	host_kick(tr, p->src, now);
}

/* ---------- receiving ---------- */

static void send_ctrl(struct transport *tr, int host, int8_t prefer, struct pkt *k)
{
	struct host *h = &tr->hosts[host];
	int port = prefer >= 0 ? prefer : 0;

	if (tr->test_tap) {
		tr->test_tap(k);
		free(k);
		return;
	}
	if (!h->up_det[port] && h->up_det[1 - port])
		port = 1 - port;
	topo_host_send(tr->t, host, port, k);
}

/* Per-port ACK. Every packet that an acknowledgement newly acknowledges
 * arrived on the port it reports, in two reserved pds.flags bits:
 *  - CACK advances only over packets of this port and packets that earlier
 *    acknowledgements already reported; it stops at the first unreported
 *    packet of the other port, which that port's own ACK will cover. A CACK
 *    below the true cumulative point is always valid.
 *  - packets of the group beyond the new CACK go into the SACK bitmap (or,
 *    for a single packet, ack_psn alone).
 * CACK and loss detection stay per PDC over the shared PSN space; only what
 * one message newly covers is per port. */
static void flush_port_ack(struct transport *tr, struct pdc *p, int port)
{
	struct portgrp *g = &p->g[port];
	struct pkt *k;
	uint32_t c = p->r_rep_cack, base;
	uint8_t mine = (uint8_t)(1 + port);

	if (!g->n)
		return;
	while (c < p->r_cack && (p->got[c] == mine || p->rep[c]))
		p->rep[c++] = 1;
	p->r_rep_cack = c;
	k = calloc(1, sizeof(*k));
	k->type = PKT_ACK;
	k->src = (uint16_t)p->dst; k->dst = (uint16_t)p->src; k->pdc = p->id;
	k->psn = g->trig.psn;
	k->cack_psn = c;
	base = g->base > c ? g->base : c;
	k->sack_base = base;
	for (uint32_t i = 0; i < 64 && base + i <= g->hi; i++)
		if (base + i >= g->base && ((g->bits >> (base + i - g->base)) & 1)) {
			k->sack_bits |= 1ull << i;
			p->rep[base + i] = 1;
		}
	k->port_ack = true;
	k->rcvd_bytes = p->r_rcvd;
	k->ack_ev = g->trig.ev; k->ack_m = g->trig.m; k->ack_retx = g->trig.retx;
	k->ack_rx_port = (int8_t)port;
	k->size = PKT_ACK_SIZE;
	send_ctrl(tr, p->dst, (int8_t)port, k);
	g->n = 0;
	g->bits = 0;
	g->gen++;
}

/* Coalescing timer: a group that stops growing is acknowledged after
 * ack_delay, so a port that receives no more packets still reports. */
struct gtimer { struct pdc *p; int port; uint32_t gen; };

static void ev_gtimer(void *ctx, void *arg, simtime_t now)
{
	struct transport *tr = ctx;
	struct gtimer *t = arg;

	(void)now;
	if (t->p->g[t->port].n && t->p->g[t->port].gen == t->gen)
		flush_port_ack(tr, t->p, t->port);
	free(t);
}

/* Each ingress port has its own open group, flushed independently, because
 * both receive links deliver at the same time and arrivals interleave. */
static void rx_data_port(struct transport *tr, struct pdc *p, struct pkt *d, simtime_t now)
{
	int port = d->rx_port;
	struct portgrp *g = &p->g[port];
	bool force = false;

	if (g->n) {			/* keep the group within one 64-PSN bitmap */
		uint32_t lo = d->psn < g->base ? d->psn : g->base;
		uint32_t hi = d->psn > g->hi ? d->psn : g->hi;

		if (hi - lo >= 64)
			flush_port_ack(tr, p, port);
		else if (d->psn < g->base) {
			g->bits <<= g->base - d->psn;
			g->base = d->psn;
		}
	}
	if (!p->got[d->psn]) {
		p->got[d->psn] = (uint8_t)(1 + port);
		p->r_rcvd += d->size;
		while (p->r_cack < p->npkts && p->got[p->r_cack])
			p->r_cack++;
	} else {
		force = true;			/* duplicate: ACK at once */
	}
	if (!g->n) {
		struct gtimer *t = malloc(sizeof(*t));

		*t = (struct gtimer){ p, port, g->gen };
		sim_at(tr->s, now + tr->c.ack_delay, ev_gtimer, tr, t);
		g->base = g->hi = d->psn;
	}
	if (d->psn > g->hi)
		g->hi = d->psn;
	g->bits |= 1ull << (d->psn - g->base);
	g->n++;
	g->trig.psn = d->psn; g->trig.ev = d->ev; g->trig.m = d->ecn; g->trig.retx = d->retx;
	if (g->n >= tr->c.ack_every || d->ar || force || p->r_cack == p->npkts) {
		flush_port_ack(tr, p, port);
		if (p->r_cack == p->npkts)
			flush_port_ack(tr, p, 1 - port);	/* the other port's last packets */
	}
}

static void rx_data(struct transport *tr, struct pdc *p, struct pkt *d, simtime_t now)
{
	struct pkt *k;
	bool force = false;

	(void)now;
	if (d->trimmed) {
		k = calloc(1, sizeof(*k));
		k->type = PKT_NACK;
		k->src = d->dst; k->dst = d->src; k->pdc = d->pdc;
		k->nack_psn = d->psn; k->psn = d->psn;
		k->ack_ev = d->ev; k->ack_m = d->ecn; k->ack_rx_port = d->rx_port;
		k->ack_retx = d->retx; k->trimmed = true;
		k->size = PKT_ACK_SIZE;
		send_ctrl(tr, p->dst, d->rx_port, k);
		return;
	}
	if (ccc_port_aware(p->scheme)) {
		rx_data_port(tr, p, d, now);
		return;
	}
	if (!p->got[d->psn]) {
		p->got[d->psn] = 1;
		p->r_rcvd += d->size;
		while (p->r_cack < p->npkts && p->got[p->r_cack])
			p->r_cack++;
	} else {
		force = true;			/* duplicate: ACK at once */
	}
	if (++p->r_since_ack < tr->c.ack_every && !d->ar && !force && p->r_cack != p->npkts)
		return;
	p->r_since_ack = 0;
	k = calloc(1, sizeof(*k));
	k->type = PKT_ACK;
	k->src = d->dst; k->dst = d->src; k->pdc = d->pdc;
	k->psn = d->psn;
	k->cack_psn = p->r_cack;
	/* SACK bitmap base is an offset from CACK (UE 1.1 §3.5.10.8
	 * sack_psn_offset): keep the triggering PSN inside the bitmap. */
	k->sack_base = d->psn >= p->r_cack + 64 ? d->psn - 63 : p->r_cack;
	for (int i = 0; i < 64 && k->sack_base + (uint32_t)i < p->npkts; i++)
		if (p->got[k->sack_base + (uint32_t)i])
			k->sack_bits |= 1ull << i;
	k->rcvd_bytes = p->r_rcvd;
	k->ack_ev = d->ev; k->ack_m = d->ecn; k->ack_rx_port = d->rx_port; k->ack_retx = d->retx;
	k->size = PKT_ACK_SIZE;
	send_ctrl(tr, p->dst, d->rx_port, k);
}

static void finish(struct pdc *p, simtime_t now)
{
	struct host *h = &p->tr->hosts[p->src];

	p->done = true;
	p->end = now;
	for (int i = 0; i < h->n; i++)
		if (h->pdcs[i] == p) {
			memmove(&h->pdcs[i], &h->pdcs[i + 1], (size_t)(h->n - i - 1) * sizeof(*h->pdcs));
			h->n--;
			if (h->rr >= h->n)
				h->rr = 0;
			break;
		}
	if (p->done_cb)
		p->done_cb(p->arg, p);
}

static void ack_psn(struct pdc *p, uint32_t psn, struct resolved *out, int *n)
{
	struct txrec *r = &p->rec[psn];

	if (r->state == TX_ACKED || r->state == TX_UNSENT)
		return;
	if (r->state == TX_INFLIGHT)
		out[(*n)++] = mkres(p, psn);	/* lost ones were already charged */
	r->state = TX_ACKED;
	p->n_acked++;
	if (r->tx_time > p->newest_acked_tx)
		p->newest_acked_tx = r->tx_time;
}

static void rx_ack(struct transport *tr, struct pdc *p, struct pkt *a, simtime_t now)
{
	/* grown to what one ACK can newly cover: no cap, so no received packet
	 * is left TX_INFLIGHT for loss detection to mark lost */
	static struct resolved *buf;
	static size_t cap;
	size_t need;
	int n = 0, n0;
	struct txrec *tr_rec;
	struct ack_info ai;
	double rtt = -1;

	if (p->done)
		return;
	need = 64 + 1 + (a->cack_psn > p->s_cack ? a->cack_psn - p->s_cack : 0);
	if (need > cap) {
		cap = need > 2 * cap ? need : 2 * cap;
		buf = realloc(buf, cap * sizeof(*buf));
	}
	/* In a per-port ACK every newly acknowledged packet, whether covered by
	 * CACK, ack_psn or the SACK bitmap, arrived on the reported port, unless
	 * an earlier ACK of the other port was lost (see by_cack). */
	for (int i = 0; i < 64; i++)
		if ((a->sack_bits >> i) & 1) {
			uint32_t psn = a->sack_base + (uint32_t)i;
			if (psn >= p->npkts)
				continue;
			ack_psn(p, psn, buf, &n);
		}
	n0 = n;
	for (uint32_t psn = p->s_cack; psn < a->cack_psn && psn < p->npkts; psn++)
		ack_psn(p, psn, buf, &n);
	/* only CACK covers these: if an earlier ACK of the other port that
	 * reported them was lost, they are not this port's packets. The ACK's
	 * own trigger packet arrived on the reported port even when CACK
	 * already passes it. */
	for (int i = n0; i < n; i++)
		buf[i].by_cack = buf[i].psn != a->psn;
	if (a->psn < p->npkts)
		ack_psn(p, a->psn, buf, &n);
	if (a->port_ack)
		for (int i = 0; i < n; i++)
			buf[i].port_known = true;
	while (p->s_cack < p->npkts && p->rec[p->s_cack].state == TX_ACKED)
		p->s_cack++;
	tr_rec = &p->rec[a->psn];
	if ((tr_rec->rtx_count == 0 && !a->ack_retx) || (tr_rec->rtx_count == 1 && a->ack_retx))
		rtt = PS_TO_S(now - tr_rec->tx_time);
	ai.acked = buf;
	ai.n_acked = n;
	ai.trig_ev = a->ack_ev;
	ai.trig_tx_port = tr_rec->lport;
	ai.m = a->ack_m;
	ai.rx_port = a->ack_rx_port;
	ai.newly_rcvd = a->rcvd_bytes > p->last_rcvd ? (double)(a->rcvd_bytes - p->last_rcvd) : 0;
	if (a->rcvd_bytes > p->last_rcvd)
		p->last_rcvd = a->rcvd_bytes;
	ai.rtt = rtt;
	if (a->ack_rx_port >= 0 && a->ack_rx_port < 2)
		p->acks_rx[a->ack_rx_port]++;
	p->ccc->ops->on_ack(p->ccc, &ai, now);
	/* SACK-based loss inference, RACK-style so that spraying-induced
	 * reordering is not mistaken for loss: a packet is lost once a packet
	 * sent more than one reorder window after it has been acknowledged. */
	if (p->newest_acked_tx > tr->reorder)
		for (uint32_t psn = p->s_cack; psn < p->next_new; psn++)
			if (p->rec[psn].state == TX_INFLIGHT &&
			    p->rec[psn].tx_time + tr->reorder < p->newest_acked_tx)
				mark_lost(p, psn, false, false, -1, false, now);
	if (p->n_acked == p->npkts)
		finish(p, now);
}

static void deliver(void *ctx, int host, int port, struct pkt *k, simtime_t now)
{
	struct transport *tr = ctx;
	struct pdc *p = k->pdc < tr->npdcs ? tr->pdcs[k->pdc] : NULL;

	(void)port;
	if (!p) {
		free(k);
		return;
	}
	switch (k->type) {
	case PKT_DATA:
		tr->hosts[host].rx_bytes[k->rx_port] += k->size;
		rx_data(tr, p, k, now);
		break;
	case PKT_ACK:
		rx_ack(tr, p, k, now);
		host_kick(tr, p->src, now);
		break;
	case PKT_NACK:
		/* a NACK for the original (retx flag clear) that arrives after the
		 * packet was retransmitted is stale: the retransmission is still
		 * in flight. The flag cannot tell retransmissions apart. */
		if (!p->done && !(p->rec[k->nack_psn].rtx_count > 0 && !k->ack_retx))
			mark_lost(p, k->nack_psn, true, false, k->ack_rx_port, k->ack_m, now);
		host_kick(tr, p->src, now);
		break;
	}
	free(k);
}

static void port_free(void *ctx, int host, int port, simtime_t now)
{
	(void)port;
	host_kick(ctx, host, now);
}

/* ---------- lifecycle ---------- */

struct transport *transport_new(const struct sim_cfg *c, struct sim *s, struct topo *t)
{
	struct transport *tr = calloc(1, sizeof(*tr));
	simtime_t rto;

	tr->c = *c;
	tr->s = s;
	tr->t = t;
	tr->H = topo_hosts(t);
	tr->hosts = calloc((size_t)tr->H, sizeof(*tr->hosts));
	for (int i = 0; i < tr->H; i++)
		tr->hosts[i].up_det[0] = tr->hosts[i].up_det[1] = true;
	tr->dst_state = calloc((size_t)tr->H * tr->H, sizeof(void *));
	rto = (simtime_t)(c->rto_factor * (double)topo_base_rtt(t));
	tr->rto = rto > c->rto_min ? rto : c->rto_min;
	tr->reorder = (simtime_t)(c->reorder_rtts * (double)topo_base_rtt(t));
	tr->test_drop_psn = UINT32_MAX;
	topo_set_callbacks(t, deliver, port_free, tr);
	return tr;
}

void transport_free(struct transport *tr)
{
	if (!tr)
		return;
	for (uint32_t i = 0; i < tr->npdcs; i++) {
		struct pdc *p = tr->pdcs[i];
		p->ccc->ops->free(p->ccc);
		free(p->rec);
		free(p->rtxq);
		free(p->got);
		free(p->rep);
		free(p);
	}
	for (int i = 0; i < tr->H * tr->H; i++)
		if (tr->dst_state[i])
			pa_dst_state_free(tr->dst_state[i]);
	for (int i = 0; i < tr->H; i++)
		free(tr->hosts[i].pdcs);
	free(tr->dst_state);
	free(tr->hosts);
	free(tr->pdcs);
	free(tr);
}

static void ev_start(void *ctx, void *arg, simtime_t now)
{
	struct pdc *p = arg;

	p->started = true;
	host_kick(ctx, p->src, now);
}

struct pdc *pdc_open(struct transport *tr, int src, int dst, uint64_t bytes, simtime_t start,
		     pdc_done_fn done, void *arg)
{
	return pdc_open_ex(tr, src, dst, bytes, start, tr->c.scheme, -1, done, arg);
}

struct pdc *pdc_open_ex(struct transport *tr, int src, int dst, uint64_t bytes, simtime_t start,
			enum scheme s, int force_port, pdc_done_fn done, void *arg)
{
	struct pdc *p = calloc(1, sizeof(*p));
	struct host *h = &tr->hosts[src];
	struct ccc_env env;
	void **ds = &tr->dst_state[src * tr->H + dst];

	p->tr = tr;
	p->id = tr->npdcs;
	p->src = src;
	p->dst = dst;
	p->bytes = bytes;
	p->npkts = (uint32_t)((bytes + (uint64_t)tr->c.mtu_payload - 1) / (uint64_t)tr->c.mtu_payload);
	p->rec = calloc(p->npkts, sizeof(*p->rec));
	p->rtxq = calloc(p->npkts, sizeof(*p->rtxq));
	p->got = calloc(p->npkts, 1);
	p->rep = calloc(p->npkts, 1);
	p->start = start;
	p->done_cb = done;
	p->arg = arg;
	if (ccc_port_aware(s) && !*ds)
		*ds = pa_dst_state_new(tr->c.ev_space);
	env = (struct ccc_env){ &tr->c, tr->t, topo_base_rtt(tr->t), topo_port_gbps(tr->t) * 1e9 / 8,
		(double)(tr->c.mtu_payload + tr->c.hdr_bytes), p->id, src, dst,
		tr->c.seed * 1000003ull + p->id, *ds, force_port };
	p->ccc = ccc_new(s, &env);
	p->scheme = s;
	/* a PDC opened after the host detected a port down starts from that
	 * state, so it never rebinds the shared tau back onto the down port */
	if (ccc_port_aware(s))
		for (int k = 0; k < 2; k++)
			if (!h->up_det[k])
				p->ccc->ops->on_port_state(p->ccc, (uint8_t)k, false, sim_now(tr->s));
	if (tr->npdcs == tr->cap) {
		tr->cap = tr->cap ? tr->cap * 2 : 64;
		tr->pdcs = realloc(tr->pdcs, tr->cap * sizeof(*tr->pdcs));
	}
	tr->pdcs[tr->npdcs++] = p;
	if (h->n == h->cap) {
		h->cap = h->cap ? h->cap * 2 : 8;
		h->pdcs = realloc(h->pdcs, (size_t)h->cap * sizeof(*h->pdcs));
	}
	h->pdcs[h->n++] = p;
	sim_at(tr->s, start, ev_start, tr, p);
	return p;
}

void transport_host_port_state(struct transport *tr, int host, int port, bool up)
{
	struct host *h = &tr->hosts[host];

	h->up_det[port] = up;
	for (int i = 0; i < h->n; i++)
		if (ccc_port_aware(h->pdcs[i]->scheme))
			h->pdcs[i]->ccc->ops->on_port_state(h->pdcs[i]->ccc, (uint8_t)port, up, sim_now(tr->s));
	host_kick(tr, host, sim_now(tr->s));
}

void transport_test_drop_psn(struct transport *tr, uint32_t psn) { tr->test_drop_psn = psn; }
void transport_test_tap(struct transport *tr, ctrl_tap_fn fn) { tr->test_tap = fn; }

void transport_test_rx(struct transport *tr, struct pdc *p, uint32_t psn, int port, simtime_t now)
{
	struct pkt d = { 0 };

	d.type = PKT_DATA;
	d.src = (uint16_t)p->src; d.dst = (uint16_t)p->dst; d.pdc = p->id;
	d.psn = psn; d.rx_port = (int8_t)port;
	d.size = pkt_payload(p, psn) + (uint32_t)tr->c.hdr_bytes;
	rx_data(tr, p, &d, now);
}
/* deliver a NACK for a trimmed packet to the sender of p */
void transport_test_nack(struct transport *tr, struct pdc *p, uint32_t psn, bool retx, int port, simtime_t now)
{
	struct pkt *k = calloc(1, sizeof(*k));

	k->type = PKT_NACK;
	k->src = (uint16_t)p->dst; k->dst = (uint16_t)p->src; k->pdc = p->id;
	k->nack_psn = psn; k->ack_retx = retx; k->trimmed = true;
	k->ack_rx_port = (int8_t)port;
	k->size = PKT_ACK_SIZE;
	deliver(tr, p->src, 0, k, now);
}
/* deliver a per-port ACK to the sender of p */
void transport_test_ack(struct transport *tr, struct pdc *p, uint32_t cack, uint32_t psn, int port, simtime_t now)
{
	struct pkt a = { 0 };

	a.type = PKT_ACK;
	a.src = (uint16_t)p->dst; a.dst = (uint16_t)p->src; a.pdc = p->id;
	a.psn = psn; a.cack_psn = cack; a.sack_base = cack;
	a.port_ack = true; a.ack_rx_port = (int8_t)port;
	a.ack_ev = p->rec[psn].ev;
	a.size = PKT_ACK_SIZE;
	rx_ack(tr, p, &a, now);
}
bool pdc_done(const struct pdc *p) { return p->done; }
simtime_t pdc_start(const struct pdc *p) { return p->start; }
simtime_t pdc_end(const struct pdc *p) { return p->end; }
uint64_t pdc_bytes(const struct pdc *p) { return p->bytes; }
uint64_t pdc_retx(const struct pdc *p) { return p->retx; }
int pdc_src(const struct pdc *p) { return p->src; }
int pdc_dst(const struct pdc *p) { return p->dst; }
double pdc_ccc_inflight(const struct pdc *p) { return p->ccc->ops->inflight(p->ccc); }
struct ccc *pdc_ccc(struct pdc *p) { return p->ccc; }
uint32_t pdc_id(const struct pdc *p) { return p->id; }
enum scheme pdc_scheme(const struct pdc *p) { return p->scheme; }
void *transport_dst_state(struct transport *tr, int src, int dst) { return tr->dst_state[src * tr->H + dst]; }
uint64_t pdc_rcvd_bytes(const struct pdc *p) { return p->r_rcvd; }
uint64_t pdc_true_inflight(const struct pdc *p)
{
	uint64_t b = 0;

	for (uint32_t psn = p->s_cack; psn < p->next_new; psn++)
		if (p->rec[psn].state == TX_INFLIGHT)
			b += p->rec[psn].bytes;
	return b;
}
uint64_t pdc_acks_rx_port(const struct pdc *p, int port) { return p->acks_rx[port]; }
int transport_npdcs(const struct transport *tr) { return (int)tr->npdcs; }
struct pdc *transport_pdc(struct transport *tr, int i) { return tr->pdcs[i]; }
uint64_t transport_tx_bytes(const struct transport *tr, int h, int k) { return tr->hosts[h].tx_bytes[k]; }
uint64_t transport_rx_bytes(const struct transport *tr, int h, int k) { return tr->hosts[h].rx_bytes[k]; }
