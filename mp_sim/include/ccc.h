/* Congestion control context interface. Each scheme implements ccc_ops.
 * The transport owns reliability; the CCC owns windows, EVs and ports. */
#ifndef MP_CCC_H
#define MP_CCC_H
#include "sim.h"
#include "config.h"

struct topo;

struct resolved {
	uint32_t psn;
	uint16_t ev;
	uint8_t tx_port;		/* port the CCC chose (logical) */
	uint32_t bytes;			/* nominal wire bytes */
	simtime_t tx_time;
	bool retx;
	bool port_known;		/* acknowledged by a per-port ACK: arrived on ack_info.rx_port */
	bool by_cack;			/* newly covered only by CACK, not by ack_psn or SACK */
};

struct ack_info {
	const struct resolved *acked;	/* PSNs newly acknowledged by this ACK */
	int n_acked;
	uint16_t trig_ev;		/* EV of the packet that triggered the ACK */
	uint8_t trig_tx_port;
	bool m;				/* triggering packet was ECN-marked */
	int8_t rx_port;			/* ingress port reported by the ACK (2 reserved pds.flags bits) */
	double newly_rcvd;		/* delta of rcvd_bytes (NSCC ACK clock) */
	double rtt;			/* seconds; < 0 invalid */
};

struct loss_info {
	const struct resolved *r;
	bool trimmed;			/* NACK for a trimmed packet */
	bool timeout;			/* RTO; otherwise SACK-inferred */
	int8_t rx_port;			/* known for NACKs, -1 otherwise */
	bool m;
};

/* Output of GetSendParams (UE 1.1 §3.6.12). */
struct send_params {
	bool new_data;			/* input: the PDC has unsent new data */
	uint8_t port;
	uint16_t ev;
	bool ack_req;			/* ask the receiver to ACK this packet */
	bool probe;			/* dead-port probe: carry new data, not a retransmission */
};

struct ccc;
struct ccc_ops {
	/* free_mask: bit k set if port k can take a packet now. */
	bool (*get_send_params)(struct ccc *c, uint8_t free_mask, simtime_t now, struct send_params *sp);
	void (*on_send)(struct ccc *c, uint32_t psn, uint16_t ev, uint8_t port, uint32_t bytes, simtime_t now);
	void (*on_ack)(struct ccc *c, const struct ack_info *a, simtime_t now);
	void (*on_loss)(struct ccc *c, const struct loss_info *l, simtime_t now);
	void (*on_port_state)(struct ccc *c, uint8_t port, bool up, simtime_t now);
	double (*inflight)(const struct ccc *c);
	void (*free)(struct ccc *c);
};

struct ccc { const struct ccc_ops *ops; };

struct ccc_env {
	const struct sim_cfg *cfg;
	struct topo *topo;		/* ORACLE only */
	simtime_t base_rtt;
	double port_Bps;		/* one port, bytes/s */
	double mtu;			/* nominal packet bytes */
	uint32_t pdc_id;
	int src, dst;
	uint64_t seed;
	void *dst_state;		/* PA: shared per (src, dst) map */
	int force_port;			/* ROCELAG: pin to this port (-1: pdc_id %% 2) */
};

struct ccc *ccc_new(enum scheme s, const struct ccc_env *env);
/* Tests only: when set, ccc_new() uses this factory instead. */
extern struct ccc *(*ccc_test_factory)(const struct ccc_env *env);
/* Port-aware schemes see physical ports and are told about port state;
 * others see logical ports that the host remaps silently (RoCE-LAG-like). */
bool ccc_port_aware(enum scheme s);

/* Implemented in ccc_base.c and ccc_pa.c */
struct ccc *ccc_base_new(enum scheme s, const struct ccc_env *env);
const struct nscc *ccc_base_nscc(struct ccc *c);
struct ccc *ccc_pa_new(enum scheme s, const struct ccc_env *env);
void *pa_dst_state_new(int ev_space);
void pa_dst_state_free(void *st);

#endif
