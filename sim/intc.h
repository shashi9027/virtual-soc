#ifndef INTC_H
#define INTC_H

#include <stdint.h>
#include "intc_regs.h"

#define INTC_WAIT_FOREVER 0xFFFFFFFFu

/* Register the INTC on the bus and start the "CPU interrupt line" thread */
void intc_init(void);
void intc_shutdown(void);

/* Called by peripheral models to raise their interrupt line */
void intc_raise(int irq);

/* The CPU's interrupt vector: called (from the CPU thread) when an
 * enabled interrupt is pending and global interrupts are on. */
void intc_set_cpu_entry(void (*entry)(void));

/* Used by the CPU model's WFI (wait-for-interrupt):
 * intc_wait_irq()      blocks until an enabled IRQ is pending (even if global
 *                      interrupts are off, like a real WFI). 0 = woke, -1 = timeout.
 * intc_wait_isr_done() then waits until that interrupt has been serviced. */
int  intc_wait_irq(uint32_t timeout_ms);
void intc_wait_isr_done(void);

#endif
