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
uint32_t mbox_quiet(void);
void htt_run(void);
extern uint32_t mbox_bundles;
uint8_t *mbox_get(uint32_t box, uint32_t *len, uint32_t *number);
extern uint32_t mbox_frames;					/* the mailbox for frames, 0 or 1; the other one is for commands */
void mbox_done(uint32_t box, uint32_t number);
uint8_t *mbox_room(void);
void mbox_send(uint32_t len);
enum { JOIN_AT = 110, NUMBER_AT = 68 };					/* HTC 8, HTT 76, header of the frame 26: there the first packet of a frame with several begins */
void mbox_joinable(uint32_t who, uint32_t packet);	/* what is sent next: may be put together with another one of the same; bytes of its packet */
void mbox_hold(uint32_t on);				/* what is sent from now on waits until it is off again */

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
/* the start of the last received packet, as the hardware writes it: kind, rate; then the two SIG words of HT or VHT. For the host */
void htt_rate(const uint32_t *start);
void htt_deliver(uint32_t peer, const uint8_t *frame, uint32_t len, uint32_t strength, uint32_t tid, uint64_t number);
void htt_deliver_direct(uint32_t peer, const uint8_t *frame, uint32_t len, uint32_t strength, uint64_t number);	/* nothing is missing before it: Linux need not sort it */
void htt_position(uint32_t peer, const uint8_t *frame, uint32_t next);
void htt_secret(uint32_t peer, uint32_t on);
void htt_sent(uint32_t id, uint32_t result);
enum { HTT_REPORT = 1 << 16, HTT_SENT = 7 };			/* HTT_SENT: kind of the message "these frames were sent" */
void htt_report(uint32_t id, uint32_t result);		/* only tells the host, without a place */
void wmi_ready(void);
void wmi_receive(uint8_t *m, uint32_t len);

void wmi_scan_event(uint32_t event, uint32_t reason, uint32_t mhz, uint32_t request, uint32_t id, uint32_t vdev);
void wmi_lost(uint32_t vdev);			/* no beacons any more */
void wmi_partner_lost(uint32_t vdev, const uint8_t *mac);
void wmi_gone(const uint8_t *mac);
void wmi_channel_info(uint32_t mhz, uint32_t end, int32_t noise, uint32_t busy, uint32_t cycles);
void wmi_beacon_sent(uint32_t vdev);				/* only while a change of the channel is announced */
void wmi_pulse(uint32_t time, uint32_t strength, uint32_t mhz, uint32_t word0, uint32_t word1);	/* what may be a pulse of a radar */
void wmi_management(const uint8_t *frame, uint32_t len, uint32_t channel, uint32_t snr);	/* passes a received management frame on */

/* scan.c */
struct scan_order { uint32_t id, request, vdev, passive, active, rest, most_rest, flags, names, elements, channels; uint8_t mac[6], mask[6]; };	/* times in ms, numbers of parts */
enum { SCAN_LISTEN_ONLY = 1, SCAN_ASK_ALL = 2, SCAN_NO_REQUESTS = 0x20, SCAN_OTHER_ADDRESS = 0x1000, SCAN_OWN = 1 << 31 };	/* the last one: ours, the host does not hear of it */
void scan_start(const struct scan_order *o, const uint8_t *channels, uint32_t count, const uint8_t *names, const uint8_t *elements);
void scan_law(uint32_t at, uint32_t mhz, uint32_t flags, uint32_t dbm, uint32_t gain);		/* entry of the list of channels */
void scan_stop(void);
void scan_run(void);
uint32_t scan_send(uint32_t vdev, uint8_t *frame, uint32_t len, uint32_t *result);	/* a frame for the channel where the host wants to be for a while. 0: not now */
uint32_t scan_on(void);
uint32_t scan_away(void);			/* not on the channel of the connection now */

/* seek.c: searching again and again by itself */
struct seek_order { uint32_t vdev, flags, active, passive, fast, slow, cycles, delay, names, channels; };	/* times in ms */
enum { SEEK_LISTEN_ONLY = 1 << 8, SEEK_OTHER_ADDRESS = 1 << 10 };
void seek_start(const struct seek_order *o, const uint8_t *list, const uint8_t *channels, const uint8_t *mac, const uint8_t *mask);
void seek_stop(void);
void seek_frame(const uint8_t *frame, uint32_t len, uint32_t channel, uint32_t strength);
void seek_done(uint32_t complete);
uint32_t seek_run(void);
void wmi_found(uint32_t vdev);

/* monitor.c: always at 0x414800 */
void monitor_run(void);

/* main.c */
void note(uint32_t what, uint32_t a, uint32_t b);		/* for the lab: the last events, see `notes` */
static inline uint16_t get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void put16(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
/* rest.c */
struct rest { uint32_t n, us, dozes, ticks, wake_ticks; };
extern struct rest rest_counts;
void rest_start(void);
uint32_t rest_crash(uint32_t what);		/* gives up: the host starts us again */
void rest_watch(void);			/* the main loop is alive */
void rest(uint32_t us);			/* the processor stops, at most this long */
void doze(uint32_t us);			/* the radio too: only the timer and the host wake us */
/* keep.c: MAC and radio without power */
uint32_t keep_ready(void);
uint32_t keep_save(void);
void keep_restore(void);
void keep_on(void);
/* power.c */
enum { LONGEST_REST = 10000 };
void power_mode(uint32_t on), power_inactive(uint32_t ms), power_connected(void), power_active(void), power_frame(uint32_t group, uint32_t flags), power_service(uint32_t classes);
enum { SERVED = 0x100, SERVED_CLASS = 0x200 };			/* flag for power_frame besides those of the frame: the last one of a service period (U-APSD) */
uint32_t power_trigger(uint32_t class), power_service_class(uint32_t class);
uint32_t power_beacon(const uint8_t *f, uint32_t len, uint32_t aid), power_run(void);
void power_every(uint32_t beacons);
uint32_t power_sleeps(void);
#endif
