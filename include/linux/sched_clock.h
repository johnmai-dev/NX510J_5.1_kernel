/* You shouldn't include this file. Use linux/sched_clock.h instead.
 * Temporary file until all asm/sched_clock.h users are gone
 */
<<<<<<<< HEAD:include/linux/sched_clock.h
#ifndef LINUX_SCHED_CLOCK
#define LINUX_SCHED_CLOCK

#ifdef CONFIG_GENERIC_SCHED_CLOCK
extern void sched_clock_postinit(void);
#else
static inline void sched_clock_postinit(void) { }
#endif

extern void setup_sched_clock(u32 (*read)(void), int bits, unsigned long rate);
extern void sched_clock_register(u64 (*read)(void), int bits,
				 unsigned long rate);

extern unsigned long long (*sched_clock_func)(void);

#endif
========
#include <linux/sched_clock.h>
>>>>>>>> upstream-v3.11:arch/arm/include/asm/sched_clock.h
