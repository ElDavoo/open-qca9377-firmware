/* SPDX-License-Identifier: MIT */
/*
 * Saving power with a connection (IEEE 802.11, 11.2.3): after some time without frames the access point hears that we sleep now. It keeps what it has for us, and its beacons say
 * for whom there is something. MAC, baseband and radio sleep from one of these beacons to the next; any message from the host wakes us. A beacon with a count of 0 (DTIM) announces
 * the frames for everybody, so we only wake up for these. And who counts beacons notices when the access point is gone: the driver relies on us for that.
 */
#include "fw.h"
#include "station.h"
#include "wake.h"
enum { CLOCK = 0x1054, AWAKE = 0, TOLD, ASLEEP, LISTENING, SERVICE };
/* microseconds */
enum { UNIT = 1024, LATE = 8000, GROUP_TIME = 50000, REST_OF_FRAMES = 3000, LEAST = 3000, LEAD = 3000, LEAD_MOST = 12000, SLACK = 1500, LONGEST = 320000, LOST = 2000000, SERVICE_TIME = 30000, AGAIN = 50000, UNUSED = 100000 };
enum { MISSED_MOST = 4, PASS_ON = 10, TIM = 5, LOAD = 11, MORE = 0x20 };
struct saving { uint32_t wanted, inactive, state, active, until, next, interval, lead, missed, heard, group, tell, reported, woke, sum, kept, every, triggers; } saving = { .inactive = 100000, .lead = LEAD };
struct { uint32_t beacons, missed, for_us, group, told, refused, lost, passed, services, served; } power_counts;
static uint32_t now(void) { return get(CLOCK); }
static int32_t until(uint32_t t) { return t - now(); }

/* while the host sleeps it is enough to listen to every second or third beacon that announces something for everybody */
void power_every(uint32_t beacons) { saving.every = beacons; }
uint32_t power_sleeps(void) { return saving.state != AWAKE; }
void power_mode(uint32_t on) { saving.wanted = on; }
void power_inactive(uint32_t ms) { saving.inactive = (ms < 20 ? 20 : ms > 10000 ? 10000 : ms) * 1000; }
void power_connected(void) { saving.state = AWAKE; saving.active = saving.heard = now(); saving.interval = saving.reported = saving.missed = saving.tell = saving.sum = 0; saving.lead = LEAD; }
/* we send: the access point sees from the frame that we are awake */
void power_active(void) { saving.active = now(); saving.state = AWAKE; }
/*
 * U-APSD (IEEE 802.11, 11.2.3.5): for the classes that the host has named a frame of ours is enough for the access point to send what it has kept for them. We go on sleeping for it, only
 * the radio stays on until the last one has come. Result: 1: send the frame as one of a sleeping station
 */
void power_service(uint32_t value)
{
	saving.triggers = 0;
	for (uint32_t i = 0; i < 4; i++) saving.triggers |= (value >> (2 * i + 1) & value >> 2 * i & 1) << i;		/* both: triggers and is delivered; the host counts the classes as we do */
}
/* frames of these classes do not keep us awake: in a call they come all the time */
uint32_t power_service_class(uint32_t class) { return saving.wanted && saving.triggers >> class & 1; }
uint32_t power_trigger(uint32_t class)
{
	if (!saving.wanted || saving.state == AWAKE || !(saving.triggers >> class & 1)) return 0;
	 saving.state = SERVICE; saving.until = now() + SERVICE_TIME; power_counts.services++;
	return 1;
}
/* a frame with data has come */
void power_frame(uint32_t group, uint32_t flags)
{
	if (!group && saving.state == SERVICE) {
		if (flags & SERVED) { saving.until = now(); power_counts.served++; } else saving.until = now() + SERVICE_TIME;
		return;
	}
	if (group) { if (saving.group && !(flags & MORE)) saving.until = now(); return; }
	if (saving.state != AWAKE) { saving.state = AWAKE; saving.tell = 1; } else if (flags & SERVED_CLASS) return;
	saving.active = now();
}
/* a beacon of our access point, without the checksum. Result: whether the host should get it: if something has changed, and every tenth */
uint32_t power_beacon(const uint8_t *f, uint32_t len, uint32_t aid)
{
	uint32_t t = now(), wait = 1, period = 1, mine = 0, group = 0, sum, dtim = 1;
	uint64_t time;
	if (len < 36) return 0;					/* not even complete: not from a sane access point */
	sum = f[34] | f[35] << 8;
	__builtin_memcpy(&time, f + 24, 8);
	saving.interval = (f[32] | f[33] << 8) * UNIT;
	if (!saving.interval) return 1;
	for (const uint8_t *e = f + 36, *end = f + len; e + 2 <= end && e + 2 + e[1] <= end; e += 2 + e[1]) {
		if (*e == TIM && e[1] >= 4) {
			uint32_t at = aid >> 3, first = e[4] & 0xfe;
			period = e[3]; wait = e[2] ? e[2] : e[3]; dtim = !e[2]; group = dtim && e[4] & 1;
			mine = at >= first && at - first + 3 < e[1] && e[5 + at - first] >> (aid & 7) & 1;
		} else if (*e != LOAD) for (uint32_t i = 0; i < 2u + e[1]; i++) sum = (sum << 5 | sum >> 27) ^ e[i];
	}
	power_counts.beacons++;
	saving.heard = t; saving.missed = 0;
	if (!wait || wait * saving.interval > LONGEST) wait = 1;
	else while (period && wake_asleep() && wait + period <= saving.every && (wait + period) * saving.interval <= LONGEST) wait += period;
	saving.next = t - (uint32_t)(time % saving.interval) + wait * saving.interval;
	if (saving.state == LISTENING) {
		if (t - saving.woke > SLACK + 1000) { if (saving.lead > SLACK / 2) saving.lead -= 100; } else if (t - saving.woke < SLACK && saving.lead < LEAD_MOST) saving.lead += 300;
	}
	if (saving.state >= ASLEEP) {
		saving.group = 0;
		if (mine) { power_counts.for_us++; saving.state = AWAKE; saving.active = t; saving.tell = 1; }
		else if (group) { power_counts.group++; saving.group = 1; saving.state = LISTENING; saving.until = t + GROUP_TIME; }
		else if (saving.state != SERVICE) saving.state = ASLEEP;
	}
	mine = sum != saving.sum || saving.reported || ++saving.kept >= PASS_ON;
	if (mine) { saving.kept = 0; saving.sum = sum; saving.reported = 0; power_counts.passed++; }
	return mine;
}
/* again and again if there is nothing to do. Result: how long the processor may rest, in microseconds; 0: come back at once */
uint32_t power_run(void)
{
	uint32_t alone, vdev = station_link(&alone);
	if (vdev == NO_LINK) {
		saving.state = AWAKE; saving.heard = now();
		if (station_home() || scan_on()) return LONGEST_REST;
		doze(UNUSED);						/* no network at all: the radio is only needed for searching */
		return 0;
	}
	if (scan_on()) { saving.heard = saving.active = now(); saving.state = AWAKE; return 0; }
	if (saving.tell) { saving.tell = 0; station_tell(0); }
	if (now() - saving.heard > (wake_asleep() ? 3 * LOST : LOST) && !saving.reported) { saving.reported = 1; power_counts.lost++; wake_host(WAKE_NO_BEACONS, BECAUSE_NO_BEACONS); wmi_lost(vdev); }
	if (!alone) { if (saving.state != AWAKE) { saving.state = AWAKE; station_tell(0); } return LONGEST_REST; }		/* an access point has to be there all the time */
	switch (saving.state) {
	case AWAKE:
		if (!saving.wanted || !saving.interval || now() - saving.active < saving.inactive || now() - saving.heard > 2 * saving.interval) break;
		if (!station_quiet()) return 0;				/* a frame sent again after it would say the opposite */
		if (station_tell(1)) { power_counts.told++; saving.state = TOLD; saving.until = now() + REST_OF_FRAMES; saving.group = 0; }
		else { power_counts.refused++; saving.active = now() - saving.inactive + AGAIN; }
		return 0;
	case TOLD:
		if (until(saving.until) > 0) return until(saving.until);
		saving.state = ASLEEP;
		__attribute__((fallthrough));
	case ASLEEP:
		while (until(saving.next) < 0) saving.next += saving.interval;
		if (until(saving.next - saving.lead) > LEAST) { doze(until(saving.next - saving.lead)); return 0; }
		saving.state = LISTENING; saving.woke = now(); saving.until = saving.next + LATE; saving.group = 0;
		return LATE;
	case SERVICE:
		if (until(saving.until) > 0) return until(saving.until);
		saving.state = ASLEEP;
		return 0;
	case LISTENING:
		if (until(saving.until) > 0) return until(saving.until);
		saving.state = ASLEEP;
		if (saving.group) { saving.group = 0; break; }
		power_counts.missed++; saving.next += saving.interval;
		if (saving.lead < LEAD_MOST) saving.lead += 1000;
		if (++saving.missed >= MISSED_MOST) { saving.missed = 0; power_active(); station_tell(0); }
		return 0;
	}
	return LONGEST_REST;
}
