#ifndef TIMER_DRV_H
#define TIMER_DRV_H

#include <stdint.h>

typedef void (*timer_cb_t)(void *arg);

void     timer_drv_init(void);   /* hooks IRQ_TIMER; call after irq_init() */
int      timer_start_oneshot(uint32_t us, timer_cb_t cb, void *arg);
int      timer_start_periodic(uint32_t us, timer_cb_t cb, void *arg);
void     timer_stop(void);
uint32_t timer_remaining_us(void);
uint32_t timer_tick_count(void);

#endif
