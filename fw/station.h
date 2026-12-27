/* SPDX-License-Identifier: MIT */
#ifndef STATION_H
#define STATION_H
#include <stdint.h>
/* what the host orders (wmi.c, htt.c) */
void vdev_create(uint32_t id, uint32_t type, const uint8_t *mac);
void vdev_delete(uint32_t id);
uint32_t vdev_is_ap(uint32_t id);
enum { VDEV_SLOW = 0x15, VDEV_ALL = 0x1f, VDEV_GROUP = 0x20 };		/* the host's numbers */
void vdev_rate(uint32_t id, uint32_t what, uint32_t rate);	/* for management, for all, for groups */
uint32_t station_slow(uint32_t id);
void vdev_radar(uint32_t id, uint32_t on);		/* before vdev_start: a channel where radar has to be avoided */
uint32_t vdev_start(uint32_t id, uint32_t mhz, uint32_t middle, uint32_t mode, uint32_t dbm, uint32_t gain);	/* 0: works */
void vdev_stop(uint32_t id);
void vdev_up(uint32_t id, uint32_t number, const uint8_t *bssid);
void vdev_down(uint32_t id);
void peer_create(uint32_t vdev, const uint8_t *mac);
void peer_delete(uint32_t vdev, const uint8_t *mac);
void peer_assoc(uint32_t vdev, const uint8_t *mac, uint32_t number, uint32_t flags, uint32_t most);
void peer_service(uint32_t vdev, const uint8_t *mac, uint32_t what, uint32_t value);	/* U-APSD; 0: two bits for each class, delivered and triggers; 1: at most so many times two frames, 0: all */
void peer_width(const uint8_t *mac, uint32_t width);
uint32_t peer_key(uint32_t vdev, const uint8_t *mac, uint32_t index, uint32_t group, uint32_t cipher, const uint8_t *key, uint32_t len, uint64_t received);
struct access;
void vdev_access(uint32_t id, uint32_t which, const struct access *access);
uint32_t station_send(uint32_t vdev, uint8_t *frame, uint32_t len, uint32_t tid, uint32_t plain, uint32_t check, uint32_t id, uint32_t number);	/* plain: not encrypted; check: checksum of TCP or UDP missing. The frame stays where it is, with room
						   for 8 bytes before and after it, until it is sent: then mbox_done(mbox_frames, number) and htt_sent(id). Result 1: not taken */
uint32_t station_raw(uint32_t vdev, uint8_t *frame, uint32_t len, uint32_t id, uint32_t number);	/* the same for one that goes out as it is */
enum { STATION_ROOM = 64 };			/* frames waiting to be sent: the host gets as many credits */
void station_run(void);				/* again and again: received frames */
void station_leave(void);			/* a scan takes the radio */
void station_return(void);
const uint8_t *station_mac(uint32_t vdev);
uint32_t station_traffic(void);			/* frames in both directions so far */
uint8_t *station_direct(uint32_t vdev, uint8_t *packet, uint32_t *len);	/* for another station of the same network, without the access point (TDLS): makes a frame out of a packet in Ethernet's format; needs 20 bytes in front of it */
uint32_t station_quiet(void);			/* nothing to send, nothing received */
enum { NO_LINK = ~0u };
uint32_t station_link(uint32_t *alone);		/* the vdev that is connected to an access point; whether it is the only one */
/* for ap.c */
void station_waiting(uint32_t vdev, uint8_t *map, uint32_t *group);
void station_release_group(uint32_t vdev);
uint32_t station_own(uint32_t vdev, uint8_t *frame, uint32_t len, uint8_t *busy);
uint32_t station_say(uint32_t vdev, const uint8_t *to, uint8_t *frame, uint32_t len, uint8_t *busy);	/* a frame with data of our own to the access point, for `to`; 24 bytes of room
						   for the header, and 8 more on both sides. Result 0: not taken */
void station_keep(void);			/* an empty frame: we are still there */
uint32_t station_tell(uint32_t sleeping);	/* tells the access point. Result 1: it has answered */
uint32_t station_home(void);			/* MHz, 0: none */
#endif
