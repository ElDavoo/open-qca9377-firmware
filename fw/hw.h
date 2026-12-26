/* SPDX-License-Identifier: MIT */
/* Processor and mailbox hardware of the QCA9377, see HARDWARE.md */
#ifndef HW_H
#define HW_H
#include <stddef.h>
#include <stdint.h>
#define REG(a) (*(volatile uint32_t *)(a))
#ifdef __XTENSA__
static inline void barrier(void) { __asm__ volatile("memw"); }
static inline void put(uint32_t a, uint32_t v) { REG(a) = v; barrier(); }
static inline uint32_t get(uint32_t a) { barrier(); return REG(a); }
static inline uint32_t cycles(void) { uint32_t c; __asm__ volatile("rsr %0, ccount" : "=a"(c)); return c; }
static inline uint32_t irq_off(void) { uint32_t ps; __asm__ volatile("rsil %0, 5" : "=a"(ps)); return ps; }
static inline void irq_on(void) { __asm__ volatile("rsil a2, 0" ::: "a2"); }
static inline void irq_set(uint32_t ps) { __asm__ volatile("wsr %0, ps; rsync" :: "a"(ps)); }
#else			/* the tests on a PC bring their own */
uint32_t get(uint32_t a), cycles(void);
void put(uint32_t a, uint32_t v);
static inline void barrier(void) { }
static inline uint32_t irq_off(void) { return 0; }
static inline void irq_on(void) { }
static inline void irq_set(uint32_t ps) { (void)ps; }
#endif

/* Mailbox DMA: four mailboxes, two rings of descriptors each */
enum { MBOX = 0x8000 };
#define MBOX_TX_BASE(n) (MBOX + 0x18 + 0x10 * (n))	/* to the host */
#define MBOX_TX_CTL(n)  (MBOX + 0x1c + 0x10 * (n))
#define MBOX_RX_BASE(n) (MBOX + 0x20 + 0x10 * (n))	/* from the host */
#define MBOX_RX_CTL(n)  (MBOX + 0x24 + 0x10 * (n))
enum { MBOX_START = 2, MBOX_RESUME = 4 };
enum { MBOX_INT = MBOX + 0x58, MBOX_INT_ENABLE = MBOX + 0x5c };	/* 28 + n: sent, 24 + n: received; cleared by writing 1 */
struct desc { volatile uint32_t ctl; void *volatile buf; struct desc *volatile next; } __attribute__((aligned(16)));	/* 12 bytes, but none may lie across a multiple of 4 KB */
#define DESC_OWN  (1u << 31)				/* the hardware's turn */
#define DESC_END  (1u << 30)				/* end of the message */
#define DESC_ROOM(n) ((uint32_t)(n) << 12)
#define DESC_LEN(c) ((c) & 0xfff)

/* the ROM */
void *rom_memset(void *, int, uint32_t);
int rom_printf(const char *, ...);
#endif
