#include "timer_drv.h"
#include "irq.h"
#include "mmio.h"
#include "soc_regs.h"
#include "timer_regs.h"

static timer_cb_t cb_fn;
static void      *cb_arg;
static volatile uint32_t ticks;

static void timer_isr(int irq, void *arg)
{
    (void)irq; (void)arg;
    mmio_write32(TIMER_BASE + TIMER_STATUS, TIMER_STATUS_EXPIRED);  /* ack */
    ticks++;
    if (cb_fn) cb_fn(cb_arg);
}

void timer_drv_init(void)
{
    cb_fn = 0; cb_arg = 0; ticks = 0;
    mmio_write32(TIMER_BASE + TIMER_CTRL, 0);
    mmio_write32(TIMER_BASE + TIMER_STATUS, TIMER_STATUS_EXPIRED);
    irq_register(IRQ_TIMER, timer_isr, 0);
    irq_enable(IRQ_TIMER);
}

static int start(uint32_t us, timer_cb_t cb, void *arg, uint32_t mode)
{
    if (us == 0) return -1;
    mmio_write32(TIMER_BASE + TIMER_CTRL, 0);          /* stop first */
    cb_fn = cb; cb_arg = arg;
    mmio_write32(TIMER_BASE + TIMER_LOAD, us);
    mmio_write32(TIMER_BASE + TIMER_CTRL,
                 TIMER_CTRL_ENABLE | TIMER_CTRL_IRQ_EN | mode);
    return 0;
}

int timer_start_oneshot(uint32_t us, timer_cb_t cb, void *arg)
{ return start(us, cb, arg, 0); }

int timer_start_periodic(uint32_t us, timer_cb_t cb, void *arg)
{ return start(us, cb, arg, TIMER_CTRL_PERIODIC); }

void timer_stop(void)
{ mmio_write32(TIMER_BASE + TIMER_CTRL, 0); }

uint32_t timer_remaining_us(void)
{ return mmio_read32(TIMER_BASE + TIMER_VALUE); }

uint32_t timer_tick_count(void)
{ return ticks; }
