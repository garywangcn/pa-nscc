/* Simulated packet. Ownership moves with the packet; the receiver frees it. */
#ifndef MP_PKT_H
#define MP_PKT_H
#include "sim.h"

enum pkt_type { PKT_DATA, PKT_ACK, PKT_NACK };

#define PKT_TRIMMED_SIZE 64
#define PKT_ACK_SIZE 64
#define PKT_TTL 8

struct pkt {
	struct pkt *next;		/* queue link */
	uint8_t type;
	uint16_t src, dst;		/* hosts */
	uint32_t pdc;			/* PDC id (global) */
	uint32_t psn;
	uint16_t ev;
	uint8_t tx_port;		/* port the sender used */
	int8_t rx_port;			/* port it arrived on (set by the fabric) */
	uint8_t ttl;
	uint32_t size;			/* bytes on the wire */
	uint32_t payload;		/* data bytes carried (before trimming) */
	bool ecn, trimmed, retx, ar, probe;
	simtime_t tx_time;
	/* ACK / NACK fields */
	uint32_t cack_psn;		/* all PSNs < cack_psn received */
	uint32_t sack_base;
	uint64_t sack_bits;		/* bit i: sack_base + i received */
	uint64_t rcvd_bytes;		/* cumulative accepted bytes */
	simtime_t service_time;
	uint16_t ack_ev;		/* EV of the triggering data packet */
	bool ack_m;			/* triggering packet was ECN-marked */
	bool ack_retx;
	int8_t ack_rx_port;		/* ingress port (2 reserved pds.flags bits) */
	bool port_ack;			/* per-port ACK: SACK bitmap = this port's packets */
	uint32_t nack_psn;
};

#endif
