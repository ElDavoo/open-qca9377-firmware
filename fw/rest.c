/* SPDX-License-Identifier: MIT */
/* The processor stops while there is nothing to do, until the host, the MAC or the timer wakes it. Interrupts are for that only: the handler does nothing but keep the same one from coming again. */
#include "fw.h"
#include "station.h"
enum { CLOCK = 0x1054, TIMER_AT = 0x848, TIMER_NOW = 0x84c, TIMER_ON = 0x850, TIMER_USED = 4, TIMER_NOW_ON = 0x854, MAC_ON = 0x10024, MAC_EVENTS = 0x10080, MAC_EVENTS2 = 0x10084, MAC_WANTED2 = 0x100a4 };
/* bits 0-9: a queue has sent, 10-13: a frame is in a ring */
enum { FRAME_EVENTS = 0x3fff, WATCH_SECONDS = 10 };
enum { FROM_MAC = 0xf << 2, FROM_MBOX = 1 << 7, FROM_TIMER = 1 << 8, ALL = FROM_MAC | FROM_MBOX | FROM_TIMER };
void rom_irq_attach(uint32_t, uint32_t (*)(uint32_t), uint32_t), rom_irq_also(uint32_t, uint32_t);
uint32_t rom_power_state(uint32_t);
struct rest rest_counts;
static uint32_t came(uint32_t what) { (void)what; return 2; }		/* 2: the ROM takes those of rom_irq_also() out of INTENABLE */
static inline void enable(uint32_t v) { __asm__ volatile("wsr %0, intenable; rsync" :: "a"(v)); }
/* the registers of the timer have its slow clock: with everything at once it still has the old time when it starts, and comes at once */
static void tick(void) { for (uint32_t n = 0; n < 2; n++) for (uint32_t t = get(TIMER_NOW); get(TIMER_NOW) == t;) ; }
/*
 * If the main loop stands still, the watchdog comes. The host then gets a record as after an exception, for which the ROM cares itself: 60 words, the address in 0x400804, and a signal through 0x8060. The
 * driver writes it to the log and starts us again.
 */
enum { WATCH_MODE = 0x830, WATCH_INTERRUPT = 6, WATCH_TIME = 0x838, SECOND = 32768, WATCH_AGAIN = 0x840, WATCHDOG = 3u << 30, RECORD = 0x400124 };
static uint32_t record[60];
uint32_t rest_crash(uint32_t what)
{
	record[1] = what;
	__asm__ volatile("rsr %0, epc1; rsr %1, epc2; rsr %2, epc3; rsr %3, epc4" : "=a"(record[4]), "=a"(record[5]), "=a"(record[6]), "=a"(record[7]));
	record[2] = what >= 30 ? record[7] : record[4];		/* the watchdog has level 4 */
	put(WATCH_MODE, 0); enable(0);
	((void (*)(uint32_t *))get(RECORD))(record);
	for (;;) ;
}
void rest_watch(void) { static uint32_t last; if (get(CLOCK) - last > 100000) { last = get(CLOCK); put(WATCH_AGAIN, 1); } }
void rest_start(void)
{
	enable(0);
	for (uint32_t n = 2; n <= 8; n++) if (ALL >> n & 1) { rom_irq_attach(n, came, 0); rom_irq_also(n, ALL); }
	put(MBOX_INT_ENABLE, 0xff000000);
	rom_irq_attach(30, rest_crash, 30); rom_irq_attach(31, rest_crash, 31);
	put(WATCH_MODE, 0); put(WATCH_TIME, WATCH_SECONDS * SECOND); put(WATCH_AGAIN, 1); tick(); put(WATCH_MODE, WATCH_INTERRUPT);
	__asm__ volatile("wsr %0, intclear; rsync" :: "a"(WATCHDOG));	/* there is an old one from starting */
	enable(WATCHDOG);
	irq_on();
}
static uint32_t start(uint32_t us)
{
	put(TIMER_AT, get(TIMER_NOW) + us / 1000 * 33 + us % 1000 / 31 + 1);
	tick();
	put(TIMER_NOW_ON, 0); put(TIMER_ON, TIMER_USED);
	return get(TIMER_NOW);
}
static void stop(uint32_t what)
{
	irq_off();				/* what comes before we stop has to wake us too */
	enable(what | WATCHDOG);
	__asm__ volatile("waiti 0");		/* lets them through again */
	enable(WATCHDOG);
	put(TIMER_ON, 0); put(TIMER_NOW_ON, 0);
}
/* the old events go first and then we look whether there is something, so nothing gets lost */
void rest(uint32_t us)
{
	uint32_t from = get(CLOCK);
	put(MBOX_INT, get(MBOX_INT));
	put(MAC_WANTED2, FRAME_EVENTS); put(MAC_ON, 1);		/* a reset of the radio clears them */
	put(MAC_EVENTS2, get(MAC_EVENTS2)); put(MAC_EVENTS, get(MAC_EVENTS));
	start(us);
	if (!station_quiet() || !mbox_quiet() || !mbox_idle()) return;
	stop(ALL);
	rest_counts.n++; rest_counts.us += get(CLOCK) - from;
}
/* the microsecond clock stands still while the MAC sleeps and is right again afterwards */
void doze(uint32_t us)
{
	uint32_t from;
	put(MBOX_INT, get(MBOX_INT));
	if (!mbox_quiet() || !mbox_idle()) return;
	rom_power_state(3);
	from = start(us);		/* before, it would keep its old value */
	stop(FROM_MBOX | FROM_TIMER);
	rest_counts.dozes++; rest_counts.ticks += get(TIMER_NOW) - from; from = get(TIMER_NOW);
	rom_power_state(1);
	rest_counts.wake_ticks += get(TIMER_NOW) - from;
}
