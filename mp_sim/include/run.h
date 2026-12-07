/* One simulation run: build fabric, start workload and failures, sample,
 * write CSVs into cfg->out_dir. */
#ifndef MP_RUN_H
#define MP_RUN_H
#include "config.h"

struct run_result {
	int pdcs, pdcs_done, bursts, bursts_done;
	uint64_t events, drops;
	simtime_t base_rtt;
};

int mp_run(const struct sim_cfg *c, struct run_result *r);

#endif
