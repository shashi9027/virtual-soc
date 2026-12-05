#ifndef TIMER_REGS_H
#define TIMER_REGS_H

/* Timer register offsets (from TIMER_BASE). Time unit is microseconds. */
#define TIMER_CTRL    0x00u  /* RW  see bits below                          */
#define TIMER_LOAD    0x04u  /* RW  period in microseconds                  */
#define TIMER_VALUE   0x08u  /* R   microseconds left in current period     */
#define TIMER_STATUS  0x0Cu  /* R/W1C bit0 = EXPIRED                        */

#define TIMER_CTRL_ENABLE    (1u << 0)
#define TIMER_CTRL_PERIODIC  (1u << 1)  /* 0 = one-shot, 1 = auto-reload    */
#define TIMER_CTRL_IRQ_EN    (1u << 2)  /* raise IRQ_TIMER on expiry        */

#define TIMER_STATUS_EXPIRED (1u << 0)

#endif
