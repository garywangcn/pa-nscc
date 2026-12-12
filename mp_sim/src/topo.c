/* Fabric: links, forwarding, routing state. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "topo.h"

struct topo {
	struct sim_cfg c;
	struct sim *s;
	int H, T, S, hpp;
	struct link *host_up;		/* [H][2]  host -> ToR */
	struct link *tor_down;		/* [T][hpp] ToR -> host */
	struct link *tor_up;		/* [T][S]  ToR -> Spine */
	struct link *spine_down;	/* [S][T]  Spine -> ToR */
	bool *tor_ok;			/* [H][2] ToR still believes host port reachable */
	uint8_t *tor_mode;		/* [H][2] fail_mode once the ToR has given up */
	bool *spine_rt;			/* [H][2] Spines hold /32 via that ToR */
	bool *tor_alive;		/* [T] */
	struct rng rng;
	deliver_fn deliver;
	port_free_fn port_free;
	void *ctx;
	simtime_t base_rtt;
	double plane_bdp;
	uint64_t drops;
};

/* ---- hashing ---- */
static uint32_t crc_table[256];
static void crc_init(void)
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i;
		for (int k = 0; k < 8; k++)
			c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
		crc_table[i] = c;
	}
}

static uint32_t hash_tuple(uint32_t seed, const struct pkt *p)
{
	uint8_t b[9] = {
		(uint8_t)(p->src >> 8), (uint8_t)p->src, (uint8_t)(p->dst >> 8), (uint8_t)p->dst,
		17, (uint8_t)(p->ev >> 8), (uint8_t)p->ev, 4793 >> 8, 4793 & 0xff
	};
	uint32_t c = ~seed;

	for (int i = 0; i < 9; i++)
		c = crc_table[(c ^ b[i]) & 0xff] ^ (c >> 8);
	/* final avalanche so low bits are well mixed */
	c ^= c >> 16; c *= 0x85ebca6bu; c ^= c >> 13; c *= 0xc2b2ae35u; c ^= c >> 16;
	return c;
}

int topo_hosts(const struct topo *t) { return t->H; }
int topo_pair_of(const struct topo *t, int host) { return host / t->hpp; }
simtime_t topo_base_rtt(const struct topo *t) { return t->base_rtt; }
double topo_plane_bdp(const struct topo *t) { return t->plane_bdp; }
double topo_port_gbps(const struct topo *t) { return t->c.port_gbps; }
uint64_t topo_drops(const struct topo *t) { return t->drops; }

int topo_tor_local(const struct topo *t, int tor, const struct pkt *p)
{
	return topo_pair_of(t, p->dst) == tor / 2;
}

int topo_tor_uplink(const struct topo *t, int tor, const struct pkt *p)
{
	(void)tor;
	return (int)(hash_tuple(t->c.seed_tor, p) % (uint32_t)t->S);
}

int topo_spine_down(const struct topo *t, int spine, const struct pkt *p)
{
	int pair = topo_pair_of(t, p->dst);
	bool a = t->spine_rt[p->dst * 2] && t->tor_alive[2 * pair];
	bool b = t->spine_rt[p->dst * 2 + 1] && t->tor_alive[2 * pair + 1];
	uint32_t h;

	(void)spine;
	if (a && b) {
		if (t->c.hash_mode == HASH_POLARIZED) {
			h = hash_tuple(t->c.seed_tor, p);	/* same function and bits */
		} else {
			h = hash_tuple(t->c.seed_spine, p);
			/* partial correlation: a skewed share of EVs reaches ToR-A */
			if (t->c.rx_skew != 0.5)
				return 2 * pair + ((double)h / 4294967296.0 < t->c.rx_skew ? 0 : 1);
		}
		return 2 * pair + (int)(h % 2);
	}
	if (a)
		return 2 * pair;
	if (b)
		return 2 * pair + 1;
	return -1;
}

/* ---- link machinery ---- */
static void link_kick(struct link *l, simtime_t now);
static void node_receive(struct topo *t, enum node_kind k, int id, int port, struct pkt *p, simtime_t now);

static void drop(struct topo *t, struct link *l, struct pkt *p)
{
	if (l)
		l->drops++;
	t->drops++;
	free(p);
}

static void ev_arrive(void *ctx, void *arg, simtime_t now)
{
	struct link *l = ctx;
	struct pkt *p = arg;

	node_receive(l->t, l->to_kind, l->to_id, l->to_port, p, now);
}

struct inflight { struct link *l; struct pkt *p; };

static void ev_tx_done(void *ctx, void *arg, simtime_t now)
{
	struct link *l = ctx;
	struct pkt *p = arg;

	l->busy = false;
	l->tx_bytes += p->size;
	if (!l->up || (l->drop_frac > 0 && rng_unif(&l->t->rng) < l->drop_frac))
		drop(l->t, l, p);		/* dead link or gray failure */
	else
		sim_at(l->t->s, now + l->prop, ev_arrive, l, p);
	link_kick(l, now);
	if (!l->busy && l->host >= 0 && l->t->port_free)
		l->t->port_free(l->t->ctx, l->host, l->hport, now);
}

static void link_kick(struct link *l, simtime_t now)
{
	struct pkt *p;

	if (l->busy)
		return;
	p = pktq_pop(&l->hiq);
	if (!p) {
		p = pktq_pop(&l->q);
		if (!p)
			return;
		l->qbytes -= p->size;
		if (p->type == PKT_DATA && !p->trimmed && link_ecn_mark(l, l->qbytes, &l->t->rng)) {
			p->ecn = true;
			l->marks++;
		}
	}
	l->busy = true;
	sim_at(l->t->s, now + link_ser_time(l, p->size), ev_tx_done, l, p);
}

static void link_enqueue(struct link *l, struct pkt *p, simtime_t now)
{
	if (p->type == PKT_DATA && !p->trimmed) {
		switch (link_admit(l, p->size)) {
		case ADM_TRIM:
			p->trimmed = true;
			p->size = PKT_TRIMMED_SIZE;
			l->trims++;
			pktq_push(&l->hiq, p);
			link_kick(l, now);
			return;
		case ADM_DROP:
			drop(l->t, l, p);
			return;
		case ADM_OK:
			break;
		}
		pktq_push(&l->q, p);
		l->qbytes += p->size;
		if (l->qbytes > l->max_qbytes)
			l->max_qbytes = l->qbytes;
	} else {
		pktq_push(&l->hiq, p);		/* control and trimmed headers */
	}
	link_kick(l, now);
}

static void tor_forward(struct topo *t, int tor, struct pkt *p, simtime_t now)
{
	if (!t->tor_alive[tor]) {
		drop(t, NULL, p);
		return;
	}
	if (topo_tor_local(t, tor, p)) {
		int port = tor % 2, idx = p->dst % t->hpp;

		if (t->tor_ok[p->dst * 2 + port]) {
			link_enqueue(&t->tor_down[tor * t->hpp + idx], p, now);
			return;
		}
		/* ToR has given up on this host port: detour or drop */
		if (t->tor_mode[p->dst * 2 + port] == FAILMODE_DROP) {
			drop(t, NULL, p);
			return;
		}
	}
	if (p->ttl == 0) {
		drop(t, NULL, p);
		return;
	}
	p->ttl--;
	link_enqueue(&t->tor_up[tor * t->S + topo_tor_uplink(t, tor, p)], p, now);
}

static void node_receive(struct topo *t, enum node_kind k, int id, int port, struct pkt *p, simtime_t now)
{
	switch (k) {
	case NODE_HOST:
		p->rx_port = (int8_t)port;
		if (t->deliver)
			t->deliver(t->ctx, id, port, p, now);
		else
			free(p);
		return;
	case NODE_TOR:
		tor_forward(t, id, p, now);
		return;
	case NODE_SPINE: {
		int tor = topo_spine_down(t, id, p);

		if (tor < 0 || p->ttl == 0) {
			drop(t, NULL, p);
			return;
		}
		p->ttl--;
		link_enqueue(&t->spine_down[id * t->T + tor], p, now);
		return;
	}
	}
}

/* ---- construction ---- */
static void init_link(struct topo *t, struct link *l, double gbps, bool sw,
		      enum node_kind to_kind, int to_id, int to_port)
{
	const struct sim_cfg *c = &t->c;

	memset(l, 0, sizeof(*l));
	l->gbps = gbps;
	l->prop = c->hop_delay;
	l->up = true;
	l->to_kind = to_kind;
	l->to_id = to_id;
	l->to_port = to_port;
	l->host = -1;
	l->t = t;
	if (sw) {
		l->ecn = true;
		l->ecn_mode = c->ecn_mode;
		l->ecn_min = (uint64_t)(c->ecn_min_bdp * t->plane_bdp);
		l->ecn_max = (uint64_t)(c->ecn_max_bdp * t->plane_bdp);
		l->ecn_step = (uint64_t)(c->ecn_step_bdp * t->plane_bdp);
		l->trim_enabled = c->trim;
		l->trim_thresh = (uint64_t)(c->trim_bdp * t->plane_bdp);
		l->buffer = (uint64_t)(c->buffer_bdp * t->plane_bdp);
	}
}

struct topo *topo_build(const struct sim_cfg *c, struct sim *s)
{
	struct topo *t = calloc(1, sizeof(*t));
	uint32_t mtu = (uint32_t)(c->mtu_payload + c->hdr_bytes);
	double up = c->uplink_gbps * c->uplinks_per_spine;
	double ser;

	crc_init();
	t->c = *c;
	t->s = s;
	t->hpp = c->hosts_per_pair;
	t->H = c->tor_pairs * c->hosts_per_pair;
	t->T = 2 * c->tor_pairs;
	t->S = c->spines;
	rng_seed(&t->rng, c->seed ^ 0x70b0);

	/* base RTT: data MTU out and 64 B ACK back over 4 hops each */
	ser = 0;
	for (int i = 0; i < 2; i++) {
		double sz = i ? PKT_ACK_SIZE : mtu;
		ser += sz * 8000.0 / c->port_gbps * 2 + sz * 8000.0 / up * 2;
	}
	/* config_base_rtt is the RTT of the longest path (UE 1.1 §3.6.13.3): with
	 * port1_delay, data and ACK each cross two port-1 access links. Switch
	 * thresholds (ECN, trim, buffer) are fabric configuration and stay those
	 * of the fabric without the extra access delay. */
	{
		simtime_t fabric = (simtime_t)(ser + 0.5) + 8 * c->hop_delay;

		if (c->base_rtt && c->port1_delay)
			fprintf(stderr, "warning: explicit base RTT does not include "
					"topo.port1_delay_us; config_base_rtt should be the "
					"longest path's RTT\n");
		t->base_rtt = c->base_rtt ? c->base_rtt : fabric + 4 * c->port1_delay;
		t->plane_bdp = c->port_gbps * 1e9 / 8.0 *
			       PS_TO_S(c->base_rtt ? c->base_rtt : fabric);
	}

	t->host_up = calloc((size_t)t->H * 2, sizeof(struct link));
	t->tor_down = calloc((size_t)t->T * t->hpp, sizeof(struct link));
	t->tor_up = calloc((size_t)t->T * t->S, sizeof(struct link));
	t->spine_down = calloc((size_t)t->S * t->T, sizeof(struct link));
	t->tor_ok = malloc((size_t)t->H * 2 * sizeof(bool));
	t->tor_mode = calloc((size_t)t->H * 2, 1);
	t->spine_rt = malloc((size_t)t->H * 2 * sizeof(bool));
	t->tor_alive = malloc((size_t)t->T * sizeof(bool));
	for (int i = 0; i < t->H * 2; i++)
		t->tor_ok[i] = t->spine_rt[i] = true;
	for (int i = 0; i < t->T; i++)
		t->tor_alive[i] = true;

	for (int h = 0; h < t->H; h++)
		for (int k = 0; k < 2; k++) {
			struct link *l = &t->host_up[h * 2 + k];
			init_link(t, l, c->port_gbps, false, NODE_TOR, 2 * topo_pair_of(t, h) + k, 0);
			if (k == 1)
				l->prop += c->port1_delay;
			l->host = h;
			l->hport = k;
		}
	for (int tor = 0; tor < t->T; tor++) {
		for (int i = 0; i < t->hpp; i++) {
			int h = (tor / 2) * t->hpp + i;
			init_link(t, &t->tor_down[tor * t->hpp + i], c->port_gbps, true, NODE_HOST, h, tor % 2);
			if (tor % 2 == 1)
				t->tor_down[tor * t->hpp + i].prop += c->port1_delay;
		}
		for (int sp = 0; sp < t->S; sp++) {
			init_link(t, &t->tor_up[tor * t->S + sp], up, true, NODE_SPINE, sp, 0);
			init_link(t, &t->spine_down[sp * t->T + tor], up, true, NODE_TOR, tor, 0);
		}
	}
	return t;
}

static void free_links(struct link *ls, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		struct pkt *p;
		while ((p = pktq_pop(&ls[i].q)))
			free(p);
		while ((p = pktq_pop(&ls[i].hiq)))
			free(p);
	}
	free(ls);
}

void topo_free(struct topo *t)
{
	if (!t)
		return;
	free_links(t->host_up, (size_t)t->H * 2);
	free_links(t->tor_down, (size_t)t->T * t->hpp);
	free_links(t->tor_up, (size_t)t->T * t->S);
	free_links(t->spine_down, (size_t)t->S * t->T);
	free(t->tor_ok);
	free(t->tor_mode);
	free(t->spine_rt);
	free(t->tor_alive);
	free(t);
}

void topo_set_callbacks(struct topo *t, deliver_fn d, port_free_fn f, void *ctx)
{
	t->deliver = d;
	t->port_free = f;
	t->ctx = ctx;
}

void topo_host_send(struct topo *t, int host, int port, struct pkt *p)
{
	if (p->ttl == 0)
		p->ttl = PKT_TTL;
	p->rx_port = -1;
	link_enqueue(&t->host_up[host * 2 + port], p, sim_now(t->s));
}

bool topo_host_port_idle(const struct topo *t, int host, int port)
{
	const struct link *l = &t->host_up[host * 2 + port];

	return !l->busy && !l->q.head && !l->hiq.head;
}

void topo_link_phys(struct topo *t, int host, int port, bool up)
{
	int tor = 2 * topo_pair_of(t, host) + port;

	t->host_up[host * 2 + port].up = up;
	t->tor_down[tor * t->hpp + host % t->hpp].up = up;
}

void topo_tor_local_route(struct topo *t, int host, int port, bool ok, enum fail_mode mode)
{
	t->tor_ok[host * 2 + port] = ok;
	t->tor_mode[host * 2 + port] = (uint8_t)mode;
}

void topo_spine_route(struct topo *t, int host, int port, bool up)
{
	t->spine_rt[host * 2 + port] = up;
}

void topo_tor_phys(struct topo *t, int tor, bool up)
{
	t->tor_alive[tor] = up;
	for (int i = 0; i < t->hpp; i++) {
		int h = (tor / 2) * t->hpp + i;
		t->host_up[h * 2 + tor % 2].up = up;
		t->tor_down[tor * t->hpp + i].up = up;
	}
}

void topo_link_gray(struct topo *t, int spine, int tor, double drop_frac)
{
	t->spine_down[spine * t->T + tor].drop_frac = drop_frac;
}

void topo_host_tx_gray(struct topo *t, int host, int port, double drop_frac)
{
	t->host_up[host * 2 + port].drop_frac = drop_frac;
}

uint64_t topo_rxq_bytes(const struct topo *t, int host, int port)
{
	int tor = 2 * topo_pair_of(t, host) + port;

	return t->tor_down[tor * t->hpp + host % t->hpp].qbytes;
}

struct link *topo_tor_down_link(struct topo *t, int host, int port)
{
	int tor = 2 * topo_pair_of(t, host) + port;

	return &t->tor_down[tor * t->hpp + host % t->hpp];
}

struct link *topo_host_link(struct topo *t, int host, int port) { return &t->host_up[host * 2 + port]; }
