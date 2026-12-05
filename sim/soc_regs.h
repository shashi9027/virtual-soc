#ifndef SOC_REGS_H
#define SOC_REGS_H

#include <stdint.h>

/* Memory map */
#define SRAM_BASE     0x20000000u
#define SRAM_SIZE     (64u * 1024u)

#define INTC_BASE     0x40000000u
#define TIMER_BASE    0x40001000u
#define DMA_BASE      0x40002000u
#define PMU_BASE      0x40003000u

#define PERIPH_SIZE   0x1000u

/* IRQ numbers */
#define IRQ_TIMER     0
#define IRQ_DMA       1
#define IRQ_COUNT     8

#endif
