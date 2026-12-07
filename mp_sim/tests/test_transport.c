#include "test.h"
#include "config.h"
#include "topo.h"
#include "transport.h"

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
