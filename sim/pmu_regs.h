#ifndef PMU_REGS_H
#define PMU_REGS_H

/* Power / clock unit register offsets (from PMU_BASE) */
#define PMU_CLK_EN      0x00u  /* RW  bit n = clock to peripheral n is enabled       */
#define PMU_SLEEPDEEP   0x04u  /* RW  bit0: next WFI enters STOP (0 = plain SLEEP)    */
#define PMU_WAKE_CLK    0x08u  /* RW  clocks that keep running during STOP           */
#define PMU_STATUS      0x0Cu  /* R   0 = RUN, 1 = SLEEP, 2 = STOP                   */
#define PMU_CLK_ACTIVE  0x10u  /* R   clocks actually running right now              */
#define PMU_WAKE_COUNT  0x14u  /* R   number of wake-ups from SLEEP/STOP             */
#define PMU_GATED_ACC   0x18u  /* R   accesses to peripherals whose clock is off     */

/* Peripheral clock bits (the interrupt controller and SRAM are always clocked) */
#define PMU_CLK_TIMER   (1u << 0)
#define PMU_CLK_DMA     (1u << 1)
#define PMU_CLK_ALL     (PMU_CLK_TIMER | PMU_CLK_DMA)

#define PMU_STATE_RUN    0
#define PMU_STATE_SLEEP  1
#define PMU_STATE_STOP   2

#endif
