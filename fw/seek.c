/* SPDX-License-Identifier: MIT */
/*
 * Scheduled searches (Android: PNO): the host gives the names that it knows, some channels and how often, and we search again and again without bothering it. Only when one of them is there does it
 * get to hear of it, and is woken if it sleeps. The searching itself is in scan.c.
 */
#include "fw.h"
#include "station.h"
#include "wake.h"
enum { CLOCK = 0x1054, NAMES = 16, CHANNELS = 48, NOISE = 95, AGAIN = 2000, SHORTEST = 1000, STATUS = 0, MATCH = 7 };
static struct {
	uint32_t on, vdev, flags, active, passive, fast, slow, cycles, left, last, names, channels, found, running;
	struct { uint32_t len, hidden; int32_t least; uint8_t name[32]; } list[NAMES];
	uint32_t channel[CHANNELS];
	uint8_t mac[6], mask[6];
} seek;
struct { uint32_t searches, heard, found; } seek_counts;

void seek_stop(void) { if (seek.running) scan_stop(); seek.on = 0; }
/* times in ms. list: 76 bytes each: head, (valid, length, name), two kinds of encryption, (valid, dBm), (valid, hidden) */
void seek_start(const struct seek_order *o, const uint8_t *list, const uint8_t *channels, const uint8_t *mac, const uint8_t *mask)
{
	seek_stop();
	seek.vdev = o->vdev; seek.flags = o->flags; seek.active = o->active; seek.passive = o->passive;
	seek.fast = o->fast < SHORTEST ? SHORTEST : o->fast; seek.slow = o->slow < SHORTEST ? seek.fast : o->slow; seek.cycles = o->cycles;
	seek.names = o->names < NAMES ? o->names : NAMES; seek.channels = o->channels < CHANNELS ? o->channels : CHANNELS;
	for (uint32_t i = 0; i < seek.names; i++, list += 76) {
		uint32_t n = get32(list + 8);
		seek.list[i].len = n > 32 ? 32 : n; seek.list[i].hidden = get32(list + 72); seek.list[i].least = get32(list + 60) ? (int32_t)get32(list + 64) : -1000;
		for (uint32_t k = 0; k < 32; k++) seek.list[i].name[k] = list[12 + k];
	}
	for (uint32_t i = 0; i < seek.channels; i++) seek.channel[i] = get32(channels + 4 * i);
	for (uint32_t i = 0; i < 6; i++) { seek.mac[i] = mac[i]; seek.mask[i] = mask[i]; }
	seek.left = o->delay; seek.last = get(CLOCK); seek.on = seek.names && seek.channels;
}
/* a beacon or an answer. Is it one of them? */
static uint32_t known(const uint8_t *f, uint32_t len, uint32_t strength)
{
	const uint8_t *e = f + 36, *end = f + len;
	while (e + 2 <= end && e + 2 + e[1] <= end && *e) e += 2 + e[1];
	if (e + 2 > end || *e || e + 2 + e[1] > end) return 0;
	for (uint32_t i = 0; i < seek.names; i++) {
		uint32_t k = 0;
		if (seek.list[i].len != e[1] || (int32_t)strength - NOISE < seek.list[i].least) continue;
		while (k < e[1] && seek.list[i].name[k] == e[2 + k]) k++;
		if (k == e[1]) return 1;
	}
	return 0;
}
void seek_frame(const uint8_t *f, uint32_t len, uint32_t channel, uint32_t strength)
{
	seek_counts.heard++;
	if (!known(f, len, strength)) return;
	seek.found++;
	wmi_management(f, len, channel, strength);
}
/* the search is over; it may have been stopped by one of the host's */
void seek_done(uint32_t complete)
{
	seek.running = 0; seek.last = get(CLOCK);
	seek.left = complete ? seek.cycles ? seek.fast : seek.slow : AGAIN;
	if (seek.cycles && complete) seek.cycles--;
	if (!seek.found) return;
	seek_counts.found++;
	wmi_found(seek.vdev);
	wake_events(seek.vdev, 1, 1 << MATCH);
	wake_host(MATCH, STATUS);
}
static void begin(void)
{
	struct scan_order o;
	uint8_t names[NAMES * 36];
	rom_memset(&o, 0, sizeof o); rom_memset(names, 0, sizeof names);
	o.vdev = seek.vdev; o.active = seek.active; o.passive = seek.passive;
	o.flags = SCAN_OWN | SCAN_ASK_ALL | (seek.flags & SEEK_LISTEN_ONLY ? SCAN_LISTEN_ONLY : 0) | (seek.flags & SEEK_OTHER_ADDRESS ? SCAN_OTHER_ADDRESS : 0);
	for (uint32_t i = 0; i < seek.names; i++) {			/* those that hide have to be asked by name */
		if (!seek.list[i].hidden) continue;
		names[36 * o.names] = seek.list[i].len;
		for (uint32_t k = 0; k < 32; k++) names[36 * o.names + 4 + k] = seek.list[i].name[k];
		o.names++;
	}
	for (uint32_t i = 0; i < 6; i++) { o.mac[i] = seek.mac[i]; o.mask[i] = seek.mask[i]; }
	seek.found = 0; seek.running = 1; seek_counts.searches++;
	scan_start(&o, (const uint8_t *)seek.channel, seek.channels, names, 0);
}
/* again and again. Result: how long the processor may rest, in microseconds */
uint32_t seek_run(void)
{
	uint32_t gone;
	if (!seek.on || seek.running) return LONGEST_REST;
	gone = (get(CLOCK) - seek.last) / 1000;				/* in steps: the clock has an overflow after 71 minutes, the longest time are two hours */
	if (gone) { seek.last += gone * 1000; seek.left = seek.left > gone ? seek.left - gone : 0; }
	if (seek.left) return seek.left > LONGEST_REST / 1000 ? LONGEST_REST : seek.left * 1000;
	if (!scan_on()) begin();
	return 0;
}
