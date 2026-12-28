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
static void change(uint32_t a, uint32_t off, uint32_t on) { put(a, (get(a) & ~off) | on); }
static volatile uint32_t woken;
static uint32_t came(uint32_t what) { (void)what; woken = 1; return 2; }		/* 2: the ROM takes those of rom_irq_also() out of INTENABLE */
static inline void enable(uint32_t v) { __asm__ volatile("wsr %0, intenable; rsync" :: "a"(v)); }
/* the registers of the timer have its slow clock: with everything at once it still has the old time when it starts, and comes at once */
static void tick(void) { for (uint32_t n = 0; n < 2; n++) for (uint32_t t = get(TIMER_NOW); get(TIMER_NOW) == t;) ; }
/*
 * If the main loop stands still, the watchdog comes. The host then gets a record as after an exception, for which the ROM cares itself: 60 words, the address in 0x400804, and a signal through 0x8060. The
 * driver writes it to the log and starts us again.
 */
enum { WATCH_MODE = 0x830, WATCH_INTERRUPT = 6, WATCH_TIME = 0x838, SECOND = 32768, WATCH_AGAIN = 0x840, WATCHDOG = 1u << 30, RECORD = 0x400124 };
static uint32_t record[60];
uint32_t rest_crash(uint32_t what)
{
	record[1] = what;
	__asm__ volatile("rsr %0, epc1; rsr %1, epc2; rsr %2, epc3; rsr %3, epc4" : "=a"(record[4]), "=a"(record[5]), "=a"(record[6]), "=a"(record[7]));
	record[2] = what == 30 ? record[7] : record[4];		/* the watchdog has level 4 */
	put(WATCH_MODE, 0); enable(0);
	((void (*)(uint32_t *))get(RECORD))(record);
	for (;;) ;
}
/*
 * The whole chip asleep: crystal and all clocks but the slow one are off. It wants to when the processor waits while the radio sleeps, and asks with interrupt 29. The answer has to come from its handler,
 * and only if nothing is pending; then the processor has to go on waiting. After waking up comes interrupt 26.
 */
enum { PENDING = 0x844, NOTES = 0x1e << 24 | 1 << 20, STAY_AWAKE = 0x8d0, GATES = 0x124c, ANSWER = 0xa14, YES = 1 << 13, UP = 1 << 15, SETTLE = 0x103c, CRYSTAL_TIME = 0x1034, WANTS = 1 << 29, IS_UP = 1 << 26, UP_TIME = 330 };
struct { uint32_t asked, yes, up, never, late; } chip_counts;
static volatile uint32_t chip_sleeps;
uint32_t chip_stays;				/* 1: for measuring, the chip does not sleep */
static uint32_t chip_wants(uint32_t what)
{
	uint32_t p = get(PENDING);
	(void)what;
	chip_counts.asked++;
	put(PENDING, p & ~(1u << 28));
	/* the crystal needs its time to start again: if the timer comes before that it is not worth it, and the chip would get lost between sleeping and waking up */
	if ((get(TIMER_ON) & TIMER_USED) && (int32_t)(get(TIMER_AT) - get(TIMER_NOW)) <= (int32_t)(get(CRYSTAL_TIME) & 0xff) + 5) { chip_counts.late++; return 1; }
	if (p & ~NOTES) return 1;			/* something has come: it asks again or that wakes the processor */
	put(PENDING, 0);
	chip_counts.yes++; chip_sleeps = 1;
	change(GATES, 1 << 3, 1 << 1);
	put(STAY_AWAKE, 0);
	change(ANSWER, 0, YES);
	return 1;
}
static uint32_t chip_up(uint32_t what)
{
	(void)what;
	chip_counts.up++; chip_sleeps = 0;
	put(STAY_AWAKE, ~0u);
	change(SETTLE, 7 << 25, 0);
	change(PENDING, 1 << 13, 0);
	keep_restore();				/* only possible now, before we say that we are up */
	change(GATES, 1 << 1, 1 << 3);
	change(SETTLE, 0, 7 << 25);
	change(ANSWER, 0, UP);
	return 1;
}
void rest_watch(void) { static uint32_t last; if (get(CLOCK) - last > 100000) { last = get(CLOCK); put(WATCH_AGAIN, 1); } }
void rest_start(void)
{
	enable(0);
	for (uint32_t n = 2; n <= 8; n++) if (ALL >> n & 1) { rom_irq_attach(n, came, 0); rom_irq_also(n, ALL); }
	put(MBOX_INT_ENABLE, 0xff000000);
	rom_irq_attach(30, rest_crash, 30);
	rom_irq_attach(29, chip_wants, 0); rom_irq_attach(26, chip_up, 0);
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
	woken = 0;
	irq_off();				/* what comes before we stop has to wake us too */
	enable(what | WATCHDOG);
	do { __asm__ volatile("waiti 0"); irq_off(); } while (!woken);	/* lets them through again. The chip's question whether it may sleep ends it, too: then we have to go on waiting */
	enable(chip_sleeps ? IS_UP | WATCHDOG : WATCHDOG);
	irq_on();
	/* what wakes the chip can be here before interrupt 26 */
	for (uint32_t t = get(TIMER_NOW); chip_sleeps && get(TIMER_NOW) - t < UP_TIME;) ;
	enable(WATCHDOG);
	if (chip_sleeps) { chip_sleeps = 0; chip_counts.never++; put(STAY_AWAKE, ~0u); change(GATES, 1 << 1, 1 << 3); }		/* it did not sleep, and may not any more */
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
/* the microsecond clock stands still while the MAC sleeps and is right again afterwards. The whole chip sleeps meanwhile, too */
void doze(uint32_t us)
{
	uint32_t from;
	if (!mbox_quiet() || !mbox_idle() || !keep_save()) return;
	put(MAC_ON, 0); put(PENDING, 0);	/* what is pending there would keep the chip awake; before we look for messages, so none gets lost */
	put(MBOX_INT, get(MBOX_INT));
	if (!mbox_quiet() || !mbox_idle()) { keep_on(); return; }
	rom_power_state(3);
	from = start(us);		/* before, it would keep its old value */
	stop(FROM_MBOX | FROM_TIMER | (chip_stays || !keep_ready() ? 0 : WANTS | IS_UP));
	rest_counts.dozes++; rest_counts.ticks += get(TIMER_NOW) - from; from = get(TIMER_NOW);
	rom_power_state(1);
	keep_on();
	rest_counts.wake_ticks += get(TIMER_NOW) - from;
}
