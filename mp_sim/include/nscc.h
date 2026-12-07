/* NSCC, implemented from the UE 1.1 §3.6.13 pseudocode.
 * Units: bytes and seconds (double). One instance = one CCC window. */
#ifndef MP_NSCC_H
#define MP_NSCC_H
#include <stdbool.h>

struct nscc_params {
	double mtu, linkspeed, bdp, max_wnd, base_rtt, target_qdelay;
	double gamma, fi, fi_scale, max_md_jump, eta, alpha;
	double qa_threshold, adjust_bytes_threshold, adjust_period_threshold;
	int qa_gate;
};

struct nscc {
	struct nscc_params p;
	double cwnd, inflight, base_rtt, max_wnd;
	double achieved_bytes, received_bytes, fi_count;
	double bytes_to_ignore, bytes_ignored, inc_bytes;
	double qa_endtime, last_adjust_time, last_dec_time, avg_delay;
	bool trigger_qa, increase_mode, have_delay;
	double inc_scale;	/* PA-NSCC coupling k_i on fair/proportional/eta; 1 = off */
	/* counters (diagnostics) */
	unsigned long n_md, n_qa, n_nack, n_loss, n_acks, n_marked, n_rtt;
	double sum_delay;
};

void nscc_params_default(struct nscc_params *p, double linkspeed_Bps, double base_rtt_s,
			 double mtu, bool trim);
void nscc_init(struct nscc *n, const struct nscc_params *p, double now);
void nscc_on_send(struct nscc *n, double bytes);
bool nscc_can_send(const struct nscc *n);
/* rtt < 0: no valid sample (retransmission ambiguity). */
void nscc_on_ack(struct nscc *n, double newly_rcvd, bool m, double rtt, double now);
void nscc_on_nack(struct nscc *n, double bytes, bool trimmed, double rtt, double now);
void nscc_on_inferred_loss(struct nscc *n, double bytes);
/* NSCC.AckRequest(): ask for an ACK when the window is (nearly) full or
 * too small to trigger coalesced ACKs. Call after nscc_on_send(). */
bool nscc_ack_request(const struct nscc *n, double ack_gen_trigger);

#endif
