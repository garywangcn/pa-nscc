#include <stdlib.h>
#include "test.h"
#include "config.h"
#include "topo.h"
#include "link.h"

static struct sim_cfg small_cfg(void)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 4; c.spines = 8; c.hosts_per_pair = 4;
	return c;
}

static struct pkt mk(int src, int dst, uint16_t ev)
{
	struct pkt p = { 0 };
	p.type = PKT_DATA; p.src = src; p.dst = dst; p.ev = ev; p.size = 4200;
	return p;
}

TEST(test_route_deterministic)
{
	struct sim_cfg c = small_cfg();
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	struct pkt p = mk(0, 5, 17);
	CHECK(topo_tor_uplink(t, 0, &p) == topo_tor_uplink(t, 0, &p));
	CHECK(topo_spine_down(t, 3, &p) == topo_spine_down(t, 3, &p));
	topo_free(t); sim_free(s);
}

TEST(test_spine_two_nexthops)
{
	struct sim_cfg c = small_cfg();
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	int cnt[2] = { 0, 0 };
	for (int ev = 0; ev < 256; ev++) {
		struct pkt p = mk(0, 5, ev);	/* host 5 is in pair 1 */
		int sp = topo_tor_uplink(t, 0, &p);
		int tor = topo_spine_down(t, sp, &p);
		CHECK(tor == 2 || tor == 3);
		cnt[tor - 2]++;
	}
	CHECK(cnt[0] > 100 && cnt[1] > 100);
	topo_free(t); sim_free(s);
}

TEST(test_polarized_skews)
{
	struct sim_cfg c = small_cfg();
	c.hash_mode = HASH_POLARIZED;
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	int seen[8][2] = { { 0 } };
	for (int ev = 0; ev < 256; ev++) {
		struct pkt p = mk(0, 5, ev);
		int sp = topo_tor_uplink(t, 0, &p);
		seen[sp][topo_spine_down(t, sp, &p) - 2]++;
	}
	for (int sp = 0; sp < 8; sp++)
		CHECK(seen[sp][0] == 0 || seen[sp][1] == 0);
	topo_free(t); sim_free(s);
}

TEST(test_same_pair_local)
{
	struct sim_cfg c = small_cfg();
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	struct pkt p = mk(0, 1, 9);	/* hosts 0 and 1 share pair 0 */
	CHECK(topo_tor_local(t, 0, &p) == 1);
	CHECK(topo_tor_local(t, 1, &p) == 1);
	struct pkt q = mk(0, 5, 9);
	CHECK(topo_tor_local(t, 0, &q) == 0);
	topo_free(t); sim_free(s);
}

TEST(test_withdrawn_route_avoided)
{
	struct sim_cfg c = small_cfg();
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	topo_spine_route(t, 5, 1, false);	/* spines drop host 5 via ToR-B */
	for (int ev = 0; ev < 256; ev++) {
		struct pkt p = mk(0, 5, ev);
		int sp = topo_tor_uplink(t, 0, &p);
		CHECK(topo_spine_down(t, sp, &p) == 2);
	}
	topo_spine_route(t, 5, 0, false);
	struct pkt p = mk(0, 5, 1);
	CHECK(topo_spine_down(t, 0, &p) < 0);
	topo_free(t); sim_free(s);
}

static simtime_t arrived_at;
static int arrived_port;
static void on_deliver(void *ctx, int host, int port, struct pkt *p, simtime_t now)
{
	(void)ctx; (void)host;
	arrived_at = now; arrived_port = port;
	free(p);
}

TEST(test_serialization_exact)
{
	struct sim_cfg c = small_cfg();
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	topo_set_callbacks(t, on_deliver, NULL, NULL);
	struct pkt *p = malloc(sizeof(*p));
	*p = mk(0, 5, 3);
	arrived_at = 0;
	topo_host_send(t, 0, 0, p);
	sim_run(s, 0);
	/* 4200 B: 168 ns @200G host + 84 ns @400G up + 84 ns @400G down + 168 ns @200G, 4 hops x 500 ns */
	CHECK(arrived_at == 168000 + 84000 + 84000 + 168000 + 4 * 500000ULL);
	CHECK(arrived_port == 0 || arrived_port == 1);
	topo_free(t); sim_free(s);
}

TEST(test_base_rtt_derived)
{
	struct sim_cfg c = small_cfg();
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	/* data 504 ns + ack (64 B) ~8 ns + 8 x 500 ns propagation */
	CHECK(topo_base_rtt(t) > 4500 * PS_PER_NS && topo_base_rtt(t) < 4520 * PS_PER_NS);
	topo_free(t); sim_free(s);
}

TEST(test_skew_matches_config)
{
	struct sim_cfg c = small_cfg();
	c.rx_skew = 0.75;
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	int dsts[4] = { 5, 6, 9, 13 };
	for (int k = 0; k < 4; k++) {
		int n0 = 0;
		for (int ev = 0; ev < 256; ev++) {
			struct pkt p = mk(0, dsts[k], (uint16_t)ev);
			int sp = topo_tor_uplink(t, 0, &p);
			n0 += topo_spine_down(t, sp, &p) % 2 == 0;
		}
		CHECK(n0 > 0.69 * 256 && n0 < 0.81 * 256);
	}
	topo_free(t); sim_free(s);
}

static int delivered;
static void count_deliver(void *ctx, int host, int port, struct pkt *p, simtime_t now)
{
	(void)ctx; (void)host; (void)port; (void)now;
	delivered++;
	free(p);
}

TEST(test_gray_drop_fraction)
{
	struct sim_cfg c = small_cfg();
	c.spines = 2;
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	topo_set_callbacks(t, count_deliver, NULL, NULL);
	for (int sp = 0; sp < 2; sp++)
		for (int tor = 2; tor <= 3; tor++)
			topo_link_gray(t, sp, tor, 0.3);
	delivered = 0;
	for (int i = 0; i < 4000; i++) {
		struct pkt *p = malloc(sizeof(*p));
		*p = mk(0, 5, (uint16_t)(i % 256));
		topo_host_send(t, 0, i % 2, p);
	}
	sim_run(s, 0);
	CHECK(delivered > 0.65 * 4000 && delivered < 0.75 * 4000);
	topo_free(t); sim_free(s);
}

TEST(test_port1_delay_on_access_links)
{
	struct sim_cfg c = small_cfg();
	c.port1_delay = 2 * PS_PER_US;
	struct sim *s = sim_new();
	struct topo *t = topo_build(&c, s);
	struct sim_cfg c0 = small_cfg();
	struct sim *s0 = sim_new();
	struct topo *t0 = topo_build(&c0, s0);
	/* config_base_rtt is the longest path: four port-1 access-link crossings */
	CHECK(topo_base_rtt(t) == topo_base_rtt(t0) + 4 * c.port1_delay);
	CHECK(topo_plane_bdp(t) == topo_plane_bdp(t0));	/* switch thresholds unchanged */
	topo_free(t0); sim_free(s0);
	for (int h = 0; h < 4; h++) {
		CHECK(topo_tor_down_link(t, h, 1)->prop == c.hop_delay + c.port1_delay);
		CHECK(topo_host_link(t, h, 1)->prop == c.hop_delay + c.port1_delay);
		CHECK(topo_tor_down_link(t, h, 0)->prop == c.hop_delay);
		CHECK(topo_host_link(t, h, 0)->prop == c.hop_delay);
	}
	topo_free(t); sim_free(s);
}
