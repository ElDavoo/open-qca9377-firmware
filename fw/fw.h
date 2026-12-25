/* SPDX-License-Identifier: MIT */
#ifndef FW_H
#define FW_H
#include "hw.h"
#define ALIGNED __attribute__((aligned(16)))
enum { BUF = 2048, HTC_ROOM = 1792 };

/* mbox.c */
void mbox_init(void);
void mbox_run(void);
uint32_t mbox_free(void);
uint32_t mbox_idle(void);
void htt_run(void);
extern uint32_t mbox_bundles;
uint8_t *mbox_get(uint32_t box, uint32_t *len, uint32_t *number);
enum { FRAME_BOX = 1 };
void mbox_done(uint32_t box, uint32_t number);
uint8_t *mbox_room(void);
void mbox_send(uint32_t len);

/* htc.c: services of the host's driver, each with its own endpoint */
enum { EP_CONTROL, EP_HTT, EP_WMI, EPS };
void htc_ready(void);
void htc_suspended(void);
uint32_t htc_receive(uint8_t *m, uint32_t len, uint32_t number);
uint8_t *htc_room(void);					/* where a message for the host begins */
void htc_send(uint32_t ep, uint32_t len);

/* htt.c: data packets. wmi.c: commands and events */
void htt_ready(void);
uint32_t htt_receive(uint8_t *m, uint32_t len, uint32_t number);
void htt_peer(uint32_t number, uint32_t vdev, const uint8_t *mac, uint32_t on);
void htt_deliver(uint32_t peer, const uint8_t *frame, uint32_t len, uint32_t strength, uint32_t tid, uint64_t number);
void htt_secret(uint32_t peer, uint32_t on);
void htt_sent(uint32_t id, uint32_t result);
void wmi_ready(void);
void wmi_receive(uint8_t *m, uint32_t len);

void wmi_scan_event(uint32_t event, uint32_t reason, uint32_t mhz, uint32_t request, uint32_t id, uint32_t vdev);
void wmi_management(const uint8_t *frame, uint32_t len, uint32_t channel, uint32_t snr);	/* passes a received management frame on */

/* scan.c */
void scan_start(uint32_t id, uint32_t request, uint32_t vdev, uint32_t dwell, const uint8_t *channels, uint32_t count);
void scan_stop(void);
void scan_run(void);
uint32_t scan_on(void);

/* monitor.c: always at 0x414800 */
void monitor_run(void);

/* main.c */
void note(uint32_t what, uint32_t a, uint32_t b);		/* for the lab: the last events, see `notes` */
static inline uint16_t get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void put16(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
#endif
