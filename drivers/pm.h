#ifndef PM_H
#define PM_H

#include <stdbool.h>
#include <stdint.h>

/* Return codes */
#define PM_OK          0
#define PM_EINVAL     (-1)   /* bad clock bit, or disable without a matching enable */
#define PM_EBUSY      (-2)   /* STOP refused: a DMA transfer is running              */
#define PM_ENOWAKE    (-3)   /* STOP refused: nothing could wake the CPU up again    */
#define PM_ETIMEDOUT  (-4)   /* nothing woke the CPU before the timeout              */

typedef enum {
    PM_SLEEP,   /* CPU halted, all enabled clocks keep running     */
    PM_STOP     /* CPU halted, only wake-source clocks keep running */
} pm_mode_t;

void pm_init(void);          /* call after the peripheral drivers are initialised */

/* Reference-counted clock gating: the clock runs while at least one user wants it. */
int  pm_clk_enable(uint32_t clk_bit);       /* PMU_CLK_TIMER, PMU_CLK_DMA */
int  pm_clk_disable(uint32_t clk_bit);

/* Choose which peripheral clocks stay alive in STOP so they can raise a wake-up IRQ. */
int  pm_set_wake_source(uint32_t clk_bit, bool enable);

/* Halt the CPU until an interrupt arrives. The interrupt handler has already run
 * when this returns. Use PM_WAIT_FOREVER (or any timeout in ms). */
#define PM_WAIT_FOREVER 0xFFFFFFFFu
int  pm_enter(pm_mode_t mode, uint32_t timeout_ms);

int      pm_state(void);        /* PMU_STATE_RUN / SLEEP / STOP */
uint32_t pm_wake_count(void);

#endif
