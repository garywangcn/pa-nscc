/* EV pools: oblivious spraying and REPS-style path-aware spraying. */
#ifndef MP_LB_H
#define MP_LB_H
#include "sim.h"

#define EV_MAX 1024
#define RECYCLE_N 8

struct evpool {
	uint16_t n, next;
	uint16_t evs[EV_MAX];		/* shuffled order */
	simtime_t skip_until[EV_MAX];	/* indexed by EV value */
	uint16_t recycle[RECYCLE_N];
	uint8_t rec_head, rec_cnt;
	double sat_frac;		/* stop skipping when this fraction is marked */
};

typedef bool (*ev_ok_fn)(void *arg, uint16_t ev);

void evpool_init(struct evpool *p, const uint16_t *evs, uint16_t n, struct rng *r);
int evpool_next_oblivious(struct evpool *p, ev_ok_fn ok, void *arg);
int evpool_next_reps(struct evpool *p, simtime_t now, ev_ok_fn ok, void *arg);
void evpool_feedback(struct evpool *p, uint16_t ev, bool marked, simtime_t now, simtime_t rtt);
double evpool_marked_frac(const struct evpool *p, simtime_t now);
bool evpool_contains(const struct evpool *p, uint16_t ev);
void evpool_add(struct evpool *p, uint16_t ev);
void evpool_remove(struct evpool *p, uint16_t ev);

#endif
