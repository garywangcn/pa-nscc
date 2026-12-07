/* PA-NSCC, PA-MAP and ORACLE (paper §4). */
#ifndef MP_PA_H
#define MP_PA_H
#include "ccc.h"

struct pa_stats {
	uint64_t sends[2], unk_sends, probes, resets, drifts;
	bool dead[2];
};

/* Shared per (src, dst) EV -> receive-port map; -1 = unknown. */
int pa_map_get(void *dst_state, uint16_t ev);
void pa_map_set(void *dst_state, uint16_t ev, int rx);

void pa_get_stats(struct ccc *c, struct pa_stats *st);
double pa_sub_cwnd(struct ccc *c, int r);
double pa_sub_inflight(struct ccc *c, int r);
const struct nscc *pa_sub(struct ccc *c, int r);
/* LIA coupling factor k_i (paper §4.4). */
double pa_lia_k(const double *w, const double *rtt, int n, int i);

#endif
