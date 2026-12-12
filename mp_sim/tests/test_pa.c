#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "test.h"
#include "config.h"
#include "topo.h"
#include "transport.h"
#include "pa.h"

#define RTT (5 * PS_PER_US)

/* ---- unit-level harness: a PA CCC with a pre-filled map ---- */
struct u { struct sim_cfg c; struct ccc *cc; void *map; };

static struct u mku(enum scheme s, bool fill)
{
	struct u u;
	cfg_defaults(&u.c);
	u.c.scheme = s;
	u.map = pa_dst_state_new(u.c.ev_space);
	if (fill)
		for (int e = 0; e < 256; e++)
			pa_map_set(u.map, (uint16_t)e, (e / 2) % 2);	/* rx port pattern */
	struct ccc_env env = { &u.c, NULL, RTT, 25e9, 4200, 0, 0, 1, 7, u.map, -1 };
	u.cc = ccc_new(s, &env);
	return u;
}
/* filled map with a block size other than the default */
static struct u mku_block(enum scheme s, int block)
{
	struct u u;
	cfg_defaults(&u.c);
	u.c.scheme = s;
	u.c.block = block;
	u.map = pa_dst_state_new(u.c.ev_space);
	for (int e = 0; e < 256; e++)
		pa_map_set(u.map, (uint16_t)e, (e / 2) % 2);
	struct ccc_env env = { &u.c, NULL, RTT, 25e9, 4200, 0, 0, 1, 7, u.map, -1 };
	u.cc = ccc_new(s, &env);
	return u;
}
static void freeu(struct u *u) { u->cc->ops->free(u->cc); pa_dst_state_free(u->map); }

static uint32_t next_psn;
static int send1(struct u *u, simtime_t now, uint16_t *evo)
{
	struct send_params sp = { .new_data = true };
	if (!u->cc->ops->get_send_params(u->cc, 3, now, &sp))
		return -1;
	u->cc->ops->on_send(u->cc, next_psn++, sp.ev, sp.port, 4200, now);
	if (evo) *evo = sp.ev;
	return pa_map_get(u->map, sp.ev);
}

static void ack1(struct u *u, uint32_t psn, uint16_t ev, int rx, bool m, double rtt_s, simtime_t now)
{
	struct resolved r = { psn, ev, (uint8_t)(ev % 2), 4200, 0, false, true, false };
	struct ack_info a = { &r, 1, ev, (uint8_t)(ev % 2), m, (int8_t)rx, 4200, rtt_s };
	u->cc->ops->on_ack(u->cc, &a, now);
}


TEST(test_pa_port_congestion_shifts)
{
	struct u u = mku(SCH_PA_NSCC, true);
	uint16_t evs[64]; int rx[64];
	next_psn = 0;
	for (int i = 0; i < 64; i++) rx[i] = send1(&u, 0, &evs[i]);
	/* port 1 EVs come back marked, port 0 clean */
	for (int i = 0; i < 64; i++)
		ack1(&u, (uint32_t)i, evs[i], rx[i], rx[i] == 1, 5e-6, PS_PER_US);
	int on0 = 0;
	for (int i = 0; i < 16; i++) on0 += send1(&u, 2 * PS_PER_US, NULL) == 0;
	CHECK(on0 == 16);
	freeu(&u);
}

TEST(test_pa_md_only_on_marked_subwin)
{
	struct u u = mku(SCH_PA_NSCC, true);
	uint16_t evs[64]; int rx[64];
	next_psn = 0;
	for (int i = 0; i < 64; i++) rx[i] = send1(&u, 0, &evs[i]);
	double c0 = pa_sub_cwnd(u.cc, 0), c1 = pa_sub_cwnd(u.cc, 1);
	for (int i = 0; i < 64; i++)	/* port 1: marked and very high delay */
		ack1(&u, (uint32_t)i, evs[i], rx[i], rx[i] == 1, rx[i] == 1 ? 50e-6 : 5e-6, 20 * PS_PER_US);
	CHECK(pa_sub_cwnd(u.cc, 1) < c1 * 0.75);
	CHECK(pa_sub_cwnd(u.cc, 0) >= c0);
	freeu(&u);
}

TEST(test_pa_port_dead_detect)
{
	struct u u = mku(SCH_PA_NSCC, true);
	uint16_t evs[32]; int rx[32];
	struct pa_stats st;
	next_psn = 0;
	for (int i = 0; i < 32; i++) rx[i] = send1(&u, 0, &evs[i]);
	simtime_t t = PS_PER_US;
	for (int round = 0; round < 6; round++, t += RTT)	/* only port 0 is acknowledged */
		for (int i = 0; i < 32; i++)
			if (rx[i] == 0 && round == 0) ack1(&u, (uint32_t)i, evs[i], 0, false, 5e-6, t);
			else if (rx[i] == 0) { uint16_t e; int r = send1(&u, t, &e);
				if (r == 0) ack1(&u, next_psn - 1, e, 0, false, 5e-6, t); }
	send1(&u, t, NULL);
	pa_get_stats(u.cc, &st);
	CHECK(st.dead[1] && !st.dead[0]);
	uint64_t probes = st.probes;
	int on1 = 0;
	for (int i = 0; i < 8; i++) on1 += send1(&u, t + 2 * RTT + 1, NULL) == 1;
	pa_get_stats(u.cc, &st);
	CHECK(on1 == 1 && st.probes == probes + 1);
	freeu(&u);
}


TEST(test_pa_coupling_factor)
{
	double w[2] = { 1, 1 }, r[2] = { 1, 1 };
	CHECK_NEAR(pa_lia_k(w, r, 2, 0), 0.25, 1e-12);
	w[0] = 1; w[1] = 9;
	CHECK_NEAR(pa_lia_k(w, r, 2, 0), 0.09, 1e-12);
	CHECK_NEAR(pa_lia_k(w, r, 2, 1), 0.81, 1e-12);
}

/* ---- transport-level ---- */
static struct sim_cfg tcfg(enum scheme s)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 2; c.spines = 2; c.hosts_per_pair = 2; c.scheme = s;
	return c;
}

static int expected_rx(struct topo *t, int src, int dst, uint16_t ev)
{
	struct pkt p = { 0 };
	p.src = (uint16_t)src; p.dst = (uint16_t)dst; p.ev = ev;
	int tor = 2 * topo_pair_of(t, src) + ev % 2;
	if (topo_tor_local(t, tor, &p)) return ev % 2;
	return topo_spine_down(t, topo_tor_uplink(t, tor, &p), &p) % 2;
}

TEST(test_pa_learns_map)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	struct pdc *p = pdc_open(tr, 0, 2, 8u << 20, 0, NULL, NULL);
	sim_run(s, 0);
	CHECK(pdc_done(p));
	struct pa_stats st;
	pa_get_stats(pdc_ccc(p), &st);
	CHECK(st.sends[0] + st.sends[1] > 10 * st.unk_sends);
	CHECK(fabs(pdc_ccc_inflight(p)) < 4200);
	double gbps = (double)(8u << 20) * 8 / PS_TO_S(pdc_end(p) - pdc_start(p)) / 1e9;
	CHECK(gbps > 320);
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pa_map_matches_topology)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	struct pdc *p1 = pdc_open(tr, 0, 2, 8u << 20, 0, NULL, NULL);
	struct pdc *q = pdc_open(tr, 0, 2, 1u << 20, 200 * PS_PER_US, NULL, NULL);
	sim_run(s, 0);
	struct pa_stats st1, st;
	pa_get_stats(pdc_ccc(p1), &st1);
	pa_get_stats(pdc_ccc(q), &st);
	void *m = transport_dst_state(tr, 0, 2);
	int known = 0, wrong = 0;
	for (int e = 0; e < c.ev_space; e++) {
		int r = pa_map_get(m, (uint16_t)e);
		if (r < 0) continue;
		known++;
		wrong += r != expected_rx(t, 0, 2, (uint16_t)e);
	}
	CHECK(known > c.ev_space / 2);
	CHECK(wrong == 0);			/* every entry is the reported, true port */
	CHECK(st.unk_sends < st1.unk_sends);	/* map shared across PDCs */
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pa_subwin_inflight_zero_at_end)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	transport_test_drop_psn(tr, 9);
	struct pdc *p = pdc_open(tr, 0, 3, 4u << 20, 0, NULL, NULL);
	sim_run(s, 0);
	CHECK(pdc_done(p));
	CHECK(fabs(pa_sub_inflight(pdc_ccc(p), 0)) < 4200);
	CHECK(fabs(pa_sub_inflight(pdc_ccc(p), 1)) < 4200);
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pamap_and_oracle_deliver)
{
	enum scheme ss[2] = { SCH_PA_MAP, SCH_ORACLE };
	for (int k = 0; k < 2; k++) {
		struct sim_cfg c = tcfg(ss[k]);
		struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
		struct transport *tr = transport_new(&c, s, t);
		struct pdc *p = pdc_open(tr, 0, 2, 4u << 20, 0, NULL, NULL);
		sim_run(s, 0);
		CHECK(pdc_done(p));
		transport_free(tr); topo_free(t); sim_free(s);
	}
}

/* ---- failure-domain inference, AR policy, map aging (plan 3, task 3) ---- */

/* Send n packets, return their EVs/rx ports/tx ports. */
static void sendn(struct u *u, int n, simtime_t now, uint16_t *ev, int *rx, int *tx)
{
	for (int i = 0; i < n; i++) {
		struct send_params sp = { .new_data = true };
		CHECK(u->cc->ops->get_send_params(u->cc, 3, now, &sp));
		u->cc->ops->on_send(u->cc, next_psn++, sp.ev, sp.port, 4200, now);
		ev[i] = sp.ev; tx[i] = sp.port; rx[i] = pa_map_get(u->map, sp.ev);
	}
}

static void ack_psn1(struct u *u, uint32_t psn, uint16_t ev, int tx, int rx, simtime_t now)
{
	struct resolved r = { psn, ev, (uint8_t)tx, 4200, 0, false, true, false };
	struct ack_info a = { &r, 1, ev, (uint8_t)tx, false, (int8_t)rx, 4200, 5e-6 };
	u->cc->ops->on_ack(u->cc, &a, now);
}

/* Run rounds in which only packets satisfying keep(tx, rx) are acknowledged. */
static void rounds(struct u *u, int nr, bool (*keep)(int tx, int rx), simtime_t *t)
{
	for (int k = 0; k < nr; k++, *t += RTT) {
		uint16_t ev[16]; int rx[16], tx[16];
		uint32_t base = next_psn;
		sendn(u, 16, *t, ev, rx, tx);
		for (int i = 0; i < 16; i++)
			if (keep(tx[i], rx[i]))
				ack_psn1(u, base + (uint32_t)i, ev[i], tx[i], rx[i], *t + RTT / 2);
	}
}

static bool not_tx1(int tx, int rx) { (void)rx; return tx != 1; }
static bool not_g11(int tx, int rx) { return !(tx == 1 && rx == 1); }

TEST(test_fdi_tx_port_dead)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, not_tx1, &t);
	pa_get_stats(u.cc, &st);
	CHECK(st.tx_dead[1] && !st.tx_dead[0]);
	CHECK(!st.dead[0] && !st.dead[1]);		/* not mistaken for an rx port */
	/* after inference, new packets avoid tx port 1 (except tx probes) */
	uint16_t ev[16]; int rx[16], tx[16];
	sendn(&u, 16, t, ev, rx, tx);
	int on1 = 0;
	for (int i = 0; i < 16; i++) on1 += tx[i] == 1;
	CHECK(on1 <= 1);
	freeu(&u);
}

TEST(test_fdi_group_dead)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, not_g11, &t);
	pa_get_stats(u.cc, &st);
	CHECK(st.grp_dead[3]);				/* group (tau=1, rho=1) */
	CHECK(!st.tx_dead[1] && !st.dead[1]);
	freeu(&u);
}

TEST(test_fdi_scattered_quarantine_capped)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	next_psn = 0;
	/* time out every packet of 200 distinct EVs: quarantine must stop at the cap */
	for (int i = 0; i < 200; i++) {
		uint16_t ev[1]; int rx[1], tx[1];
		sendn(&u, 1, 0, ev, rx, tx);
		struct resolved r = { next_psn - 1, ev[0], (uint8_t)tx[0], 4200, 0, false, true, false };
		struct loss_info l = { &r, false, true, -1, false };
		u.cc->ops->on_loss(u.cc, &l, PS_PER_US);
	}
	pa_get_stats(u.cc, &st);
	CHECK(st.quarantined > 0);
	CHECK(st.quarantined <= (uint64_t)(0.25 * 256) + 1);
	freeu(&u);
}


TEST(test_aging_no_extra_ar_when_fresh)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 6, not_g11, &t);	/* any ack pattern; map stays fresh */
	pa_get_stats(u.cc, &st);
	CHECK(st.ar_unknown == 0);
	freeu(&u);
}

TEST(test_rebind_corrected_by_acks)
{
	struct u u = mku(SCH_PA_NSCC, true);
	simtime_t t = 0;
	next_psn = 0;
	u.cc->ops->on_port_state(u.cc, 1, false, 0);	/* tau=1 EVs rebound to port 0 */
	int unknown0 = 0;
	for (int e = 0; e < 256; e++) unknown0 += pa_map_get(u.map, (uint16_t)e) < 0;
	CHECK(unknown0 == 0);				/* entries are kept */
	int moved = 0, fixed = 0;
	for (int k = 0; k < 20; k++, t += RTT) {
		uint16_t ev[16]; int rx[16], tx[16];
		uint32_t base = next_psn;
		sendn(&u, 16, t, ev, rx, tx);
		for (int i = 0; i < 16; i++) {
			CHECK(tx[i] == 0);		/* only the remaining port */
			/* the new path of a rebound EV leads to the other receive port */
			int rep = ev[i] % 2 ? 1 - rx[i] : rx[i];
			if (ev[i] % 2 && rx[i] >= 0) moved++;
			ack_psn1(&u, base + (uint32_t)i, ev[i], tx[i], rep, t + RTT / 2);
			if (ev[i] % 2 && rx[i] >= 0) fixed += pa_map_get(u.map, ev[i]) == rep;
		}
	}
	CHECK(moved > 0 && fixed == moved);		/* each ACK corrects its EV */
	freeu(&u);
}

TEST(test_fdi_no_false_positive_under_incast)
{
	struct sim_cfg c;
	cfg_defaults(&c);
	c.tor_pairs = 3; c.spines = 4; c.hosts_per_pair = 4; c.scheme = SCH_PA_NSCC;
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	struct pdc *p[8];
	for (int i = 0; i < 8; i++)
		p[i] = pdc_open(tr, 4 + i, 0, 1ull << 30, 0, NULL, NULL);
	sim_run(s, 1000 * PS_PER_US);
	for (int i = 0; i < 8; i++) {
		struct pa_stats st;
		pa_get_stats(pdc_ccc(p[i]), &st);
		CHECK(st.rx_dead_events == 0 && st.tx_dead_events == 0 && st.grp_dead_events == 0);
	}
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pa_survives_tx_blackhole)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	struct pdc *p = pdc_open(tr, 0, 2, 8u << 20, 0, NULL, NULL);
	sim_run(s, 10 * PS_PER_US);
	topo_host_tx_gray(t, 0, 1, 1.0);		/* undetected tx black hole */
	sim_run(s, 3 * PS_PER_MS);
	CHECK(pdc_done(p));
	transport_free(tr); topo_free(t); sim_free(s);
}

/* C1: UE 1.1 §3.6.16.5 with trimming: a timed-out EV is avoided until routing reconverges. */
TEST(test_reps_to_retires_timed_out_ev)
{
	struct u u = mku(SCH_NSCC_REPS_TO, false);
	uint16_t ev = 0;
	next_psn = 0;
	send1(&u, 0, &ev);
	struct resolved r = { 0, ev, (uint8_t)(ev % 2), 4200, 0, false, true, false };
	struct loss_info l = { &r, false, true, -1, false };
	u.cc->ops->on_loss(u.cc, &l, 10 * RTT);
	/* trims of other EVs must not retire them */
	struct resolved r2 = { 1, (uint16_t)((ev + 1) % 256), 0, 4200, 0, false, true, false };
	struct loss_info l2 = { &r2, true, false, 0, false };
	u.cc->ops->on_loss(u.cc, &l2, 10 * RTT);
	int hit = 0, hit2 = 0;
	for (int i = 0; i < 2000; i++) {		/* 2 ms, far less than the 1 s retirement */
		struct send_params sp = { .new_data = true };
		simtime_t t = 20 * RTT + (simtime_t)i * PS_PER_US;
		if (!u.cc->ops->get_send_params(u.cc, 3, t, &sp))
			continue;
		u.cc->ops->on_send(u.cc, next_psn, sp.ev, sp.port, 4200, t);
		struct resolved ra = { next_psn++, sp.ev, sp.port, 4200, t, false, true, false };
		struct ack_info a = { &ra, 1, sp.ev, sp.port, true, 0, 4200, 5e-6 };	/* marked: no recycling, walk the space */
		u.cc->ops->on_ack(u.cc, &a, t);
		hit += sp.ev == ev;
		hit2 += sp.ev == r2.ev;
	}
	CHECK(hit == 0);
	CHECK(hit2 > 0);
	/* after the retirement expires (1 s) the EV is used again */
	int after = 0;
	for (int i = 0; i < 2000; i++) {
		struct send_params sp = { .new_data = true };
		simtime_t t = 10 * RTT + u.c.to_retire + (simtime_t)(i + 1) * PS_PER_US;
		if (!u.cc->ops->get_send_params(u.cc, 3, t, &sp))
			continue;
		u.cc->ops->on_send(u.cc, next_psn, sp.ev, sp.port, 4200, t);
		struct resolved ra = { next_psn++, sp.ev, sp.port, 4200, t, false, true, false };
		struct ack_info a = { &ra, 1, sp.ev, sp.port, true, 0, 4200, 5e-6 };
		u.cc->ops->on_ack(u.cc, &a, t);
		after += sp.ev == ev;
	}
	CHECK(after > 0);
	freeu(&u);
}

/* ---- receive-port FSM: ALIVE / DEAD / ROUTED (plan 4, task 2) ---- */

static bool only_rx0(int tx, int rx) { (void)tx; return rx == 0; }

static struct u mku_trim(enum scheme s, bool fill, bool trim)
{
	struct u u;
	cfg_defaults(&u.c);
	u.c.scheme = s;
	u.c.trim = trim;
	u.map = pa_dst_state_new(u.c.ev_space);
	if (fill)
		for (int e = 0; e < 256; e++)
			pa_map_set(u.map, (uint16_t)e, (e / 2) % 2);
	struct ccc_env env = { &u.c, NULL, RTT, 25e9, 4200, 0, 0, 1, 7, u.map, -1 };
	u.cc = ccc_new(s, &env);
	return u;
}

/* drive rx port 1 into DEAD; returns the time reached */
static simtime_t kill_rx1(struct u *u)
{
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(u, 8, only_rx0, &t);
	pa_get_stats(u->cc, &st);
	if (!(st.dead[1] && !st.dead[0]))
		fprintf(stderr, "  kill_rx1: port 1 not dead\n");
	return t;
}

/* send until a probe goes out; returns its psn and EV */
static bool next_probe_pkt(struct u *u, simtime_t t, uint32_t *psn, uint16_t *ev, int *port)
{
	for (int i = 0; i < 16; i++) {
		struct send_params sp = { .new_data = true };
		if (!u->cc->ops->get_send_params(u->cc, 3, t, &sp))
			return false;
		u->cc->ops->on_send(u->cc, next_psn++, sp.ev, sp.port, 4200, t);
		if (sp.probe) { *psn = next_psn - 1; *ev = sp.ev; *port = sp.port; return true; }
	}
	return false;
}

TEST(test_dead_exit_requires_rx_port_r)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = kill_rx1(&u) + 3 * RTT;
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));
	CHECK(pa_map_get(u.map, ev) == 1);
	ack_psn1(&u, psn, ev, port, 0, t + RTT / 2);	/* probe arrived on port 0 */
	pa_get_stats(u.cc, &st);
	CHECK(!st.dead[1] || st.routed[1]);		/* not "port 1 is back" */
	CHECK(st.routed[1]);
	freeu(&u);
}

TEST(test_dead_exits_to_alive_on_rx_port_r)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = kill_rx1(&u) + 3 * RTT;
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));
	ack_psn1(&u, psn, ev, port, 1, t + RTT / 2);	/* port 1 repaired */
	pa_get_stats(u.cc, &st);
	CHECK(!st.dead[1] && !st.routed[1]);
	freeu(&u);
}

TEST(test_rx_dead_to_routed_after_convergence)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = kill_rx1(&u) + 3 * RTT;
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));
	ack_psn1(&u, psn, ev, port, 0, t + RTT / 2);
	t += RTT;
	pa_get_stats(u.cc, &st);
	uint64_t probes = st.probes, unk = st.unk_sends;
	/* routing converged: every packet now arrives on port 0 */
	for (int k = 0; k < 20; k++, t += RTT) {
		uint16_t e[16]; int rx[16], tx[16];
		uint32_t base = next_psn;
		sendn(&u, 16, t, e, rx, tx);
		for (int i = 0; i < 16; i++)
			ack_psn1(&u, base + (uint32_t)i, e[i], tx[i], 0, t + RTT / 2);
	}
	pa_get_stats(u.cc, &st);
	CHECK(st.routed[1] && !st.dead[1]);
	CHECK(st.probes == probes);			/* no probing in ROUTED */
	CHECK(st.unk_sends - unk <= 320 / 8 + 2);	/* no learning storm */
	freeu(&u);
}

TEST(test_routed_to_alive_on_restore)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = kill_rx1(&u) + 3 * RTT;
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));
	ack_psn1(&u, psn, ev, port, 0, t + RTT / 2);
	t += RTT;
	uint16_t e[1]; int rx[1], tx[1];
	sendn(&u, 1, t, e, rx, tx);
	ack_psn1(&u, next_psn - 1, e[0], tx[0], 1, t + RTT / 2);	/* /32 re-advertised */
	pa_get_stats(u.cc, &st);
	CHECK(!st.routed[1] && !st.dead[1]);
	CHECK(pa_map_get(u.map, e[0]) == 1);
	freeu(&u);
}

TEST(test_dead_entries_not_aged)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = kill_rx1(&u) + 5 * PS_PER_MS;	/* far beyond map_ttl */
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));	/* frozen entries still probe */
	CHECK(pa_map_get(u.map, ev) == 1);
	pa_get_stats(u.cc, &st);
	CHECK(st.dead[1]);
	freeu(&u);
}

TEST(test_fdi_off_without_trim)
{
	struct u u = mku_trim(SCH_PA_NSCC, true, false);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, not_tx1, &t);
	rounds(&u, 8, only_rx0, &t);
	for (int i = 0; i < 20; i++) {
		uint16_t ev[1]; int rx[1], tx[1];
		sendn(&u, 1, t, ev, rx, tx);
		struct resolved r = { next_psn - 1, ev[0], (uint8_t)tx[0], 4200, 0, false, true, false };
		struct loss_info l = { &r, false, true, -1, false };
		u.cc->ops->on_loss(u.cc, &l, t);
	}
	pa_get_stats(u.cc, &st);
	CHECK(!st.tx_dead[1] && !st.dead[1]);
	CHECK(st.rx_dead_events == 0 && st.tx_dead_events == 0 && st.grp_dead_events == 0);
	CHECK(st.quarantined == 0);
	freeu(&u);
}

TEST(test_tx_probe_uses_dedicated_ev)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, not_tx1, &t);
	pa_get_stats(u.cc, &st);
	CHECK(st.tx_dead[1]);
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t + 3 * RTT, &psn, &ev, &port));
	CHECK(port == 1);
	CHECK(ev >= u.c.ev_space && ev % 2 == 1);	/* reserved, never used for data */
	/* the next probes rotate over several reserved EVs (not a single path) */
	uint16_t seen[4] = { ev, 0, 0, 0 };
	int distinct = 1;
	for (int k = 1; k < 4; k++) {
		CHECK(next_probe_pkt(&u, t + (3 + 3 * (simtime_t)k) * RTT, &psn, &seen[k], &port));
		CHECK(port == 1 && seen[k] >= u.c.ev_space && seen[k] % 2 == 1);
		int dup = 0;
		for (int j = 0; j < k; j++) dup |= seen[j] == seen[k];
		distinct += !dup;
	}
	CHECK(distinct >= 2);
	freeu(&u);
}

TEST(test_shared_tau_across_pdcs)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct ccc_env env = { &u.c, NULL, RTT, 25e9, 4200, 1, 0, 1, 8, u.map, -1 };
	struct ccc *c2 = ccc_new(SCH_PA_NSCC, &env);
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, not_tx1, &t);
	int on1 = 0;
	for (int i = 0; i < 16; i++) {
		struct send_params sp = { .new_data = true };
		if (!c2->ops->get_send_params(c2, 3, t, &sp)) break;
		c2->ops->on_send(c2, (uint32_t)i, sp.ev, sp.port, 4200, t);
		on1 += sp.port == 1 && !sp.probe;
	}
	CHECK(on1 == 0);				/* PDC 2 uses PDC 1's tx inference */
	c2->ops->free(c2);
	freeu(&u);
}

/* ---- deferred minors of plan 4 ---- */

TEST(test_reps_to_off_without_trim)
{
	struct u u = mku_trim(SCH_NSCC_REPS_TO, false, false);
	uint16_t ev = 0;
	next_psn = 0;
	send1(&u, 0, &ev);
	struct resolved r = { 0, ev, (uint8_t)(ev % 2), 4200, 0, false, true, false };
	struct loss_info l = { &r, false, true, -1, false };
	u.cc->ops->on_loss(u.cc, &l, 10 * RTT);
	int hit = 0;
	for (int i = 0; i < 2000; i++) {
		struct send_params sp = { .new_data = true };
		simtime_t t = 20 * RTT + (simtime_t)i * PS_PER_US;
		if (!u.cc->ops->get_send_params(u.cc, 3, t, &sp))
			continue;
		u.cc->ops->on_send(u.cc, next_psn, sp.ev, sp.port, 4200, t);
		struct resolved ra = { next_psn++, sp.ev, sp.port, 4200, t, false, true, false };
		struct ack_info a = { &ra, 1, sp.ev, sp.port, true, 0, 4200, 5e-6 };
		u.cc->ops->on_ack(u.cc, &a, t);
		hit += sp.ev == ev;
	}
	CHECK(hit > 0);		/* without trimming a timeout may be congestion: no retirement */
	freeu(&u);
}

TEST(test_tx_probe_timer_shared_across_pdcs)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct ccc_env env = { &u.c, NULL, RTT, 25e9, 4200, 1, 0, 1, 8, u.map, -1 };
	struct u u2 = u;
	struct pa_stats st;
	simtime_t t = 0;
	u2.cc = ccc_new(SCH_PA_NSCC, &env);
	next_psn = 0;
	rounds(&u, 8, not_tx1, &t);
	pa_get_stats(u2.cc, &st);
	CHECK(st.tx_dead[1]);				/* PDC 2 reports the shared state */
	uint32_t psn; uint16_t ev; int port;
	t += 3 * RTT;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port) && port == 1);
	CHECK(!next_probe_pkt(&u2, t, &psn, &ev, &port));	/* one probe per destination */
	u2.cc->ops->free(u2.cc);
	freeu(&u);
}

TEST(test_dead_pdc_routes_on_its_own_probe)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct ccc_env env = { &u.c, NULL, RTT, 25e9, 4200, 1, 0, 1, 8, u.map, -1 };
	struct u u2 = u;
	struct pa_stats st;
	u2.cc = ccc_new(SCH_PA_NSCC, &env);
	simtime_t t = kill_rx1(&u2);
	t = kill_rx1(&u);
	t += 3 * RTT;
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));
	ack_psn1(&u, psn, ev, port, 0, t + RTT / 2);	/* PDC 1: routing converged */
	pa_get_stats(u.cc, &st);
	CHECK(st.routed[1]);
	/* PDC 2 learns it from its own probe, reported on the other port */
	t += 3 * RTT;
	CHECK(next_probe_pkt(&u2, t, &psn, &ev, &port));
	ack_psn1(&u2, psn, ev, port, 0, t + RTT / 2);
	pa_get_stats(u2.cc, &st);
	CHECK(st.routed[1] && !st.dead[1]);
	u2.cc->ops->free(u2.cc);
	freeu(&u);
}

/* Only acknowledgements write ev -> rx port: no state transition clears or
 * resets entries. */
TEST(test_map_written_only_by_acks)
{
	struct u u = mku(SCH_PA_NSCC, true);
	int before[256], changed = 0;
	for (int e = 0; e < 256; e++) before[e] = pa_map_get(u.map, (uint16_t)e);
	simtime_t t = kill_rx1(&u) + 3 * RTT;
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));
	ack_psn1(&u, psn, ev, port, 0, t + RTT / 2);	/* -> ROUTED */
	u.cc->ops->on_port_state(u.cc, 1, false, t + RTT);	/* tx port 1 down: rebind */
	for (int e = 0; e < 256; e++)
		changed += e != ev && pa_map_get(u.map, (uint16_t)e) != before[e];
	CHECK(changed == 0);
	CHECK(pa_map_get(u.map, ev) == 0);		/* the reported EV, set by its ACK */
	freeu(&u);
}

/* EVs of a routed-away port are explored again, so their ACKs rewrite them */
TEST(test_routed_port_evs_are_explored)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st0, st;
	simtime_t t = kill_rx1(&u) + 3 * RTT;
	uint32_t psn; uint16_t ev; int port;
	CHECK(next_probe_pkt(&u, t, &psn, &ev, &port));
	ack_psn1(&u, psn, ev, port, 0, t + RTT / 2);
	pa_get_stats(u.cc, &st0);
	t += RTT;
	int on_r = 0;
	for (int i = 0; i < 64; i++) {
		uint16_t e[1]; int rx[1], tx[1];
		sendn(&u, 1, t, e, rx, tx);
		on_r += rx[0] == 1;			/* sent on an EV still mapped to port 1 */
		ack_psn1(&u, next_psn - 1, e[0], tx[0], 0, t + RTT / 2);
		t += RTT / 4;
	}
	pa_get_stats(u.cc, &st);
	CHECK(on_r > 0 && st.unk_sends > st0.unk_sends);
	freeu(&u);
}

/* A lost ACK of port 0 lets port 1's CACK cover port 0's packets: a packet
 * covered only by CACK and sent toward the other port gives no port
 * information, but its bytes still leave the window they were charged to. */
static void lostack_run(bool by_cack, int *moved, double *infl0)
{
	struct u u = mku(SCH_PA_NSCC, true);
	uint16_t evs[8]; uint32_t psns[8]; int n = 0;
	next_psn = 0;
	while (n < 8) {			/* 8 packets toward port 0; ack port 1's at once */
		uint16_t ev; int r = send1(&u, 0, &ev);
		if (r == 0) { psns[n] = next_psn - 1; evs[n++] = ev; }
		else if (r == 1) ack1(&u, next_psn - 1, ev, 1, false, 5e-6, PS_PER_US);
	}
	/* port 1's ACK newly covers them */
	for (int i = 0; i < 8; i++) {
		struct resolved r = { psns[i], evs[i], (uint8_t)(evs[i] % 2), 4200, 0, false, true, by_cack };
		struct ack_info a = { &r, 1, evs[i], r.tx_port, false, 1, 4200, 5e-6 };
		u.cc->ops->on_ack(u.cc, &a, 2 * PS_PER_US);
	}
	*moved = 0;
	for (int i = 0; i < 8; i++)
		*moved += pa_map_get(u.map, evs[i]) == 1;
	*infl0 = pa_sub_inflight(u.cc, 0);
	freeu(&u);
}

TEST(test_pa_lost_ack_cack_ambiguous)
{
	int moved; double infl0;
	lostack_run(true, &moved, &infl0);
	CHECK(moved == 0);		/* map unchanged by ambiguous CACK coverage */
	CHECK(infl0 < 1);		/* bytes released from port 0's window */
	lostack_run(false, &moved, &infl0);
	CHECK(moved > 0);		/* control: an explicit report does move the map */
}

/* A packet sent on an unknown EV and then lost without a port report is
 * attributed to no port, even if the EV is learned before the loss. */
TEST(test_pa_unknown_ev_loss_unattributed)
{
	struct u u = mku(SCH_PA_NSCC, false);
	uint16_t ev = 0;
	next_psn = 0;
	CHECK(send1(&u, 0, &ev) < 0);		/* map empty: EV unknown */
	double c0 = pa_sub_cwnd(u.cc, 0), c1 = pa_sub_cwnd(u.cc, 1);
	double in0 = u.cc->ops->inflight(u.cc);
	pa_map_set(u.map, ev, 1);		/* learned meanwhile (e.g. by another PDC) */
	struct resolved r = { 0, ev, (uint8_t)(ev % 2), 4200, 0, false, false, false };
	struct loss_info l = { &r, false, true, -1, false };	/* timeout */
	u.cc->ops->on_loss(u.cc, &l, 10 * RTT);
	CHECK(pa_sub_cwnd(u.cc, 0) == c0 && pa_sub_cwnd(u.cc, 1) == c1);
	CHECK(pa_marked_count(u.cc, 0) == 0 && pa_marked_count(u.cc, 1) == 0);
	CHECK(in0 > 0 && u.cc->ops->inflight(u.cc) == in0 - 4200);
	freeu(&u);
}

/* ---- per-port acknowledgements (receiver coalesces per receive port) ---- */

static const struct ccc_ops *w_real;
static struct ccc_ops w_ops;
static struct topo *w_topo;
static int w_good, w_bad, w_unknown;

static void w_ack(struct ccc *c, const struct ack_info *a, simtime_t now)
{
	for (int i = 0; i < a->n_acked; i++) {
		if (!a->acked[i].port_known) { w_unknown++; continue; }
		if (expected_rx(w_topo, 0, 2, a->acked[i].ev) == a->rx_port) w_good++; else w_bad++;
	}
	w_real->on_ack(c, a, now);
}

static struct ccc *w_factory(const struct ccc_env *env)
{
	struct ccc *c = ccc_pa_new(env->cfg->scheme, env);
	w_real = c->ops; w_ops = *c->ops; w_ops.on_ack = w_ack; c->ops = &w_ops;
	w_topo = env->topo;
	return c;
}

TEST(test_port_ack_covers_one_port)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	w_good = w_bad = w_unknown = 0;
	ccc_test_factory = w_factory;
	struct pdc *p = pdc_open(tr, 0, 2, 4u << 20, 0, NULL, NULL);
	ccc_test_factory = NULL;
	sim_run(s, 0);
	CHECK(pdc_done(p));
	double acks = (double)(pdc_acks_rx_port(p, 0) + pdc_acks_rx_port(p, 1));
	double pkts = (double)(4u << 20) / c.mtu_payload;
	CHECK(w_bad == 0);			/* every reported packet arrived on the reported port */
	CHECK(w_unknown == 0);			/* every packet is acknowledged with its port */
	/* interleaving and reordering must not break coalescing */
	CHECK(acks / pkts < 0.4);
	transport_free(tr); topo_free(t); sim_free(s);
}

TEST(test_pa_sends_blocks_per_rx_port)
{
	struct u u = mku_block(SCH_PA_NSCC, 8);
	int prev = -1, runs = 0, len = 0, maxlen = 0;
	next_psn = 0;
	for (int i = 0; i < 64; i++) {
		int r = send1(&u, 0, NULL);
		if (r < 0) continue;		/* exploration of an unknown EV */
		if (r != prev) { runs++; len = 0; prev = r; }
		if (++len > maxlen) maxlen = len;
	}
	CHECK(maxlen == u.c.block);		/* a block fills up to pa.block packets */
	CHECK(runs >= 64 / u.c.block - 1 && runs <= 64 / u.c.block + 3);	/* blocks alternate */
	freeu(&u);
}

TEST(test_ack_sets_map_directly)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	uint16_t e;
	next_psn = 0;
	int r = send1(&u, 0, &e);
	CHECK(r == 0 || r == 1);
	ack1(&u, 0, e, 1 - r, false, 5e-6, PS_PER_US);	/* routing moved this EV */
	CHECK(pa_map_get(u.map, e) == 1 - r);		/* one report is enough */
	pa_get_stats(u.cc, &st);
	CHECK(st.drifts == 1 && st.resets == 0);
	freeu(&u);
}

TEST(test_no_aging_after_idle)
{
	struct u u = mku(SCH_PA_NSCC, true);	/* map filled at t = 0 */
	struct pa_stats st;
	next_psn = 0;
	uint16_t ev[8]; int rx[8], tx[8];
	sendn(&u, 8, 5 * PS_PER_MS, ev, rx, tx);	/* after a long idle period */
	pa_get_stats(u.cc, &st);
	CHECK(st.unk_sends == 0);		/* entries stay valid */
	CHECK(st.ar_unknown == 0);
	freeu(&u);
}

/* A group with nothing sent since its last acknowledgement is never
 * silent: after a long idle period with every packet acknowledged, resuming
 * traffic declares nothing dead. */
static bool keep_all(int tx, int rx) { (void)tx; (void)rx; return true; }
static bool only_g00(int tx, int rx) { return tx == 0 && rx == 0; }

TEST(test_fdi_idle_group_not_silent)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	simtime_t t = 0;
	next_psn = 0;
	rounds(&u, 8, keep_all, &t);
	t += 1000 * RTT;			/* idle: no packets outstanding */
	rounds(&u, 8, keep_all, &t);
	pa_get_stats(u.cc, &st);
	CHECK(st.rx_dead_events == 0 && st.tx_dead_events == 0 && st.grp_dead_events == 0);
	freeu(&u);
	/* control: the same idle period with packets outstanding is detected */
	u = mku(SCH_PA_NSCC, true);
	t = 0;
	next_psn = 0;
	rounds(&u, 8, keep_all, &t);
	rounds(&u, 1, only_g00, &t);		/* the other groups now have packets outstanding */
	pa_get_stats(u.cc, &st);
	CHECK(st.rx_dead_events + st.tx_dead_events + st.grp_dead_events == 0);	/* window not over */
	t += 1000 * RTT;			/* the same idle period */
	rounds(&u, 1, only_g00, &t);
	pa_get_stats(u.cc, &st);
	CHECK(st.rx_dead_events + st.tx_dead_events + st.grp_dead_events > 0);
	freeu(&u);
}

/* An ACK and the send it clocks share a simtime: the group's silence timer
 * must still start, so a later black hole of receive port 1 is detected. */
TEST(test_fdi_ack_and_send_same_time)
{
	struct u u = mku(SCH_PA_NSCC, true);
	struct pa_stats st;
	uint16_t ev[16]; int rx[16], tx[16];
	uint32_t base = 0;
	next_psn = 0;
	simtime_t t = 0;
	for (int k = 0; k < 16; k++, t += RTT) {
		uint16_t pev[16]; int prx[16], ptx[16];
		uint32_t pbase = base;
		if (k > 0) {
			memcpy(pev, ev, sizeof(ev)); memcpy(prx, rx, sizeof(rx)); memcpy(ptx, tx, sizeof(tx));
			/* ACK the previous round at t; port 1 black-holes from round 4 */
			for (int i = 0; i < 16; i++)
				if (prx[i] == 0 || k < 4)
					ack_psn1(&u, pbase + (uint32_t)i, pev[i], ptx[i], prx[i], t);
		}
		base = next_psn;
		sendn(&u, 16, t, ev, rx, tx);	/* same simtime as the ACKs */
	}
	pa_get_stats(u.cc, &st);
	CHECK(st.dead[1] && !st.dead[0]);
	freeu(&u);
}

/* The ACK's own trigger packet is never ambiguous, even when CACK already
 * passes it: it arrived on the reported port. */
static int bc_trig, bc_other, bc_trig_psn = -1;
static void bc_ack(struct ccc *c, const struct ack_info *a, simtime_t now)
{
	for (int i = 0; i < a->n_acked; i++) {
		if ((int)a->acked[i].psn == bc_trig_psn) bc_trig += a->acked[i].by_cack;
		else bc_other += a->acked[i].by_cack;
	}
	w_real->on_ack(c, a, now);
}
static struct ccc *bc_factory(const struct ccc_env *env)
{
	struct ccc *c = ccc_pa_new(env->cfg->scheme, env);
	w_real = c->ops; w_ops = *c->ops; w_ops.on_ack = bc_ack; c->ops = &w_ops;
	return c;
}
static void swallow(const struct pkt *k) { (void)k; }

TEST(test_trigger_psn_not_ambiguous)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	transport_test_tap(tr, swallow);	/* the receiver's own ACKs never arrive */
	ccc_test_factory = bc_factory;
	struct pdc *p = pdc_open(tr, 0, 2, 4u << 20, 0, NULL, NULL);
	ccc_test_factory = NULL;
	sim_run(s, 2 * PS_PER_US);		/* some packets in flight */
	bc_trig = bc_other = 0; bc_trig_psn = 3;
	transport_test_ack(tr, p, 8, 3, 0, sim_now(s));	/* CACK 8 passes trigger 3 */
	CHECK(bc_trig == 0);			/* trigger: not ambiguous */
	CHECK(bc_other == 7);			/* 0-2 and 4-7: covered only by CACK */
	transport_free(tr); topo_free(t); sim_free(s);
}

/* A PDC opened after the host detected port 1 down must not rebind the
 * shared tau back onto port 1 when it later rebuilds tau. */
TEST(test_new_pdc_respects_down_port)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	transport_host_port_state(tr, 0, 1, false);
	struct pdc *p = pdc_open(tr, 0, 2, 4u << 20, 1000 * PS_PER_MS, NULL, NULL);
	struct ccc *cc = pdc_ccc(p);
	cc->ops->on_port_state(cc, 0, true, 0);	/* any tau rebuild */
	int on1 = 0;
	for (int i = 0; i < 64; i++) {
		struct send_params sp = { .new_data = true };
		if (!cc->ops->get_send_params(cc, 3, 0, &sp))
			continue;
		cc->ops->on_send(cc, (uint32_t)i, sp.ev, sp.port, 4200, 0);
		on1 += sp.port == 1;
	}
	CHECK(on1 == 0);
	transport_free(tr); topo_free(t); sim_free(s);
}

/* A late NACK for the original transmission, arriving after the packet was
 * retransmitted, must not mark the retransmission lost. */
TEST(test_stale_nack_ignored)
{
	struct sim_cfg c = tcfg(SCH_PA_NSCC);
	struct sim *s = sim_new(); struct topo *t = topo_build(&c, s);
	struct transport *tr = transport_new(&c, s, t);
	transport_test_tap(tr, swallow);
	struct pdc *p = pdc_open(tr, 0, 2, 4u << 20, 0, NULL, NULL);
	sim_run(s, 2 * PS_PER_US);
	transport_test_nack(tr, p, 3, false, 0, sim_now(s));	/* original trimmed */
	sim_run(s, 3 * PS_PER_US);				/* retransmission sent */
	uint64_t r1 = pdc_retx(p);
	CHECK(r1 == 1);
	transport_test_nack(tr, p, 3, false, 0, sim_now(s));	/* late duplicate for the original */
	sim_run(s, 4 * PS_PER_US);
	CHECK(pdc_retx(p) == r1);				/* ignored */
	transport_test_nack(tr, p, 3, true, 0, sim_now(s));	/* the retransmission trimmed */
	sim_run(s, 5 * PS_PER_US);
	CHECK(pdc_retx(p) == r1 + 1);
	transport_free(tr); topo_free(t); sim_free(s);
}
