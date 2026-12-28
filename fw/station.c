/* SPDX-License-Identifier: MIT */
/*
 * Being connected: the host's interfaces ("vdevs"), the stations at the other end ("peers") with their keys, frames in both directions. The host does what
 * the standard calls management: it writes the frames for logging in and tells us the outcome. We send, acknowledge (the hardware), encrypt, sort out
 * repeated frames and choose the rate. Also monitor mode.
 */
#include "bluetooth.h"
#include "fw.h"
#include "radio.h"
#include "receive.h"
#include "transmit.h"
#include "keys.h"
#include "ccmp.h"
#include "station.h"
#include "ap.h"
#include "wake.h"
enum { VDEVS = 4, PEERS = 18, GROUP_KEYS = 4, NO_QOS = 16 };
enum { FILTER = 0x18021f, CLOCK = 0x1054, LENGTH = 0x3fff, CHECKSUM = 4, BAD = 1u << 30, DONE = 1u << 31 };	/* frames for us and all, control, beacons */
enum { OTHERS = 16, AP_FILTER = 0x184297, OWN = 0x18000, IS_AP = 1 << 16, SEARCHES = 0x40, GIVE_ME = 0xa4 };	/* the filter for an access point: also requests to search, and those of sleeping stations */
enum { EVERYTHING = 0x189cbf, TYPE_AP = 1, TYPE_STATION = 2, TYPE_MONITOR = 4, OVERHEARD = PEERS + 1, OVERHEARD_CCMP, CONTROL = 4 };	/* the filter too: whoever it is for, requests to search, block acknowledgements */
enum { CIPHER_NONE = 0, CIPHER_CCMP = 4 };
enum { KIND = 0x0c, MANAGEMENT = 0, DATA = 8, WITHOUT_DATA = 0x40, QOS = 0x80, BEACON = 0x80, NOTHING = 0x48, QOS_NOTHING = 0xc8, LAST = 0x10 };		/* first byte of a frame */
enum { TO_AP = 1, FROM_AP = 2, AGAIN = 8, SLEEPS = 0x10, MORE = 0x20, PROTECTED = 0x40 };							/* second byte */
struct key { uint32_t on; uint64_t sent, got[NO_QOS + 1]; struct aes aes; struct tx_record record; };		/* record: for the hardware */
uint32_t station_heard[48];			/* data frames for us by rate: 0-15 11b/g (the 4 bits of the header), 16-23 HT, 32-39 HT with 40 MHz; 24 and 40: of these in bundles, 25: short guard interval */
struct { uint32_t bad, strength; } station_bad;				/* frames with a wrong checksum; strength of all good ones */
struct { uint32_t n, strength, parts[5]; } station_beacons;		/* of our access point: how many, sum of dB over the noise */
uint32_t station_assoc[20], station_quality[2][2];		/* bundles with 20 and 40 MHz: first frame good, bad */
enum { RATES = 30, FIRST_HT = 8, FIRST_VHT = 17, NO_RATE = 0xff, SURE = 256 };
enum { FINE = 5, LEVELS = 5, LEVEL = 4, CLEARLY = 24 };
static struct vdev { struct access access[4]; uint8_t on, type, up, hears, mac[6], bssid[6]; uint16_t mhz, number, middle, mode; uint8_t dbm, gain, slow, all, group, radar; } vdevs[VDEVS];	/* rates that the host orders: management, for all, for groups */
enum { BUNDLES_NO, BUNDLES_ASKED, BUNDLES_YES, BUNDLES_REFUSED };
/*
 * Traffic classes: the 8 (16) of IEEE 802.11 in four groups with one number each. Each has its own sequence numbers and its own agreement about bundles. The driver of the host names one for every frame.
 */
enum { BEST_EFFORT, BACKGROUND, VIDEO, VOICE, CLASSES };
static const uint8_t class_of[8] = { BEST_EFFORT, BACKGROUND, BACKGROUND, BEST_EFFORT, VIDEO, VIDEO, VOICE, VOICE }, tid_of[CLASSES] = { 0, 1, 5, 6 }, rank[CLASSES] = { VOICE, VIDEO, BEST_EFFORT, BACKGROUND };
struct flow { uint8_t bundles, token; uint16_t next, window, gap, numbered; uint32_t skip, gap_at, asked, sent; uint64_t base; };
/*
 * Of the ordinary traffic class: which number comes next, which later ones are there already (bit n: n further), whether nothing is missing and Linux need not sort (htt_deliver_direct), and when Linux heard last
 * where we are. n, since: 64 in how much time; ready: fast enough. highest: packet number
 */
struct order { uint16_t next; uint8_t known, direct, n, ready; uint16_t told; uint32_t since, told_at; uint64_t ahead, highest; };
static struct peer { uint8_t on_trigger, triggers, most_at_once, serving; uint32_t served; uint8_t unheard, on, vdev, mac[6], width, most; uint8_t sleeps, back, number, group_key; struct flow flow[CLASSES]; uint16_t next, last[NO_QOS + 1], chance[RATES]; uint8_t level[FINE], with[FINE][LEVELS]; struct order order; uint32_t sent, flags, heard, silent; struct key pair, group[GROUP_KEYS]; } peers[PEERS];
enum { PEER_QOS = 2, PEER_HT = 0x1000, PEER_40 = 0x2000, PEER_LDPC = 0x10000, PEER_VHT = 0x2000000, PEER_80 = 0x4000000, PEER_MFP = 0x8000000 };			/* flags of the host */
struct { uint32_t sent, unanswered, attempts, received, to_host, repeated, undecryptable, replayed, no_peer, management, too_long, busy, hidden, shown; } station_counts;

/* microseconds spent: decrypting, handing over to the host, encrypting; frames each; most frames found waiting in the ring */
struct { uint32_t decrypt, deliver, encrypt, decrypted, delivered, encrypted, backlog, cycles; } station_times;
static uint32_t same(const uint8_t *a, const uint8_t *b) { for (uint32_t i = 0; i < 6; i++) if (a[i] != b[i]) return 0; return 1; }
static void copy(uint8_t *to, const uint8_t *from, uint32_t n) { while (n--) *to++ = *from++; }
static struct peer *peer_of(const uint8_t *mac) { for (uint32_t i = 0; i < PEERS; i++) if (peers[i].on && same(peers[i].mac, mac)) return &peers[i]; return 0; }
static void quiet(uint32_t all);
static void number(uint8_t *f, uint32_t n);
static void take(void);
static void forget(uint32_t peer);
static uint32_t tell_nothing(struct peer *p, uint32_t kind, uint32_t tid);
static void renumber(struct peer *p);
static uint32_t stale;				/* so many frames in the ring are from before the last change of a key */
#ifdef EXPERIMENT
struct { uint32_t on, rate, width; } station_force;		/* bundles only with this rate */
uint32_t station_vht = 1;
#else
enum { station_vht = 1 };
#endif
static struct vdev *home(void) { for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz) return &vdevs[i]; return 0; }
uint32_t station_home(void) { struct vdev *v = home(); return v ? v->mhz : 0; }

void vdev_create(uint32_t id, uint32_t type, const uint8_t *mac)
{
	if (id >= VDEVS) return;
	rom_memset(&vdevs[id], 0, sizeof vdevs[id]);
	vdevs[id].slow = vdevs[id].all = vdevs[id].group = NO_RATE;
	vdevs[id].on = 1; vdevs[id].type = type; copy(vdevs[id].mac, mac, 6);
}
uint32_t vdev_is_ap(uint32_t id) { return id < VDEVS && vdevs[id].on && vdevs[id].type == TYPE_AP; }
void vdev_rate(uint32_t id, uint32_t what, uint32_t rate)
{
	if (id >= VDEVS || rate > 0x47) return;				/* only 11b/g: everybody has to understand it */
	if (what == VDEV_SLOW) vdevs[id].slow = rate; else if (what == VDEV_ALL) vdevs[id].all = rate; else vdevs[id].group = rate;
}
/* The host's rates are for the band that it has just chosen. 6 Mbit/s is always right on 5 GHz; on 2.4 GHz what is for many must have one of the rates that the beacon calls basic */
static uint32_t slow_rate(const struct vdev *v, uint32_t what)
{
	uint32_t rate = what == VDEV_SLOW ? v->slow : what == VDEV_ALL ? v->all : v->group, b = station_home() < 3000;
	return rate != NO_RATE && (b || !(rate & 0x40)) ? rate : b ? RATE_1M : RATE_6M;
}
uint32_t station_slow(uint32_t id) { return slow_rate(&vdevs[id < VDEVS ? id : 0], VDEV_SLOW); }
/* how long to wait before sending, and how long at most to send at a time (microseconds; 0: no limit). which: as in the driver's command: normal, background, video, voice */
void vdev_access(uint32_t id, uint32_t which, const struct access *a) { if (id < VDEVS && which < 4) vdevs[id].access[which] = *a; }
void vdev_delete(uint32_t id) { if (id < VDEVS) { ap_down(id); vdevs[id].on = vdevs[id].mhz = 0; } }
static struct vdev *client(void) { for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz && vdevs[i].up && vdevs[i].type == TYPE_STATION) return &vdevs[i]; return 0; }
static struct vdev *vdev_of(const uint8_t *mac) { for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz && same(vdevs[i].mac, mac)) return &vdevs[i]; return 0; }
/*
 * Radar. The baseband finds pulses that are no Wi-Fi by itself (the detector of ath9k's ar9003_hw_set_radar_params) and puts a description of each into the ring like a frame: error 5, parts with a length, a kind
 * and 0xbb. The last part is the summary. The host decides which series of pulses is a radar
 */
enum { RADAR_0 = 0x19834, RADAR_1 = 0x19838, RADAR_ON = 0xe440a3d1, RADAR_OFF = 0x6440a500, RADAR_MORE = 0x1008ccff, RADAR_MORE_OFF = 0x100e1f78, RADAR_FILTER = 0x40002000, PULSE = 5, SUMMARY = 0xf8, PART = 0xbb };
struct { uint32_t pulses, dropped, unknown; } radar_counts;
void vdev_radar(uint32_t id, uint32_t on) { if (id < VDEVS) vdevs[id].radar = on; }
/* an access point must listen for radar, and before it starts the host lets a monitor listen */
static uint32_t radar_watched(void)
{
	for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz && vdevs[i].radar && (vdevs[i].type == TYPE_AP || vdevs[i].type == TYPE_MONITOR)) return 1;
	return 0;
}
static void radar_pulse(const struct rx *r)
{
	uint32_t size = r->radio_end[21] & 0xffff, at = 0;
	const uint32_t *w = (const uint32_t *)r->data;

	if (size > sizeof r->data) size = sizeof r->data;
	while (at + 12 <= size) {
		uint32_t head = w[at / 4], len = head & 0xffff;
		if (head >> 24 != PART || len & 3) break;
		if ((head >> 16 & 0xff) == SUMMARY) {
			uint32_t more = w[at / 4 + 2];			/* lowest byte: how long, in 0.8 us. The host wants microseconds */
			radar_counts.pulses++;
			if (mbox_free() < 8) { radar_counts.dropped++; return; }
			wmi_pulse(r->radio_end[16], r->radio_start[4] & 0xff, station_home(), w[at / 4 + 1], (more & ~0xffu) | ((more & 0xff) * 4 + 2) / 5);
			return;
		}
		at += 4 + len;
	}
	radar_counts.unknown++;
}
/* There is only one address in the hardware, and a mask for the bits that count. With several interfaces those in which their addresses differ do not. Result: what to receive */
static uint32_t addresses(void)
{
	struct vdev *v = client(), *any = v ? v : home();
	uint8_t mask[6] = { 255, 255, 255, 255, 255, 255 };
	uint32_t filter = FILTER, ap = 0;
	if (!any) return FILTER;
	for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz) {
		for (uint32_t k = 0; k < 6; k++) mask[k] &= ~(vdevs[i].mac[k] ^ any->mac[k]);
		if (vdevs[i].type == TYPE_MONITOR) filter |= EVERYTHING;
		if (vdevs[i].type == TYPE_AP) { filter |= AP_FILTER; ap = IS_AP; }
	}
	radio_address(any->mac, v || any->type != TYPE_AP ? any->bssid : any->mac, v || any->type != TYPE_AP ? any->number : 0, mask);
	if (radar_watched()) { filter |= RADAR_FILTER; put(RADAR_1, RADAR_MORE); put(RADAR_0, RADAR_ON); }
	else if (get(RADAR_0) & 1) { put(RADAR_0, RADAR_OFF); put(RADAR_1, RADAR_MORE_OFF); }
	put(OWN + 4, (get(OWN + 4) & ~IS_AP) | ap);				/* an access point does not take over the time of others */
	return filter;
}
static void listen(void)
{
	uint32_t filter = addresses();
	keys_start();
	receive_start(filter);
	transmit_start();
}
static void beacons_again(void) { for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz && vdevs[i].up && vdevs[i].type == TYPE_AP) ap_up(i); }
uint32_t vdev_start(uint32_t id, uint32_t mhz, uint32_t middle, uint32_t mode, uint32_t dbm, uint32_t gain)
{
	if (id >= VDEVS || !vdevs[id].on) return 1;
	struct vdev *v = &vdevs[id], *other;
	quiet(0);
	v->mhz = 0;
	if ((other = home())) {						/* the channel is in use already: only wider is possible */
		if (other->mhz != mhz) return 1;
		if (radio_mode_mhz(mode) <= radio_width) {
			v->mhz = mhz; v->middle = other->middle; v->mode = other->mode; v->dbm = other->dbm; v->gain = other->gain;
			receive_filter(addresses());
			return 0;
		}
	}
	radio_allowed(dbm, gain);
	if (!radio_tune_wide(mhz, middle, mode)) return 1;
	v->mhz = mhz; v->middle = middle; v->mode = mode; v->dbm = dbm; v->gain = gain;
	if (other) { other->middle = middle; other->mode = mode; }
	listen();
	beacons_again();
	return 0;
}
void vdev_stop(uint32_t id)
{
	if (id >= VDEVS) return;
	quiet(1);
	ap_down(id);
	vdevs[id].mhz = 0;
	if (home()) receive_filter(addresses()); else receive_stop();
}
/*
 * Monitor mode. The driver only takes a data frame from a station that it knows, so there are two that do not exist, with our address and another first byte. It clears the bit "protected" of
 * every frame; only if the station uses CCMP it sets it again and writes a new CCMP header in front of the data, from the packet number that we give it. So those go the second way.
 */
static void overhearing(uint32_t id, uint32_t on)
{
	uint8_t mac[6];
	if (vdevs[id].type != TYPE_MONITOR || vdevs[id].hears == on) return;
	vdevs[id].hears = on;
	copy(mac, vdevs[id].mac, 6);
	mac[0] ^= 0x42; htt_peer(OVERHEARD, id, mac, on);
	mac[0] ^= 0x04; htt_peer(OVERHEARD_CCMP, id, mac, on);
	if (on) htt_secret(OVERHEARD_CCMP, 1);
}
struct { uint32_t frames, control, encrypted, cut, skipped; } station_overheard;
static void overheard(const struct rx *r, uint32_t len, uint32_t strength)
{
	uint8_t *f = (uint8_t *)r->data;
	uint32_t head = 24 + ((f[1] & 3) == 3 ? 6 : 0) + 2;
	station_overheard.frames++;
	if ((r->head[0] & KIND) == CONTROL) { station_overheard.control++; f = (uint8_t *)r->head; if (len > sizeof r->head) len = sizeof r->head; }
	if (len > sizeof r->data) { station_overheard.cut++; len = sizeof r->data; }
	/* CCMP with a traffic class and key 0: the reserved byte is 0, the bit for the long header is set */
	if ((f[0] & (KIND | QOS)) == (DATA | QOS) && f[1] & PROTECTED && len > head + CCMP_HEADER && !f[head + 2] && f[head + 3] == 0x20 && ccmp_number(f + head)) {
		uint64_t pn = ccmp_number(f + head);
		station_overheard.encrypted++;
		for (uint32_t i = head; i--;) f[i + CCMP_HEADER] = f[i];
		htt_deliver(OVERHEARD_CCMP, f + CCMP_HEADER, len - CCMP_HEADER, strength, f[CCMP_HEADER + head - 2] & 0xf, pn);
	} else htt_deliver(OVERHEARD, f, len, strength, NO_QOS, 0);
}
void vdev_up(uint32_t id, uint32_t number, const uint8_t *bssid)
{
	if (id >= VDEVS) return;
	overhearing(id, 1);
	vdevs[id].up = 1; vdevs[id].number = number; copy(vdevs[id].bssid, bssid, 6);
	receive_filter(addresses());
	if (vdevs[id].type == TYPE_AP) ap_up(id); else power_connected();
}
void vdev_down(uint32_t id) { if (id < VDEVS) { vdevs[id].up = 0; overhearing(id, 0); ap_down(id); } }
const uint8_t *station_mac(uint32_t vdev) { return vdevs[vdev < VDEVS ? vdev : 0].mac; }
uint32_t station_traffic(void) { return station_counts.sent + station_counts.to_host; }
/* an empty frame with the bit "I sleep now": the access point keeps what it has for us until one without it comes */
static uint32_t asleep(uint32_t on)
{
	static uint8_t f[24] __attribute__((aligned(4)));
	struct vdev *v = client();
	struct peer *p = v ? peer_of(v->bssid) : 0;
	uint32_t ok = 0;
	if (!p) return 0;
	f[0] = NOTHING; f[1] = TO_AP | (on ? SLEEPS : 0);
	copy(f + 4, v->bssid, 6); copy(f + 10, v->mac, 6); copy(f + 16, v->bssid, 6); number(f, p->next++);
	for (uint32_t i = 0; i < 3 && !ok; i++) transmit(f, sizeof f, v->mhz < 3000 ? RATE_1M : RATE_6M, &ok);
	return 1 + ok;
}
void station_keep(void) { asleep(power_sleeps()); }
uint32_t station_tell(uint32_t sleeping) { return asleep(sleeping) == 2; }
uint32_t station_link(uint32_t *alone)
{
	struct vdev *v = client();
	*alone = 1;
	for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz && &vdevs[i] != v) *alone = 0;
	for (uint32_t i = 0; v && i < PEERS; i++) if (peers[i].on && peers[i].flags && &vdevs[peers[i].vdev] == v && !same(peers[i].mac, v->bssid)) *alone = 0;	/* the partner of a direct link does not know when we sleep */
	return v ? v - vdevs : NO_LINK;
}
void station_leave(void)
{
	quiet(0);
	for (uint32_t i = 0; i < VDEVS; i++) ap_down(i);		/* until we are back */
	if (asleep(1)) for (uint32_t from = get(CLOCK); get(CLOCK) - from < 3000;) take();	/* what was already on the way */
	receive_stop();
}
void station_return(void)
{
	struct vdev *v = home();
	if (!v) return;
	radio_allowed(v->dbm, v->gain);
	if (radio_tune_wide(v->mhz, v->middle, v->mode)) { listen(); asleep(0); beacons_again(); }
}

void peer_create(uint32_t vdev, const uint8_t *mac)
{
	for (uint32_t i = 0; i < PEERS; i++) {
		struct peer *p = &peers[i];
		if (p->on) continue;
		rom_memset(p, 0, sizeof *p);
		p->on = 1; p->vdev = vdev; copy(p->mac, mac, 6); p->heard = get(CLOCK);
		for (uint32_t t = 0; t <= NO_QOS; t++) p->last[t] = 0xffff;
		for (uint32_t r = 0; r < RATES; r++) p->chance[r] = SURE / 2;
		rom_memset(p->level, 0, sizeof p->level); rom_memset(p->with, SURE / 2, sizeof p->with);
		htt_peer(i + 1, vdev, mac, 1);
		return;
	}
}
void peer_delete(uint32_t vdev, const uint8_t *mac)
{
	struct peer *p = peer_of(mac);
	if (!p) return;
	quiet(0);						/* the hardware may be reading the key */
	forget(p - peers + 1);
	keys_set(mac, 0, 0, 0); for (uint32_t i = 0; i < GROUP_KEYS; i++) keys_set(mac, i, 1, 0);
	htt_peer(p - peers + 1, vdev, mac, 0);
	rom_memset(p, 0, sizeof *p);
}
/* most: highest MCS of VHT it can receive */
void peer_assoc(uint32_t vdev, const uint8_t *mac, uint32_t number, uint32_t flags, uint32_t most)
{
	struct peer *p = peer_of(mac);
	(void)vdev;
	if (!p) return;
	p->flags = flags; p->most = most; p->number = number; p->width = flags & PEER_80 ? WIDTH_80 : flags & PEER_40 ? WIDTH_40 : WIDTH_20;
}
void peer_width(const uint8_t *mac, uint32_t width) { struct peer *p = peer_of(mac); if (p) p->width = width; }		/* it can change that at any time */
uint32_t peer_key(uint32_t vdev, const uint8_t *mac, uint32_t index, uint32_t group, uint32_t cipher, const uint8_t *key, uint32_t len, uint64_t received)
{
	struct peer *p = peer_of(mac);
	struct key *k;
	if (!p || index >= GROUP_KEYS) return 1;
	k = group ? &p->group[index] : &p->pair;
	keys_set(mac, group ? index : 0, group, 0);
	stale = receive_waiting();
	if (!group) quiet(0);					/* the hardware may be reading the old one */
	rom_memset(k, 0, sizeof *k);
	if (cipher == CIPHER_NONE) return 0;
	if (cipher != CIPHER_CCMP || len != 16) return 1;
	aes_key(&k->aes, key);
	for (uint32_t t = 0; t <= NO_QOS; t++) k->got[t] = received;
	k->on = 1;
	k->record.kind = KEY_CCMP << 16;
	copy(k->record.to, mac, 6); if (vdev < VDEVS) copy(k->record.from, vdevs[vdev].mac, 6); copy(k->record.key, key, 16);
	keys_set(mac, group ? index : 0, group, &k->record);
	if (group) p->group_key = index;
	if (!group) { htt_secret(p - peers + 1, 1); renumber(p); p->order.known = 0; }	/* the packet numbers begin again */
	return 0;
}

/*
 * Which rate? For each one the share of attempts that were acknowledged, newer ones count more. The best rate is the one that brings most bytes in the time: slow ones are not safer
 * where others disturb, their frames are longer and get hit more often. Every 16th time starts with one attempt at another rate that could be better, to notice when things change.
 */
static const uint16_t rates[RATES] = { RATE_6M, RATE_9M, RATE_12M, RATE_18M, RATE_24M, RATE_36M, RATE_48M, RATE_54M, RATE_HT, RATE_HT | 1, RATE_HT | 2, RATE_HT | 3, RATE_HT | 4,
	RATE_HT | 5, RATE_HT | 6, RATE_HT | 7, RATE_HT | RATE_SHORT | 7, RATE_VHT, RATE_VHT | 1, RATE_VHT | 2, RATE_VHT | 3, RATE_VHT | 4, RATE_VHT | 5, RATE_VHT | 6, RATE_VHT | 7,
	RATE_VHT | RATE_SHORT | 7, RATE_VHT | 8, RATE_VHT | RATE_SHORT | 8, RATE_VHT | 9, RATE_VHT | RATE_SHORT | 9 };
static uint32_t rate_of(const struct peer *p, uint32_t r) { return rates[r] | (rates[r] & RATE_HT && p->flags & PEER_LDPC ? RATE_LDPC : 0); }
static uint32_t is_vht_peer(const struct peer *p) { return station_vht && p->flags & PEER_VHT; }
static uint32_t width_of(const struct peer *p)			/* enum WIDTH_... */
{
	uint32_t w = station_home() < 3000 ? WIDTH_20 : radio_width / 40;	/* 2.4 GHz: of what we send with 40 MHz only 7 % arrive, and the original does not do it either */
	if (p->width < w) w = p->width;
	return w > WIDTH_40 && !is_vht_peer(p) ? WIDTH_40 : w;
}
/* what 1500 bytes cost, in 1/8 us; 11g: with pause and acknowledgement, HT and VHT: as a part of a bundle. 0: does not exist */
static uint32_t cost(const struct peer *p, uint32_t r)
{
	static const uint16_t legacy[FIRST_HT] = { 2216, 1524, 1180, 832, 660, 484, 396, 368 };
	uint32_t bits = r < FIRST_HT ? 0 : bits_per_symbol(rates[r], width_of(p));
	return r < FIRST_HT ? legacy[r] * 8u : !bits ? 0 : (rates[r] & RATE_SHORT ? 357120 : 396800) / bits;
}
static uint32_t usable(const struct peer *p, uint32_t r)
{
	if (is_vht_peer(p)) return r >= FIRST_VHT && (rates[r] & 15) <= p->most && cost(p, r);
	return p->flags & PEER_HT ? r >= FIRST_HT && r < FIRST_VHT : r < FIRST_HT;
}
static uint32_t worth(const struct peer *p, uint32_t r, uint32_t chance) { return (chance + 1) * 100000 / cost(p, r); }
static uint32_t best(struct peer *p, uint32_t but)
{
	uint32_t b = is_vht_peer(p) ? FIRST_VHT : p->flags & PEER_HT ? FIRST_HT : 0, most = 0, w;
	for (uint32_t r = 0; r < RATES; r++) if (usable(p, r) && r != but && (w = worth(p, r, p->chance[r])) > most) { most = w; b = r; }
	return b;
}
static uint32_t another(struct peer *p, uint32_t than)			/* one that would be better if everything arrived */
{
	uint32_t now = worth(p, than, p->chance[than]);
	for (uint32_t i = 1; i < RATES; i++) {
		uint32_t r = (p->sent / 16 + p->sent / 1024 + i) % RATES;
		if (usable(p, r) && r != than && worth(p, r, SURE) > now) return r;
	}
	return than;
}
/* the longer something is on its way, the slower */
static uint32_t slower(struct peer *p, uint32_t r, uint32_t steps) { while (steps-- && r && usable(p, r - 1)) r--; return r; }
/* n frames were sent, so many arrived */
static void learn(struct peer *p, uint32_t rate, uint32_t ok, uint32_t n)
{
	int32_t now = p->chance[rate], share = SURE * ok / n;
	now += (share - now) / (n > 3 ? 4 : 8) + (share > now) - (share < now);
	p->chance[rate] = now < 0 ? 0 : now;
}
/*
 * How strong? The output stage distorts at high power, and the finer the steps of a rate the sooner that matters: on channel 36 nothing arrives of MCS7 with the 13 dBm of the board data, and 95 % with
 * 9; on channel 100 it needs all of them. The board data do not tell, so it is learned like the rate, for each kind of modulation from MCS5 on: what arrives with 0, 2, 4, 6, 8 dB less.
 */
static uint32_t fine(uint32_t r)			/* MCS5-9: 0-4; the fast ones of 11a are like MCS5 and 6. Others do not care */
{
	uint32_t m = r < FIRST_HT ? r - 1 : rates[r] & (r < FIRST_VHT ? 7 : 15);
	return r < RATES && m >= 5 && m < 5 + FINE ? m - 5 : FINE;
}
static uint32_t level_of(const struct peer *p, uint32_t r) { uint32_t f = fine(r); return f < FINE ? p->level[f] : 0; }
static uint32_t another_level(const struct peer *p, uint32_t r) { return fine(r) < FINE ? (level_of(p, r) + 1 + p->sent / 64 % (LEVELS - 1)) % LEVELS : 0; }
static void learn_with(struct peer *p, uint32_t rate, uint32_t level, uint32_t ok, uint32_t n)
{
	uint32_t f = fine(rate), b = 0;
	if (f == FINE) { learn(p, rate, ok, n); return; }
	int32_t now = p->with[f][level], share = (SURE - 1) * ok / n;
	now += (share - now) / (n > 3 ? 4 : 8) + (share > now) - (share < now);
	p->with[f][level] = now < 0 ? 0 : now > SURE - 1 ? SURE - 1 : now;
	if (level == p->level[f]) learn(p, rate, ok, n);
	for (uint32_t l = 1; l < LEVELS; l++) if (p->with[f][l] > p->with[f][b]) b = l;
	if (p->with[f][b] <= p->with[f][p->level[f]] + CLEARLY) return;
	p->level[f] = b;
	if (b == level && p->chance[rate] < p->with[f][b]) p->chance[rate] = p->with[f][b];
}

/*
 * Linux leaves the checksums of TCP and UDP to us: the field already holds the sum over the addresses, the sum over the rest is missing. p: behind the header of the
 * frame (LLC/SNAP, type, then IPv4 or IPv6)
 */
static void checksum(uint8_t *p, uint32_t len)
{
	uint32_t at, kind, sum = 0, end;
	if (len < 8 + 20) return;
	if (p[6] == 0x08 && p[7] == 0x00) { at = 8 + (p[8] & 0xf) * 4; kind = p[8 + 9]; end = 8 + (p[8 + 2] << 8 | p[8 + 3]); }
	else if (p[6] == 0x86 && p[7] == 0xdd) { at = 8 + 40; kind = p[8 + 6]; end = at + (p[8 + 4] << 8 | p[8 + 5]); }
	else return;
	if (end > len) end = len;
	uint32_t field = at + (kind == 6 ? 16 : 6);
	if ((kind != 6 && kind != 17) || field + 2 > end) return;
	for (uint32_t i = at; i + 1 < end; i += 2) sum += p[i] << 8 | p[i + 1];
	if ((end - at) & 1) sum += p[end - 1] << 8;
	sum = (sum & 0xffff) + (sum >> 16); sum = ~((sum & 0xffff) + (sum >> 16)) & 0xffff;
	if (!sum && kind == 17) sum = 0xffff;
	p[field] = sum >> 8; p[field + 1] = sum;
}
/*
 * Frames on their way. One, or a bundle, is with the hardware. What does not arrive comes again up to ROUNDS times: what disturbs is often over a few milliseconds later. The host gets
 * to know the end of each with its number. Bundles only after the access point agreed (IEEE 802.11, 10.25: block acknowledgement); it then says for each frame whether it arrived.
 */
enum { HELD = 24, WAITING = STATION_ROOM + 2 + HELD + 4, ROUNDS = 6, BUNDLE_ROUNDS = 20, LONGEST = 1640, OURS = 0xffff, LONGEST_TIME = TX_LONGEST, LONGEST_SHARED = 1500, MOST_BYTES_HT = 65535, ANSWER_TIME = 100000, ASK_AGAIN = 2000000, DOZE = 3000000 };
static struct waiting { uint8_t *frame, *flag; uint32_t id, order; uint64_t packet; uint16_t len, number, a, b; uint8_t vdev, peer, data, rounds, secret, done, urgent, group, class, ends, power[2]; } waiting[WAITING];
/*
 * Frames for stations that sleep, and those for everybody if one of them does, are copied to here, so that the others do not have to wait. The host gets its place back at once. `order` is the
 * order in which they came; the numbers in the frames follow it.
 */
static struct held { uint32_t used, since; struct waiting w; uint8_t room[LONGEST + 24]; } held[HELD] ALIGNED;
static uint32_t orders;
struct { uint32_t held, full, released, polled, group, kicked, old; } hold_counts;
static uint32_t first, count, flying, flight_n;			/* flying: attempts at the first rate */
static uint8_t flight[TX_MOST];
struct { uint32_t bundles, frames, arrived, silent, asked, agreed, refused, dropped, skipped; } bundle_counts;
static struct waiting *behind(uint32_t i) { return &waiting[(first + i) % WAITING]; }

static uint32_t room(void) { return count < STATION_ROOM + 1; }		/* the rest is for frames of our own and for those that were held */
static struct waiting *enqueue(uint32_t vdev, struct peer *p, uint8_t *frame, uint32_t len, uint32_t id, uint32_t number)
{
	struct waiting *w = behind(count);
	rom_memset(w, 0, sizeof *w);
	w->order = ++orders; w->group = frame[4] & 1;
	w->frame = frame; w->len = len; w->id = id; w->number = number; w->vdev = vdev; w->data = (frame[0] & KIND) == DATA; w->peer = p ? p - peers + 1 : 0;
	return w;
}
static void number(uint8_t *f, uint32_t n) { f[22] = n << 4 | (f[22] & 0xf); f[23] = n >> 4; }
/* "May I send you bundles?" Behind it nothing is sent to this station until the answer or ANSWER_TIME */
static void ask(struct peer *p, uint32_t class)
{
	static struct { uint8_t busy, room[3], f[52]; } request ALIGNED;
	struct flow *l = &p->flow[class];
	uint8_t *f = request.f;
	struct vdev *v = &vdevs[p->vdev];
	uint8_t *b = f + 24;
	uint32_t len = 33;
	if (request.busy || !room()) return;
	rom_memset(f, 0, sizeof request.f);
	f[0] = 0xd0; copy(f + 4, p->mac, 6); copy(f + 10, v->mac, 6); copy(f + 16, v->bssid, 6); number(f, p->next++);
	if (p->flags & PEER_MFP) b += CCMP_HEADER;
	b[0] = 3; b[1] = 0; b[2] = ++l->token;				/* block acknowledgement, request */
	b[3] = 2 | tid_of[class] << 2; b[4] = 64 >> 2;			/* at once, 64 frames; no time limit */
	b[7] = l->next << 4; b[8] = l->next >> 4;		/* from this number on */
	if (p->flags & PEER_MFP) { ccmp_encrypt(&p->pair.aes, f, 24, 9, ++p->pair.sent, 0); len += CCMP_HEADER + CCMP_MIC; }
	struct waiting *w = enqueue(p->vdev, p, f, len, 0, OURS);
	w->flag = &request.busy; w->class = VOICE; count++; request.busy = 1;
	l->bundles = BUNDLES_ASKED; l->asked = get(CLOCK); bundle_counts.asked++;
}
/* the answer or the end; 1: was meant for us, not for Linux, which looks after the bundles in the other direction */
static uint32_t bundles_action(struct peer *p, const uint8_t *f, uint32_t len)
{
	const uint8_t *b = f + 24;
	uint32_t hidden = f[1] & PROTECTED;
	if (!p || f[0] != 0xd0 || !hidden != !(p->flags & PEER_MFP && p->pair.on)) return 0;		/* with protected management frames nobody else may say this */
	if (hidden) { b += CCMP_HEADER; len -= CCMP_HEADER + CCMP_MIC; }
	if (len < 24 + 6 || b[0] != 3) return 0;
	if (b[1] == 1 && len >= 24 + 9) {
		struct flow *l = &p->flow[class_of[b[5] >> 2 & 7]];
		if (l->bundles != BUNDLES_ASKED || b[2] != l->token) return 1;
		l->window = b[6] << 2 | b[5] >> 6;
		if (b[3] | b[4]) { l->bundles = BUNDLES_REFUSED; bundle_counts.refused++; }
		else { l->bundles = BUNDLES_YES; bundle_counts.agreed++; if (!l->window || l->window > 64) l->window = 64; }
		return 1;
	}
	if (b[1] == 2 && !(b[3] & 8)) { struct flow *l = &p->flow[class_of[b[3] >> 4 & 7]]; if (l->bundles == BUNDLES_YES) l->bundles = BUNDLES_NO; return 1; }
	return 0;
}
/*
 * In a bundle the hardware counts the packet number for the encryption up with the sequence number. So both have to go together for each class: with one number for all classes, a frame of
 * another class in between moved them apart, and when a frame was repeated the access point took the next ones for a replay and threw them away. Each class takes blocks of 4096 packet
 * numbers, one for each turn of the sequence number; no number is ever used twice with a key.
 */
static uint64_t packet_number(struct peer *p, struct flow *l, uint32_t sequence)
{
	if (!l->base || sequence < l->numbered) { l->base = (p->pair.sent | 0xfff) + 1; p->pair.sent = l->base + 0xfff; }
	l->numbered = sequence;
	return l->base + sequence;
}
uint32_t station_send(uint32_t vdev, uint8_t *frame, uint32_t len, uint32_t tid, uint32_t plain, uint32_t check, uint32_t id, uint32_t box)
{
	static uint16_t others;				/* sequence numbers of frames to stations we do not know */
	struct waiting *w;
	struct peer *p = peer_of(frame + 4);
	uint32_t data = (frame[0] & KIND) == DATA, head = 24, secret, class = tid < 8 ? class_of[tid] : BEST_EFFORT;
	if (vdev >= VDEVS || !vdevs[vdev].on || !vdevs[vdev].mhz || len < head || len > LONGEST || !room()) return 1;
	if (frame[4] & 1 && vdevs[vdev].type == TYPE_AP) p = peer_of(vdevs[vdev].mac);	/* it has the keys for everybody */
	if (data && check) checksum(frame + head, len - head);
	const struct key *k = !p ? 0 : frame[4] & 1 ? &p->group[p->group_key] : &p->pair;
	secret = data && k && k->on && !plain;
	if (secret && !(frame[4] & 1) && p->flags & PEER_QOS) {				/* the hardware encrypts. These have their own sequence numbers, without gaps */
		struct flow *l = &p->flow[class];
		if (l->bundles == BUNDLES_NO && class != VOICE && p->flags & PEER_HT && ++l->sent > 16 && (l->token < 3 || get(CLOCK) - l->asked > ASK_AGAIN)) ask(p, class);	/* voice is little and does not wait for others */
		number(frame, l->next++);
		frame[1] |= PROTECTED;
		w = enqueue(vdev, p, frame, len, id, box);
		w->secret = 1; w->packet = packet_number(p, l, frame[22] >> 4 | frame[23] << 4);
	} else {
		number(frame, p ? p->next++ : others++);
		if (secret) {
			frame -= CCMP_HEADER;				/* the header moves to make room */
			for (uint32_t i = 0; i < head; i++) frame[i] = frame[i + CCMP_HEADER];
			uint32_t from = get(CLOCK);
			ccmp_encrypt(&k->aes, frame, head, len - head, ++((struct key *)k)->sent, k == &p->pair ? 0 : p->group_key);
			station_times.encrypt += get(CLOCK) - from; station_times.encrypted++;
			len += CCMP_HEADER + CCMP_MIC;
		} else if (!data && frame[1] & PROTECTED && p && p->pair.on && len > head + CCMP_HEADER + CCMP_MIC) {	/* the host has left room; its packet number is not ours */
			ccmp_encrypt(&p->pair.aes, frame, head, len - head - CCMP_HEADER - CCMP_MIC, ++p->pair.sent, 0);
			station_counts.hidden++;
		}
		w = enqueue(vdev, p, frame, len, id, box);
	}
	w->class = data ? class : VOICE;
	count++;
	return 0;
}
static struct peer *peer_for(const struct waiting *w) { return w->peer && peers[w->peer - 1].on ? &peers[w->peer - 1] : 0; }
/* TDLS: the partner is a station like any other. The frame goes to it directly and only names the access point as the network */
uint8_t *station_direct(uint32_t vdev, uint8_t *e, uint32_t *len)
{
	static const uint8_t llc[6] = { 0xaa, 0xaa, 3, 0, 0, 0 };
	uint8_t to[6], from[6], *f = e - 20;
	struct peer *p = peer_of(e);
	if (vdev >= VDEVS || !p || !(p->flags & PEER_QOS) || *len < 14) return 0;
	copy(to, e, 6); copy(from, e + 6, 6);
	for (uint32_t i = 12; i < *len; i++) f[18 + i] = e[i];		/* two bytes to the front, so that it begins at a whole word */
	rom_memset(f, 0, 24); f[0] = DATA;
	copy(f + 4, to, 6); copy(f + 10, from, 6); copy(f + 16, vdevs[vdev].bssid, 6); copy(f + 24, llc, 6);
	*len += 18;
	return f;
}
/*
 * The end of a frame: arrived 0, thrown away 1, nobody answered 2. Its place, its buffer and the credit of the host are only free when all older ones have ended too: so they go back in
 * the order in which they came, and the host never sends more than there is room for.
 */
uint32_t station_raw(uint32_t vdev, uint8_t *frame, uint32_t len, uint32_t id, uint32_t box)
{
	if (vdev >= VDEVS || !vdevs[vdev].on || !vdevs[vdev].mhz || len < 10 || len > LONGEST || !room()) return 1;
	enqueue(vdev, 0, frame, len, id, box);
	count++;
	return 0;
}
static void clear_front(void)
{
	while (count && waiting[first].done) {
		struct waiting *f = &waiting[first];
		first = (first + 1) % WAITING; count--;
		if (f->flag) *f->flag = 0;
		if (f->number == OURS) { if (f->id) htt_report(f->id, f->done - 1); continue; }
		station_counts.sent++; station_counts.unanswered += f->done == 3;
		htt_sent(f->id, f->done - 1);
		mbox_done(mbox_frames, f->number);
	}
}
static void finished(struct waiting *w, uint32_t result)
{
	if (w->done) return;
	w->done = result + 1;
	if (w->ends && w->peer) peers[w->peer - 1].serving = 0;
	clear_front();
}
static uint32_t sleepers(uint32_t vdev) { for (uint32_t i = 0; i < PEERS; i++) if (peers[i].on && peers[i].vdev == vdev && peers[i].sleeps) return 1; return 0; }
static void drop(struct held *h) { if (h->w.flag) *h->w.flag = 0; if (h->w.id) htt_report(h->w.id, 2); h->used = 0; }
/* A station can go without a word. After GONE without any sign of it and SILENT attempts in vain the host hears of it; and what waits for one that sleeps is thrown away when it is TOO_OLD */
enum { GONE = 5000000, PARTNER_GONE = 1000000, PARTNER_SILENT = 8, SILENT = 24, TOO_OLD = 8000000 };
#ifdef EXPERIMENT
uint32_t station_away;				/* as if all of them had vanished */
#else
enum { station_away = 0 };
#endif
static void alive(struct peer *p) { if (p && !station_away) { p->heard = get(CLOCK); p->silent = 0; } }
static void unanswered(struct peer *p)
{
	if (p && vdevs[p->vdev].type == TYPE_STATION && !same(p->mac, vdevs[p->vdev].bssid) && ++p->silent >= PARTNER_SILENT) { if (get(CLOCK) - p->heard > PARTNER_GONE) { p->silent = 0; p->heard = get(CLOCK); wmi_partner_lost(p->vdev, p->mac); } }
	if (!p || vdevs[p->vdev].type != TYPE_AP || ++p->silent < SILENT || get(CLOCK) - p->heard < GONE) return;
	p->heard = get(CLOCK); p->silent = 0; hold_counts.kicked++;
	wmi_gone(p->mac);
}
static void clean(void)
{
	static uint32_t last;
	if (get(CLOCK) - last < TOO_OLD / 10) return;
	last = get(CLOCK);
	for (uint32_t i = 0; i < HELD; i++) if (held[i].used && held[i].w.peer != 0xff && last - held[i].since > TOO_OLD) { hold_counts.old++; drop(&held[i]); }
}
/* what cannot be sent now leaves the queue. Only while the hardware has nothing of it */
/* so long the oldest frame for a station waits here */
static uint32_t waits(uint32_t peer)
{
	uint32_t now = get(CLOCK), most = 0;
	for (uint32_t i = 0; i < HELD; i++) if (held[i].used && held[i].w.peer == peer && now - held[i].since > most) most = now - held[i].since;
	return most;
}
static uint32_t others_awake(uint32_t peer) { for (uint32_t i = 0; i < PEERS; i++) if (peers[i].on && i + 1 != peer && !peers[i].sleeps && !same(peers[i].mac, vdevs[peers[i].vdev].mac)) return 1; return 0; }
static void set_aside(void)
{
	uint32_t any = 0, stay = 0;
	for (uint32_t i = 0; i < PEERS; i++) any |= peers[i].on && peers[i].sleeps;
	if (!any) return;
	for (uint32_t i = 0, n = count; i < n; i++) {
		struct waiting *w = behind(i);
		struct peer *p = peer_for(w);
		struct held *h = 0;
		if (w->done || w->urgent || !p || !(w->group ? w->data && vdevs[w->vdev].type == TYPE_AP && sleepers(w->vdev) : p->sleeps)) continue;
		for (uint32_t k = 0; k < HELD && !h; k++) if (!held[k].used) h = &held[k];
		if (!h) {				/* no room: they stay here, so the host soon gets no more credits and waits. But only for a moment, and others must not suffer: then the newest are lost */
			if (w->group || waits(w->peer) > DOZE || (++stay > STATION_ROOM / 2 && others_awake(w->peer))) { hold_counts.full++; w->done = 2; }
			continue;
		}
		if (w->flag) *w->flag = 0;					/* the copy is enough: whoever made it may use its place again */
		h->w = *w; h->w.flag = 0; h->w.frame = h->room + 8; h->w.number = OURS; h->w.rounds = 0; h->w.id = w->id & HTT_REPORT ? w->id : 0;
		copy(h->w.frame, w->frame, w->len);
		h->used = 1; h->since = get(CLOCK); hold_counts.held++;
		if (w->ends) { h->w.frame[24] &= ~LAST; h->w.ends = 0; p->serving = 0; }
		w->id &= ~HTT_REPORT; w->flag = 0; w->done = 1;
	}
	clear_front();
}
/* the oldest of a station, or of those for everybody (peer 0); classes: one bit for each */
enum { ALL_CLASSES = 0xf };
static struct held *oldest(uint32_t vdev, uint32_t peer, uint32_t classes)
{
	struct held *h = 0;
	for (uint32_t i = 0; i < HELD; i++) if (held[i].used && classes >> held[i].w.class & 1 && (peer ? held[i].w.peer == peer && !held[i].w.group : held[i].w.group && held[i].w.vdev == vdev) && (!h || (int32_t)(held[i].w.order - h->w.order) < 0)) h = &held[i];
	return h;
}
/* back into the queue. The copy stays where it is until the frame is sent: `used` is what is cleared then */
static struct waiting *release(uint32_t vdev, uint32_t peer, uint32_t most, uint32_t urgent, uint32_t classes)
{
	struct held *h;
	struct waiting *w = 0;
	while (most-- && count < WAITING - 1 && (h = oldest(vdev, peer, classes))) {
		w = behind(count);
		*w = h->w; w->urgent = urgent; w->done = 0;
		h->w.peer = 0xff; h->w.group = 0;			/* nobody finds it again */
		w->flag = (uint8_t *)&h->used;
		if (urgent && oldest(vdev, peer, classes)) w->frame[1] |= MORE; else w->frame[1] &= ~MORE;
		count++; hold_counts.released++;
	}
	return w;
}
/*
 * U-APSD (IEEE 802.11, 11.2.3.5): a station that sleeps can say for each class when it connects that it does not want to hear of its frames in the beacon. It sends a frame of its own
 * instead when it suits it, for example each 20 ms in a call, and gets what waits here at once, up to a number that it chose. The last one says that it can go back to sleep. If nothing
 * waits it gets an empty one. The other classes go on as before; a station that wants all classes this way hears of them in the beacon as well.
 */
static uint32_t announced(const struct peer *p) { return p->on_trigger == ALL_CLASSES ? ALL_CLASSES : ALL_CLASSES & ~p->on_trigger; }
/* for the beacon: whose frames wait here */
void station_waiting(uint32_t vdev, uint8_t *map, uint32_t *group)
{
	*group = !!oldest(vdev, 0, ALL_CLASSES);
	for (uint32_t i = 0; i < PEERS; i++) if (peers[i].on && peers[i].vdev == vdev && peers[i].sleeps && peers[i].number < 8 * TIM_BYTES && oldest(vdev, i + 1, announced(&peers[i]))) map[peers[i].number >> 3] |= 1 << (peers[i].number & 7);
}
void station_release_group(uint32_t vdev) { hold_counts.group++; release(vdev, 0, HELD, 1, ALL_CLASSES); }
/* a frame from a station says whether it sleeps after it */
#ifdef EXPERIMENT
struct { uint32_t n, last[48][3]; } doze_log;
uint32_t doze_frame;
#define DOZE_LOG() do { uint32_t *l_ = doze_log.last[doze_log.n++ % 48]; l_[0] = get(CLOCK); l_[1] = !!on << 16 | doze_frame; l_[2] = count; } while (0)
#else
#define DOZE_LOG() do { } while (0)
#endif
static void sleeping(struct peer *p, uint32_t on)
{
	if (!p || vdevs[p->vdev].type != TYPE_AP || p->sleeps == !!on) return;
	p->sleeps = !!on; p->serving = 0;
	DOZE_LOG();
	if (!on) p->back = 1;
}
/* a station is awake again: what was held for it goes to the front, before what came later. Only while the hardware has nothing of the queue */
static void welcome(void)
{
	for (uint32_t k = 0; k < PEERS; k++) {
		struct held *h;
		uint32_t n = 0, at;
		if (!peers[k].back) continue;
		peers[k].back = 0;
		if (!peers[k].on || peers[k].sleeps) continue;
		for (uint32_t i = 0; i < HELD; i++) n += held[i].used && held[i].w.peer == k + 1 && !held[i].w.group;
		if (n > WAITING - 1 - count) n = WAITING - 1 - count;
		first = (first + WAITING - n) % WAITING; count += n;
		for (at = 0; at < n && (h = oldest(peers[k].vdev, k + 1, ALL_CLASSES)); at++) {
			struct waiting *w = behind(at);
			*w = h->w; w->urgent = 0; w->done = 0; w->frame[1] &= ~MORE; w->flag = (uint8_t *)&h->used;
			h->w.peer = 0xff; h->w.group = 0;
			hold_counts.released++;
		}
	}
}
/* "I have seen in the beacon that there is something for me" */
static void give(struct peer *p)
{
	if (!p || vdevs[p->vdev].type != TYPE_AP || !p->sleeps) return;
	hold_counts.polled++;
	for (uint32_t i = 0; i < count; i++) if (!behind(i)->done && behind(i)->urgent && peer_for(behind(i)) == p) return;	/* asks again, the answer is on its way */
	if (oldest(p->vdev, p - peers + 1, announced(p))) release(p->vdev, p - peers + 1, 1, 1, announced(p));
	else tell_nothing(p, NOTHING, 0);
}
/* a frame with a class from a station that sleeps after it, too: does it want what waits here? */
enum { SERVICE_TIME = 200000 };
struct { uint32_t triggers, frames, empty; } service_counts;
static void trigger(struct peer *p, uint32_t tid)
{
	struct waiting *w;
	if (!p || vdevs[p->vdev].type != TYPE_AP || !p->sleeps || !(p->triggers >> class_of[tid & 7] & 1)) return;
	if (p->serving && get(CLOCK) - p->served < SERVICE_TIME) return;
	service_counts.triggers++;
	p->serving = 1; p->served = get(CLOCK);
	w = release(p->vdev, p - peers + 1, p->most_at_once ? 2 * p->most_at_once : HELD, 1, p->on_trigger);
	if (w) service_counts.frames++; else service_counts.empty++;
	if (w && (w->frame[0] & (KIND | QOS)) == (DATA | QOS)) { w->frame[24] |= LAST; w->ends = 1; }
	else if (!tell_nothing(p, QOS_NOTHING, tid)) p->serving = 0;
}
void peer_service(uint32_t vdev, const uint8_t *mac, uint32_t what, uint32_t value)
{
	static const uint8_t classes[] = { BEST_EFFORT, BACKGROUND, VIDEO, VOICE };
	struct peer *p = peer_of(mac);
	if (!p || p->vdev != vdev) return;
	if (what == 1) p->most_at_once = value & 3;
	if (what) return;
	p->on_trigger = p->triggers = 0;
	for (uint32_t i = 0; i < 4; i++) { p->on_trigger |= (value >> 2 * i & 1) << classes[i]; p->triggers |= (value >> (2 * i + 1) & 1) << classes[i]; }
}
/* the station leaves: what is for it goes */
static void forget(uint32_t peer)
{
	for (uint32_t i = 0; i < HELD; i++) if (held[i].used && held[i].w.peer == peer) drop(&held[i]);
	for (uint32_t i = 0; i < count; i++) if (!behind(i)->done && behind(i)->peer == peer) behind(i)->done = 2;
	clear_front();
}
/* a frame of the firmware itself; *busy is 1 until it is done */
uint32_t station_own(uint32_t vdev, uint8_t *f, uint32_t len, uint8_t *busy)
{
	static uint16_t numbers;
	if (!room() || vdev >= VDEVS) return 0;
	number(f, numbers++);
	*busy = 1;
	enqueue(vdev, 0, f, len, 0, OURS)->flag = busy;
	count++;
	return 1;
}
uint32_t station_say(uint32_t vdev, const uint8_t *to, uint8_t *f, uint32_t len, uint8_t *busy)
{
	if (vdev >= VDEVS) return 0;
	f[0] = DATA; f[1] = TO_AP;
	copy(f + 4, vdevs[vdev].bssid, 6); copy(f + 10, vdevs[vdev].mac, 6); copy(f + 16, to, 6);
	if (station_send(vdev, f, len, 0, 0, 0, 0, OURS)) return 0;
	*busy = 1; behind(count - 1)->flag = busy;
	return 1;
}
/* to one that asked for a frame although there is none: an empty one, or it would wait for it */
static uint32_t tell_nothing(struct peer *p, uint32_t kind, uint32_t tid)
{
	static struct { uint8_t busy, room[3], f[28]; } empties[4] ALIGNED, *e;
	struct vdev *v = &vdevs[p->vdev];
	for (e = empties; e < empties + 4 && e->busy; e++) ;
	if (e == empties + 4 || !room()) return 0;
#define empty (*e)
	rom_memset(empty.f, 0, sizeof empty.f);
	empty.f[24] = tid | LAST;
	empty.f[0] = kind; empty.f[1] = FROM_AP; copy(empty.f + 4, p->mac, 6); copy(empty.f + 10, v->mac, 6); copy(empty.f + 16, v->mac, 6); number(empty.f, p->next++);
	empty.busy = 1;
	struct waiting *w = enqueue(p->vdev, p, empty.f, kind == QOS_NOTHING ? 26 : 24, 0, OURS);
	w->flag = &empty.busy; w->urgent = 1; w->ends = kind == QOS_NOTHING; count++;
	return 1;
#undef empty
}
#ifdef EXPERIMENT
struct { uint32_t n, build, fly, end, idle, waiting, air, frames, last, empty, second, silent; } station_share;		/* where the time goes, in microseconds */
#define SHARE(what) do { uint32_t t_ = get(CLOCK); station_share.what += t_ - station_share.last; station_share.last = t_; } while (0)
#else
#define SHARE(what) do { } while (0)
#endif
static void begin(struct waiting *w, struct peer *p)
{
	struct tx_plan plan;
	struct tx_frame frames[TX_MOST];
	struct tx_secret secret;
	const struct access *access = &vdevs[w->vdev].access[w->class];
	uint32_t bundle = w->secret && p->flow[w->class].bundles == BUNDLES_YES, vht = p && is_vht_peer(p), shared = bluetooth_active(), most = shared ? LONGEST_SHARED : access->longest && access->longest < LONGEST_TIME ? access->longest : LONGEST_TIME, limit = most, bytes = 0, symbols, start = w->frame[22] >> 4 | w->frame[23] << 4;
	plan.width = WIDTH_20; plan.less[0] = plan.less[1] = 0; w->a = w->b = NO_RATE;
	if (w->data && vht && !bundle) { p->sent++; plan.rate[0] = RATE_24M; plan.rate[1] = RATE_6M; plan.tries[0] = 4; plan.tries[1] = 3; }	/* VHT only exists as a bundle */
	else if (w->data && p && !w->group) {
		w->a = best(p, RATES); w->b = best(p, w->a); plan.tries[0] = bundle ? 1 : 2;
		uint32_t trial = !w->rounds && ++p->sent % 16 == 0, turn = p->sent / 16 % 4;
		if (trial) { w->b = w->a; if (turn) w->a = another(p, w->a); plan.tries[0] = 1; limit = most / 2; }		/* every fourth time the same rate with another power */
		uint32_t rounds = !shared ? w->rounds : w->rounds > 7 ? w->rounds - 7 : 0;	/* it was probably Bluetooth */
		if (rounds >= 3) { w->b = slower(p, w->a, rounds - 1); if (rounds >= 6) w->a = slower(p, w->a, rounds - 4); limit = most / 2; }
		else if (bundle && cost(p, w->b) > cost(p, w->a) * 5 / 4) w->b = w->a;	/* or the second attempt would take too long */
		w->power[0] = trial && !(turn & 1) ? another_level(p, w->a) : level_of(p, w->a); w->power[1] = level_of(p, w->b);
		for (uint32_t i = 0; i < 2; i++) plan.less[i] = LEVEL * w->power[i];
		plan.rate[0] = rate_of(p, w->a); plan.rate[1] = rate_of(p, w->b); plan.tries[1] = bundle ? 1 : 2;
		if (bundle) plan.width = width_of(p);
#ifdef EXPERIMENT
		if (bundle && station_force.on) { plan.rate[0] = plan.rate[1] = station_force.rate; plan.width = station_force.width; }
#endif
	} else if (w->group) {					/* nobody acknowledges it: once */
		plan.rate[0] = plan.rate[1] = slow_rate(&vdevs[w->vdev], !w->data ? VDEV_SLOW : (w->frame[4] & w->frame[5] & w->frame[6]) == 0xff ? VDEV_ALL : VDEV_GROUP);
		plan.tries[0] = 1; plan.tries[1] = 0;
	} else { plan.rate[0] = RATE_6M; plan.rate[1] = slow_rate(&vdevs[w->vdev], VDEV_SLOW); plan.tries[0] = 4; plan.tries[1] = 3; }
	if (w->secret) { secret.record = &p->pair.record; secret.number = w->packet; secret.tid = tid_of[w->class]; }
	transmit_access(access);
	SHARE(idle);
	flying = plan.tries[0]; flight_n = 0;
	uint32_t sleeps = w->secret && !w->group && vdevs[w->vdev].type == TYPE_STATION && power_trigger(w->class) ? SLEEPS : 0;		/* U-APSD */
	if (!sleeps && !(power_service_class(w->class) && !power_sleeps() && w->secret)) power_active();
	for (uint32_t i = (w - waiting + WAITING - first) % WAITING; i < count; i++) {
		struct waiting *x = behind(i);
		if (x->done) continue;
		if (x != w) {
			if (!bundle || flight_n == TX_MOST) break;
			if (x->peer != w->peer || x->group || x->class != w->class || (x->urgent != w->urgent && p->sleeps)) continue;		/* for others, or it is asleep and did not ask for it */
			if (!x->secret) break;
			bytes += bundle_bytes(x->len);
			if ((!vht && bytes > MOST_BYTES_HT) || on_air(plan.rate[0], plan.width, bytes, &symbols) > limit || (((uint32_t)(x->frame[22] >> 4 | x->frame[23] << 4) - start) & 0xfff) >= p->flow[w->class].window || (uint32_t)(x->frame[22] >> 4 | x->frame[23] << 4) < start) break;		/* the last one: a new block of packet numbers */
		} else bytes += bundle_bytes(x->len);
		if (x->rounds++) x->frame[1] |= AGAIN;
		if (x->secret && vdevs[x->vdev].type == TYPE_STATION) x->frame[1] = (x->frame[1] & ~SLEEPS) | sleeps;
		frames[flight_n].data = x->frame; frames[flight_n].len = x->len;
		flight[flight_n++] = x - waiting;
	}
	if (!bundle) { transmit_begin(w->frame, w->len, &plan, 0, w->secret ? &secret : 0); SHARE(build); return; }
	bundle_counts.bundles++; bundle_counts.frames += flight_n;
	transmit_bundle(frames, flight_n, &plan, &secret);
	SHARE(build);
#ifdef EXPERIMENT
	station_share.n++; station_share.waiting += count; station_share.air += on_air(plan.rate[0], plan.width, bytes, &symbols); station_share.frames += flight_n;
#endif
}
/* looks whether the hardware has finished, and what became of it; 0: still at it */
static uint32_t landed(void)
{
	struct waiting *w = &waiting[flight[0]];
	struct peer *p = peer_for(w);
	uint32_t ok, arrived = 0, n = transmit_done(&ok), sent = flight_n, bundle;
	if (!n) return 0;
	SHARE(fly);
	n--; station_counts.attempts += n;
#ifdef EXPERIMENT
	station_share.second += n > flying;
#endif
	struct flow *l = p ? &p->flow[w->class] : 0;
	bundle = w->secret && p && l->bundles == BUNDLES_YES;
	if (bundle) sent = transmit_carried(n > flying, flight_n);
	for (uint32_t i = sent; i < flight_n; i++) {			/* was not on the air: this round does not count */
		struct waiting *x = &waiting[flight[i]];
		if (!--x->rounds) x->frame[1] &= ~AGAIN;
	}
	for (uint32_t i = 0; i < sent; i++) {
		struct waiting *x = &waiting[flight[i]];
		uint32_t good = bundle ? transmit_arrived(x->frame[22] >> 4 | x->frame[23] << 4) : ok;
		arrived += good;
		if (good || x->frame[4] & 1) finished(x, 0);
		else if (x->urgent && x->rounds >= 2 && p && p->sleeps) x->urgent = 0;		/* sleeps again: waits for the next time */
		else if (x->rounds >= (sent > 1 || bundle ? BUNDLE_ROUNDS : ROUNDS)) {
			if (x->frame[0] == 0x84 && p) { l->skip = 1; l->gap = x->frame[18] >> 4 | x->frame[19] << 4; l->gap_at = get(CLOCK) + 10000; }
			if (bundle) { l->skip = 1; l->gap = ((x->frame[22] >> 4 | x->frame[23] << 4) + 1) & 0xfff; l->gap_at = get(CLOCK); }
			bundle_counts.dropped++; finished(x, 2);
		}
	}
	if (station_away) arrived = 0;
	if (bundle) { bundle_counts.arrived += arrived; bundle_counts.silent += !arrived; }
	if (p && !w->group) { if (arrived) alive(p); else unanswered(p); }
	if (p && bundle) p->unheard = arrived ? 0 : p->unheard + 1;
	if (w->a != NO_RATE && p && !(bundle && !arrived && bluetooth_active() && p->unheard % 8)) for (uint32_t i = 0; i < n; i++) learn_with(p, i < flying ? w->a : w->b, w->power[i >= flying], i + 1 == n ? arrived : 0, sent);
	flying = 0;
	SHARE(end);
	return 1;
}
/*
 * After a frame that never arrived the other side keeps all later ones back for a while (a router here: 0.3 s) in case it still comes. A request for an acknowledgement (IEEE 802.11, 9.3.1.7)
 * tells it from which number on it may go on: when all older ones are done.
 */
static void skip(void)
{
	static struct { uint8_t busy, room[3], f[24]; } request ALIGNED;
	if (request.busy || !room()) return;
	for (uint32_t k = 0; k < PEERS * CLASSES; k++) {
		struct peer *p = &peers[k / CLASSES];
		uint32_t class = k % CLASSES;
		struct flow *l = &p->flow[class];
		uint32_t from = l->next & 0xfff;
		if (!p->on || !l->skip || (int32_t)(get(CLOCK) - l->gap_at) < 0) continue;
		if (l->bundles != BUNDLES_YES) { l->skip = 0; continue; }
		for (uint32_t i = 0; i < count; i++) {
			struct waiting *x = behind(i);
			if (!x->done && x->secret && !x->group && x->class == class && peer_for(x) == p) { from = x->frame[22] >> 4 | x->frame[23] << 4; break; }
		}
		if ((from - l->gap) & 0x800) continue;
		rom_memset(request.f, 0, sizeof request.f);
		request.f[0] = 0x84; copy(request.f + 4, p->mac, 6); copy(request.f + 10, vdevs[p->vdev].mac, 6);
		request.f[16] = 4; request.f[17] = tid_of[class] << 4; request.f[18] = from << 4; request.f[19] = from >> 4;		/* with a bit for each frame */
		struct waiting *w = enqueue(p->vdev, p, request.f, 20, 0, OURS);
		w->flag = &request.busy; w->urgent = 1; w->class = class; count++;
		request.busy = 1; l->skip = 0; bundle_counts.skipped++;
		return;
	}
}
static uint32_t not_now(const struct waiting *w, const struct peer *p) { return p && (w->group ? w->data && vdevs[w->vdev].type == TYPE_AP && sleepers(w->vdev) : p->sleeps); }
enum { PATIENCE = 8 };
uint32_t class_counts[CLASSES];
enum { GATHER = 2000, FEW = 8 };					/* microseconds; frames */
static void send_run(void)
{
	struct waiting *w = &waiting[first];
	struct peer *p;
	if (!count) welcome();
	if (!count) { SHARE(empty); return; }
	if (mbox_free() < 3) return;
	transmit_stuck.soon = bluetooth_active();
	if (flying && !landed()) { bluetooth_divide(1); return; }
	/* Bluetooth sometimes cuts a transmission off in such a way that no later one ever ends, and nothing is received meanwhile. Only a start from the beginning helps */
	if (transmit_stuck.row >= 2) { transmit_stuck.row = 0; transmit_stuck.again++; station_leave(); station_return(); }
	if (!count) return;
	bluetooth_divide(0);
	welcome(); set_aside(); skip();
	static uint32_t ahead;						/* so often in a row somebody less important had to wait */
	static uint32_t began, last;					/* when the last transmission began, and how many waited then */
	for (uint32_t k = 0; k < 1 + CLASSES; k++) {			/* first those that cannot wait, then by class; but now and then the other way round, so that nobody starves */
		uint32_t class = k ? rank[ahead < PATIENCE ? k - 1 : CLASSES - k] : 0;
		for (uint32_t i = 0; i < count; i++) {
			w = behind(i); p = peer_for(w);
			if (w->done || (k ? w->class != class || (!w->urgent && not_now(w, p)) : !w->urgent)) continue;
			if (w->secret && !(p && p->pair.on)) { finished(w, 1); return; }	/* the key is gone: never send it in the clear */
			struct flow *l = p ? &p->flow[w->class] : 0;
			if (w->secret && l->bundles == BUNDLES_ASKED) {
				if (get(CLOCK) - l->asked < ANSWER_TIME) continue;
				l->bundles = BUNDLES_NO; l->sent = 0;		/* after the third time only now and then */
			}
			if (k) { uint32_t others = 0; for (uint32_t n = 0; n < count; n++) others |= !behind(n)->done && behind(n)->class != class; ahead = !others || ahead >= PATIENCE ? 0 : ahead + 1; }
			/* After a pause a frame goes at once. While they keep coming, few wait a moment for more: each transmission has a price in time and battery that does not depend on its length */
			if (w->secret && l->bundles == BUNDLES_YES && w->class != VOICE && !w->rounds && !w->urgent && count < FEW && last < FEW && get(CLOCK) - began < GATHER) return;
			began = get(CLOCK);
			last = count;						/* many: it is busy, and waiting would only cost speed */
			class_counts[w->class]++;
			begin(w, p);
			return;
		}
	}
}
/* until the hardware has finished; all: whatever waits is thrown away */
static void quiet(uint32_t all)
{
	while (flying && !landed()) ;
	while (all && count) finished(&waiting[first], 1);
}

static void renumber(struct peer *p)
{
	for (uint32_t i = 0; i < CLASSES; i++) p->flow[i].base = 0;
	for (uint32_t i = 0; i < count; i++) { struct waiting *w = behind(i); if (w->secret && peer_for(w) == p) w->packet = packet_number(p, &p->flow[w->class], w->frame[22] >> 4 | w->frame[23] << 4); }
}

/*
 * Decrypts a frame, or looks whether the hardware has done it: it says so with every frame, and the place in the table where it found the key. 1: genuine. The headers and the check value
 * are still there.
 */
enum { NO_KEY = 3 << 3, FORGED = 1 << 29, PLACE = 0x7ff };
static uint32_t decrypt(const struct rx *r, const struct key *k, uint8_t *f, uint32_t head, uint32_t len)
{
	if (!k->on) return 0;
	if (!(r->attention & NO_KEY) && r->frame_start[0] >> 28 == KEY_CCMP) return !stale && !(r->attention & FORGED) && keys_used(r->frame_start[0] & PLACE) == &k->record;
	station_times.decrypted++;
	return ccmp_decrypt(&k->aes, f, head, len);
}
/*
 * Is this the next frame, and nothing missing? 1: Linux gets it directly. Only while a lot comes (64 frames in less than 50 ms). 2: we had it already, away with it.
 */
enum { WINDOW = 64, SOON = 50000, TELL_AFTER = 1000, TELL_TIME = 500000 };
struct { uint32_t direct, sorted, gaps, told, old; } order_counts;
static void position(struct peer *p, const uint8_t *f, uint32_t next) { htt_position(p - peers + 1, f, next); p->order.told = 0; p->order.told_at = get(CLOCK); order_counts.told++; }
static uint32_t in_order(struct peer *p, const uint8_t *f, uint32_t number, uint64_t pn)
{
	struct order *o = &p->order;
	uint32_t next = o->next, far = ((number >> 4) - next) & 0xfff, now = get(CLOCK), direct = o->direct;
	if (direct && o->known && pn <= o->highest) { order_counts.old++; return 2; }
	if (!o->known || far >= 2048 || number & 0xf || f[1] & 4) {			/* the first one, something new, or parts of a frame: from the beginning */
		if (direct) position(p, f, next);
		o->known = 1; o->direct = o->n = o->ready = 0; o->ahead = 0; o->highest = pn; o->since = now; o->next = ((number >> 4) + 1) & 0xfff;
		return 0;
	}
	if (far >= WINDOW) { uint32_t by = far - WINDOW + 1; o->ahead = by < WINDOW ? o->ahead >> by : 0; o->next = (o->next + by) & 0xfff; far = WINDOW - 1; }
	o->ahead |= (uint64_t)1 << far;
	while (o->ahead & 1) { o->ahead >>= 1; o->next = (o->next + 1) & 0xfff; }
	if (pn > o->highest) o->highest = pn;
	if (direct && far) { position(p, f, next); o->direct = 0; order_counts.gaps++; return 0; }
	if (++o->n >= WINDOW) { o->ready = now - o->since < SOON; o->n = 0; o->since = now; }
	if (direct) {
		if (++o->told >= TELL_AFTER || now - o->told_at > TELL_TIME) position(p, f, next);
		if (!o->ready) { position(p, f, o->next); o->direct = 0; }			/* this one still goes directly, behind that */
		order_counts.direct++;
		return 1;
	}
	if (o->ready && !o->ahead) { o->direct = 1; o->told = TELL_AFTER; }		/* before the next one Linux hears where we are: it may still keep some, if it waits longer for missing ones than we do */
	order_counts.sorted++;
	return 0;
}
static void data_frame(const struct rx *r, uint8_t *f, uint32_t len, uint32_t strength)
{
	uint64_t pn = 0;
	uint32_t head = 24, tid = NO_QOS, many = f[4] & 1, number = get16(f + 22);
	struct peer *p = peer_of(f + 10);
	uint32_t f_flags = f[1];
	alive(p);
	if ((f[1] & 3) == TO_AP) {
		uint32_t before = p && p->sleeps;
#ifdef EXPERIMENT
		doze_frame = f[0] | f[1] << 8;
#endif
		sleeping(p, f[1] & SLEEPS);
		if (before && f[0] & QOS && len >= 26 && !(f[1] & AGAIN && p->last[f[24] & 7] == number)) trigger(p, f[24] & 7);
	}
	uint32_t last = (f[0] & (WITHOUT_DATA | QOS)) != WITHOUT_DATA && f[0] & QOS && len >= 26 && f[24] & LAST ? SERVED : 0;		/* U-APSD: nothing more comes */
	if (f[0] & WITHOUT_DATA) { if (p && vdevs[p->vdev].type == TYPE_STATION && f[1] & FROM_AP && last) power_frame(0, last); return; }
	if (!p) { station_counts.no_peer++; return; }
	if ((f[1] & 3) == 3) head += 6;
	if (len < head + 2) return;
	if (f[0] & QOS) { tid = f[head] & 0xf; head += 2; }
	if (!many && f[1] & AGAIN && p->last[tid] == number) { station_counts.repeated++; return; }
	uint32_t sig = r->radio_start[5], ht = r->radio_start[6];
	if (!(r->attention & 1)) station_heard[26]++;				/* not the first of a bundle: nothing is said about the rate */
	else if (sig >> 24 == 8) { uint32_t at = ht & 0x80 ? 32 : 16; station_heard[at + (ht & 7)]++; if (r->radio_start[7] & 8) station_heard[at + 8]++; if (r->radio_start[7] & 0x80) station_heard[25]++; }
	else station_heard[sig & 0xf]++;
	if (f[1] & PROTECTED) {
		struct key *k;
		if (len < head + CCMP_HEADER + CCMP_MIC) return;
		k = many ? &p->group[f[head + 3] >> 6] : &p->pair;
		len -= CCMP_HEADER + CCMP_MIC;
		uint32_t from = get(CLOCK), good = decrypt(r, k, f, head, len - head);
		station_times.decrypt += get(CLOCK) - from;
		if (!good) { station_counts.undecryptable++; return; }
		pn = ccmp_number(f + head);
		if (many || tid == NO_QOS) {
			if (pn <= k->got[tid]) { station_counts.replayed++; return; }
			k->got[tid] = pn; pn = 0;
		}							/* the others can come in another order, Linux checks them after sorting */
		for (uint32_t i = head; i--;) f[i + CCMP_HEADER] = f[i];			/* the host wants the frame without the header of the encryption */
		f += CCMP_HEADER;
	} else if (p->pair.on && !(len >= head + 8 && f[head + 6] == 0x88 && f[head + 7] == 0x8e)) return;	/* unencrypted only for logging in */
	if (!many) p->last[tid] = number;					/* only now: a forged frame must not make us throw a genuine one away */
	if (vdevs[p->vdev].type == TYPE_STATION && f_flags & 2) power_frame(many, f_flags | last | (tid < 8 && power_service_class(class_of[tid]) ? SERVED_CLASS : 0));	/* 2: from the access point */
	if (wake_asleep() && !wake_data(p->vdev, f, head, len)) return;
	station_counts.to_host++;
	uint32_t from = get(CLOCK);
	/* as an access point it should work as well (TO_AP), but nobody has tried */
	uint32_t direct = pn && !tid && head == 26 && (f[1] & 3) == FROM_AP && vdevs[p->vdev].type == TYPE_STATION ? in_order(p, f, number, pn) : 0;
	if (direct == 1) htt_deliver_direct(p - peers + 1, f, len, strength, pn);
	else if (!direct) htt_deliver(p - peers + 1, f, len, strength, tid, pn);
	station_times.deliver += get(CLOCK) - from; station_times.delivered++;
}
static void take(void)
{
	struct rx *r;
	struct vdev *v = client(), *any = home(), *to;
	uint32_t hears = 0, id = 0;
	if (mbox_free() < 6 || !(r = receive_next())) return;		/* the rest of the buffers is for reports: see htt.c */
	if (receive_waiting() > station_times.backlog) station_times.backlog = receive_waiting();
	if ((r->radio_end[18] >> 8 & 0xff) == PULSE && radar_watched()) { radar_pulse(r); receive_done(); return; }
	if (r->attention & DONE && r->radio_start[5] >> 24 == 8 && r->attention & 1) station_quality[!!(r->radio_start[6] & 0x80)][!!(r->attention & BAD)]++;
	if (r->attention & BAD) station_bad.bad++; else station_bad.strength += r->radio_start[4] & 0xff;
	if (!(r->attention & BAD) && r->attention & DONE) {
		uint32_t len = r->packet_start[0] & LENGTH, kind = r->head[0] & KIND, strength;
		static uint32_t last;				/* only the first frame of a bundle says how strong it is */
		if (r->attention & 1) {
			uint32_t format = r->radio_start[5] >> 24, sig = r->radio_start[5];
			last = radio_strength(r->radio_start[4] & 0xff, format >= 12 ? (sig & 3) > 2 ? 2 : sig & 3 : format >= 8 ? sig >> 7 & 1 : 0);
		}
		strength = last;
		uint8_t *f = r->data;
		if (r->attention & 1) htt_rate(&r->radio_start[5]);		/* the first of a bundle */
		station_counts.received++;
		for (uint32_t i = 0; i < VDEVS; i++) if (vdevs[i].on && vdevs[i].mhz && vdevs[i].type == TYPE_MONITOR) { id = 1; hears |= vdevs[i].hears; }
		if (id) { if (hears && len >= 10 + CHECKSUM) overheard(r, len - CHECKSUM, strength); else station_overheard.skipped++; goto next; }
		if (kind == CONTROL && r->head[0] == GIVE_ME && len >= 16 + CHECKSUM && ap_on() && vdev_of(r->head + 4)) { give(peer_of(r->head + 10)); goto next; }
		if (len < 24 + CHECKSUM) goto next;
		if (len > sizeof r->data) { station_counts.too_long++; goto next; }
		to = vdev_of(f + 4);
		if (f[0] == BEACON && v && same(f + 16, v->bssid)) { station_beacons.n++; station_beacons.strength += strength; for (uint32_t i = 0; i < 5; i++) station_beacons.parts[i] += r->radio_start[i] & 0xff; }
		if (kind == CONTROL) ;
		else if (!(f[4] & 1) && !to) ;
		else if (kind == MANAGEMENT) {
			static uint32_t others;
			struct peer *p = peer_of(f + 10);
			len -= CHECKSUM;
			if (f[0] == SEARCHES) { if (ap_on() && ap_request(f, len)) goto deliver; goto next; }
#ifdef EXPERIMENT
			doze_frame = f[0] | f[1] << 8;
#endif
			if (to && f[0] != 0x80) sleeping(p, f[1] & SLEEPS);
			if (f[1] & PROTECTED && f[0] != 0xb0 && (f[4] & 1 || !p || !p->pair.on || len < 40 || !decrypt(r, &p->pair, f, 24, len - 40))) station_counts.undecryptable++;
			else if (f[1] & PROTECTED && f[0] != 0xb0 && !++station_counts.shown) ;
			else if (bundles_action(p, f, len)) ;
			else if (f[0] != BEACON || (v ? same(f + 16, v->bssid) && power_beacon(f, len, v->number) : !ap_on() || others++ % OTHERS == 0)) {	/* an access point has to know about others, but not every time */
deliver:			if (wake_asleep() && !wake_management(0, f, len)) goto next;
				station_counts.management++; wmi_management(f, len, radio_number(any->mhz), strength);
			}
		} else if (kind == DATA) data_frame(r, f, len - CHECKSUM, strength);
	}
next:
	if (stale) stale--;
	receive_done();
}
uint32_t station_quiet(void) { return !count && !receive_waiting(); }
void station_run(void)
{
	if (!station_times.cycles) { uint32_t c = cycles(), from = get(CLOCK); while (get(CLOCK) - from < 1000) ; station_times.cycles = cycles() - c; }
	if (!home()) { quiet(1); return; }
	send_run();
	take();
	clean();
}
#ifdef EXPERIMENT
/* one frame by hand, times over: with consecutive numbers, 50 ms apart; the number of acknowledged ones */
uint32_t station_try(uint8_t *f, uint32_t len, uint32_t rate, uint32_t n)
{
	static uint32_t at = 0x700;
	uint32_t ok, sum = 0;
	quiet(0);
	while (n--) { number(f, at++); if (transmit(f, len, rate, &ok)) sum += ok; for (uint32_t from = get(CLOCK); get(CLOCK) - from < 20000;) ap_run(); }
	return sum;
}
#endif
