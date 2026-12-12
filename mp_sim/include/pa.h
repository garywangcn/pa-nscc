/* PA-NSCC, PA-MAP and ORACLE (paper §4). */
#ifndef MP_PA_H
#define MP_PA_H
#include "ccc.h"

struct pa_stats {
	uint64_t sends[2], unk_sends, probes, resets, drifts;
	bool dead[2];			/* receive port r currently declared dead (black hole) */
	bool routed[2];			/* routing converged away from receive port r */
	uint64_t routed_events;
	simtime_t rx_dead_t;		/* time of the last rx-port dead declaration */
	bool tx_dead[2];		/* local transmit port k inferred dead */
	bool grp_dead[4];		/* group (tau, rho) = 2*tau + rho excluded */
	uint64_t rx_dead_events, tx_dead_events, grp_dead_events, quarantined;
	/* acknowledgement requests by reason */
	uint64_t ar_unknown, ar_probe, ar_periodic, ar_window;
};

/* Shared per (src, dst) EV -> receive-port map; -1 = unknown. */
int pa_map_get(void *dst_state, uint16_t ev);
void pa_map_set(void *dst_state, uint16_t ev, int rx);

void pa_get_stats(struct ccc *c, struct pa_stats *st);
double pa_sub_cwnd(struct ccc *c, int r);
double pa_sub_inflight(struct ccc *c, int r);
uint32_t pa_marked_count(struct ccc *c, int r);	/* test: marked signals in port r's window */
const struct nscc *pa_sub(struct ccc *c, int r);
/* LIA coupling factor k_i (paper §4.4). */
double pa_lia_k(const double *w, const double *rtt, int n, int i);

#endif
