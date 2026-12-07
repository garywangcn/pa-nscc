#include <stdio.h>
#include <string.h>
#include "test.h"
#include "config.h"

TEST(test_cfg_defaults)
{
	struct sim_cfg c;
	CHECK(cfg_defaults(&c) == 0);
	CHECK(c.tor_pairs == 8 && c.spines == 8 && c.hosts_per_pair == 16);
	CHECK_NEAR(c.port_gbps, 200, 1e-9);
	CHECK(c.hop_delay == 500 * PS_PER_NS);
	CHECK(c.ev_space == 256);
	CHECK(c.mtu_payload == 4096);
	CHECK_NEAR(c.ecn_min_bdp, 0.2, 1e-9);
	CHECK_NEAR(c.ecn_max_bdp, 0.8, 1e-9);
	CHECK_NEAR(c.trim_bdp, 1.0, 1e-9);
	CHECK_NEAR(c.port_mark_frac, 0.5, 1e-9);
	CHECK_NEAR(c.other_port_max, 0.25, 1e-9);
	CHECK_NEAR(c.drift_frac, 0.25, 1e-9);
	CHECK(c.port_dead_rtts == 4);
	CHECK(c.scheme == SCH_NSCC_REPS);
}

static const char *write_tmp(const char *txt)
{
	static char path[] = "build/cfg_test.toml";
	FILE *f = fopen(path, "w");
	fputs(txt, f);
	fclose(f);
	return path;
}

TEST(test_cfg_override)
{
	struct sim_cfg c;
	char err[256];
	const char *p = write_tmp(
		"scheme = \"pa-nscc\"\n"
		"[topo]\nport_gbps = 50\nhash_mode = \"polarized\"\n"
		"[workload]\nkind = \"incast\"\nincast_senders = 6\n"
		"[[failure]]\nt_us = 100.0\nkind = \"host_link\"\nhost = 3\nport = 1\n"
		"detect_host_us = -1\nwithdraw_us = 50\n");
	CHECK(cfg_load(&c, p, err, sizeof(err)) == 0);
	CHECK(c.scheme == SCH_PA_NSCC);
	CHECK_NEAR(c.port_gbps, 50, 1e-9);
	CHECK(c.hash_mode == HASH_POLARIZED);
	CHECK(c.wl_kind == WL_INCAST && c.incast_senders == 6);
	CHECK(c.n_fail == 1);
	CHECK(c.fails[0].t == 100 * PS_PER_US);
	CHECK(c.fails[0].host == 3 && c.fails[0].port == 1);
	CHECK(c.fails[0].detect_host == SIMTIME_NEVER);
	CHECK(c.fails[0].withdraw == 50 * PS_PER_US);
	CHECK(c.tor_pairs == 8);	/* untouched default */
}

TEST(test_cfg_bad_key_errors)
{
	struct sim_cfg c;
	char err[256] = "";
	const char *p = write_tmp("[topo]\nno_such_key = 1\n");
	CHECK(cfg_load(&c, p, err, sizeof(err)) != 0);
	CHECK(strstr(err, "topo.no_such_key") != NULL);
}

TEST(test_cfg_set_kv)
{
	struct sim_cfg c;
	char err[256];
	cfg_defaults(&c);
	CHECK(cfg_set(&c, "pa.port_mark_frac", "0.6", err, sizeof(err)) == 0);
	CHECK_NEAR(c.port_mark_frac, 0.6, 1e-9);
	CHECK(cfg_set(&c, "scheme", "rocelag", err, sizeof(err)) == 0);
	CHECK(c.scheme == SCH_ROCELAG);
	CHECK(cfg_set(&c, "bogus", "1", err, sizeof(err)) != 0);
}
