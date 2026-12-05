#ifndef INTC_REGS_H
#define INTC_REGS_H

/* Interrupt controller register offsets (from INTC_BASE) */
#define INTC_ENABLE   0x00u  /* RW  bit n = IRQ n enabled                */
#define INTC_PENDING  0x04u  /* R   bit n = IRQ n raised by a peripheral */
#define INTC_CLEAR    0x08u  /* W1C write 1 to clear pending bit n       */
#define INTC_ACTIVE   0x0Cu  /* R   PENDING & ENABLE                     */
#define INTC_GLOBAL   0x10u  /* RW  bit0 = CPU accepts interrupts        */

#endif
