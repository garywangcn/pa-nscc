#include "test.h"
#include "config.h"
#include "topo.h"
#include "transport.h"
#include "pkt.h"

static struct sim_cfg tcfg(enum scheme s)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 2; c.spines = 2; c.hosts_per_pair = 2;
	c.scheme = s;
	return c;
}

static int done_count;
static void on_done(void *a, struct pdc *p) { (void)a; (void)p; done_count++; }

struct env { struct sim *s; struct topo *t; struct transport *tr; };
static struct env mkenv(struct sim_cfg *c)
{
	struct env e;
	e.s = sim_new();
	e.t = topo_build(c, e.s);
	e.tr = transport_new(c, e.s, e.t);
	return e;
}
static void freeenv(struct env *e) { transport_free(e->tr); topo_free(e->t); sim_free(e->s); }

TEST(test_pdc_delivers_all)
{
	struct sim_cfg c = tcfg(SCH_NSCC_OBL);
	struct env e = mkenv(&c);
	done_count = 0;
	struct pdc *p = pdc_open(e.tr, 0, 2, 10u << 20, 0, on_done, NULL);
	sim_run(e.s, 0);
	CHECK(done_count == 1);
	CHECK(pdc_done(p));
	double gbps = (double)(10u << 20) * 8 / PS_TO_S(pdc_end(p) - pdc_start(p)) / 1e9;
	CHECK(gbps > 320);
	freeenv(&e);
}

TEST(test_pdc_retransmits_drop)
{
	struct sim_cfg c = tcfg(SCH_NSCC_REPS);
	struct env e = mkenv(&c);
	done_count = 0;
	transport_test_drop_psn(e.tr, 5);
	struct pdc *p = pdc_open(e.tr, 0, 2, 1u << 20, 0, on_done, NULL);
	sim_run(e.s, 0);
	CHECK(done_count == 1);
	CHECK(pdc_retx(p) >= 1);
	freeenv(&e);
}

TEST(test_pdc_inflight_zero_at_end)
{
	struct sim_cfg c = tcfg(SCH_NSCC_REPS);
	struct env e = mkenv(&c);
	transport_test_drop_psn(e.tr, 7);
	struct pdc *p = pdc_open(e.tr, 0, 3, 4u << 20, 0, on_done, NULL);
	sim_run(e.s, 0);
	CHECK(pdc_done(p));
	CHECK(fabs(pdc_ccc_inflight(p)) < 4200);
	freeenv(&e);
}

TEST(test_rocelag_single_port)
{
	struct sim_cfg c = tcfg(SCH_ROCELAG);
	struct env e = mkenv(&c);
	struct pdc *p = pdc_open(e.tr, 0, 2, 2u << 20, 0, on_done, NULL);
	sim_run(e.s, 0);
	CHECK(pdc_done(p));
	uint64_t a = transport_tx_bytes(e.tr, 0, 0), b = transport_tx_bytes(e.tr, 0, 1);
	CHECK((a == 0) != (b == 0));
	freeenv(&e);
}

TEST(test_ack_carries_rx_port)
{
	struct sim_cfg c = tcfg(SCH_NSCC_OBL);
	struct env e = mkenv(&c);
	struct pdc *p = pdc_open(e.tr, 0, 2, 1u << 20, 0, on_done, NULL);
	sim_run(e.s, 0);
	CHECK(pdc_acks_rx_port(p, 0) > 0 && pdc_acks_rx_port(p, 1) > 0);
	freeenv(&e);
}

TEST(test_two_pdcs_share_host)
{
	struct sim_cfg c = tcfg(SCH_NSCC_REPS);
	struct env e = mkenv(&c);
	done_count = 0;
	pdc_open(e.tr, 0, 2, 2u << 20, 0, on_done, NULL);
	pdc_open(e.tr, 0, 3, 2u << 20, 0, on_done, NULL);
	pdc_open(e.tr, 1, 2, 2u << 20, 0, on_done, NULL);
	sim_run(e.s, 0);
	CHECK(done_count == 3);
	freeenv(&e);
}

/* ---- per-port CACK: every acknowledgement newly covers one port only ---- */

static struct { int port; uint32_t cack, base; uint64_t bits; uint32_t psn; } tap[16];
static int ntap;
static void tapfn(const struct pkt *k)
{
	if (k->type != PKT_ACK || ntap >= 16)
		return;
	tap[ntap].port = k->ack_rx_port; tap[ntap].cack = k->cack_psn;
	tap[ntap].base = k->sack_base; tap[ntap].bits = k->sack_bits; tap[ntap].psn = k->psn;
	ntap++;
}

/* PSNs newly acknowledged by tap[i], given the CACK sent before it */
static uint64_t newly(int i, uint32_t prev_cack, uint32_t lo)
{
	uint64_t m = 0;			/* bit j: PSN lo + j */
	for (uint32_t q = prev_cack; q < tap[i].cack; q++) m |= 1ull << (q - lo);
	for (int b = 0; b < 64; b++)
		if ((tap[i].bits >> b) & 1) m |= 1ull << (tap[i].base + (uint32_t)b - lo);
	m |= 1ull << (tap[i].psn - lo);
	return m;
}

static struct env portenv(struct pdc **p)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	c.ack_every = 64;		/* only the coalescing timer flushes */
	struct env e = mkenv(&c);
	*p = pdc_open(e.tr, 0, 2, 64u * c.mtu_payload, 1000 * PS_PER_MS, on_done, NULL);	/* never starts */
	transport_test_tap(e.tr, tapfn);
	ntap = 0;
	return e;
}

TEST(test_per_port_cack_example)
{
	/* port 0 gets 100, 101, 103; port 1 gets 102 (here 0, 1, 3 and 2) */
	struct pdc *p;
	struct env e = portenv(&p);
	transport_test_rx(e.tr, p, 0, 0, 0);
	transport_test_rx(e.tr, p, 1, 0, 0);
	transport_test_rx(e.tr, p, 3, 0, 0);
	transport_test_rx(e.tr, p, 2, 1, 0);
	sim_run(e.s, 10 * PS_PER_US);	/* coalescing timers fire */
	CHECK(ntap == 2);
	CHECK(tap[0].port == 0 && tap[0].cack == 2);		/* CACK 0-1, stops at 2 (port 1) */
	CHECK(newly(0, 0, 0) == 0xb);				/* 0, 1, 3: port 0 only */
	CHECK(tap[1].port == 1 && tap[1].cack == 4);		/* CACK past 3: already reported */
	CHECK(newly(1, 2, 0) == (0x4 | 0x8));			/* 2 is new, 3 only re-covered */
	freeenv(&e);
}

TEST(test_per_port_cack_hole_filled_late)
{
	/* port 1's packet 2 arrives first, before 0 and 1 on port 0 */
	struct pdc *p;
	struct env e = portenv(&p);
	transport_test_rx(e.tr, p, 2, 1, 0);
	sim_run(e.s, 10 * PS_PER_US);
	CHECK(ntap == 1 && tap[0].port == 1 && tap[0].cack == 0);	/* selective only */
	transport_test_rx(e.tr, p, 0, 0, sim_now(e.s));
	transport_test_rx(e.tr, p, 1, 0, sim_now(e.s));
	sim_run(e.s, 20 * PS_PER_US);
	CHECK(ntap == 2 && tap[1].port == 0 && tap[1].cack == 3);	/* past 2: reported */
	freeenv(&e);
}
