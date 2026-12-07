/* Force-included when compiling cc/uet_cc_st.c: reads simulated time
 * instead of the wall clock. */
#ifndef MP_SIM_CLOCK_H
#define MP_SIM_CLOCK_H
#include <time.h>
#include <stdint.h>
extern uint64_t ref_sim_now_ps;
static inline int ref_sim_clock_gettime(struct timespec *ts)
{
	ts->tv_sec = (time_t)(ref_sim_now_ps / 1000000000000ULL);
	ts->tv_nsec = (long)((ref_sim_now_ps % 1000000000000ULL) / 1000ULL);
	return 0;
}
#define clock_gettime(clk, ts) ref_sim_clock_gettime(ts)
#endif
