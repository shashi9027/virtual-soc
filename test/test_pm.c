#include "../sim/mmio.h"
#include "../sim/soc_regs.h"
#include "../sim/intc.h"
#include "../sim/pmu_model.h"
#include "../sim/timer_model.h"
#include "../sim/dma_model.h"
#include "../drivers/irq.h"
#include "../drivers/timer_drv.h"
#include "../drivers/dma_drv.h"
#include "../drivers/pm.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#define WAIT_FOR_MS(ms, cond) do { for (int _i = 0; _i < (ms) && !(cond); _i++) usleep(1000); } while (0)

static atomic_int ticks_cb, dma_cb;

static void on_tick(void *arg) { (void)arg; atomic_fetch_add(&ticks_cb, 1); }
static void on_dma(int status, void *arg) { (void)arg; assert(status == DMA_OK); atomic_fetch_add(&dma_cb, 1); }

static long ms_since(const struct timespec *t0)
{
    struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n);
    return (n.tv_sec - t0->tv_sec) * 1000 + (n.tv_nsec - t0->tv_nsec) / 1000000;
}

static void fill(uint32_t addr, uint32_t words, uint32_t seed)
{
    for (uint32_t i = 0; i < words; i++) mmio_write32(addr + 4 * i, seed + i);
}

static int check(uint32_t addr, uint32_t words, uint32_t seed)
{
    for (uint32_t i = 0; i < words; i++)
        if (mmio_read32(addr + 4 * i) != seed + i) return 0;
    return 1;
}

/* Watches the PMU from a second thread while the CPU is stopped. */
static atomic_int  watch_run, seen_stop;
static atomic_uint active_in_stop;
static void *watcher(void *arg)
{
    (void)arg;
    while (atomic_load(&watch_run)) {
        uint32_t s1 = mmio_read32(PMU_BASE + PMU_STATUS);
        uint32_t a  = mmio_read32(PMU_BASE + PMU_CLK_ACTIVE);
        uint32_t s2 = mmio_read32(PMU_BASE + PMU_STATUS);
        if (s1 == PMU_STATE_STOP && s2 == PMU_STATE_STOP) {
            atomic_store(&active_in_stop, a);
            atomic_store(&seen_stop, 1);
        }
        usleep(300);
    }
    return NULL;
}

int main(void)
{
    mmio_reset();
    intc_init();
    irq_init();
    pmu_model_init();
    timer_model_init();
    dma_model_init();
    timer_drv_init();
    dma_drv_init();
    pm_init();
    irq_global_enable();

    /* 1. Gating the timer clock freezes a periodic timer and blocks its registers */
    timer_start_periodic(5000, on_tick, NULL);
    WAIT_FOR_MS(1000, atomic_load(&ticks_cb) >= 3);
    assert(atomic_load(&ticks_cb) >= 3);
    assert(pm_clk_disable(PMU_CLK_TIMER) == PM_OK);
    usleep(30 * 1000);                                        /* let an in-flight tick finish */
    int frozen = atomic_load(&ticks_cb);
    usleep(100 * 1000);
    assert(atomic_load(&ticks_cb) == frozen);                 /* no ticks while gated */
    uint32_t g0 = mmio_read32(PMU_BASE + PMU_GATED_ACC);
    assert(mmio_read32(TIMER_BASE + TIMER_LOAD) == 0);        /* reads return 0   */
    mmio_write32(TIMER_BASE + TIMER_LOAD, 1234);              /* writes are lost  */
    assert(mmio_read32(PMU_BASE + PMU_GATED_ACC) >= g0 + 2);
    assert(pm_clk_enable(PMU_CLK_TIMER) == PM_OK);
    WAIT_FOR_MS(1000, atomic_load(&ticks_cb) >= frozen + 3);
    assert(atomic_load(&ticks_cb) >= frozen + 3);             /* ticking again */
    assert(mmio_read32(TIMER_BASE + TIMER_LOAD) == 5000);     /* the lost write really was lost */
    timer_stop();
    usleep(30 * 1000);
    printf("  ok: timer clock gated: ticks frozen, registers dead; resumed after ungate\n");

    /* 1b. A one-shot keeps its remaining time across a gate/ungate */
    int base = atomic_load(&ticks_cb);
    struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
    timer_start_oneshot(200000, on_tick, NULL);
    usleep(20 * 1000);
    long before_ms = ms_since(&t0);
    assert(atomic_load(&ticks_cb) == base);
    assert(pm_clk_disable(PMU_CLK_TIMER) == PM_OK);
    usleep(300 * 1000);                                       /* longer than the whole period */
    assert(atomic_load(&ticks_cb) == base);                   /* would have fired if the clock ran */
    struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1);
    assert(pm_clk_enable(PMU_CLK_TIMER) == PM_OK);
    WAIT_FOR_MS(2000, atomic_load(&ticks_cb) == base + 1);
    long after_ms = ms_since(&t1);
    assert(atomic_load(&ticks_cb) == base + 1);
    assert(after_ms >= 200 - before_ms - 15);                 /* only the remaining time was left */
    usleep(50 * 1000);
    assert(atomic_load(&ticks_cb) == base + 1);               /* fired exactly once */
    printf("  ok: one-shot paused for 300 ms, then fired after the remaining ~%ld ms\n", after_ms);

    /* 2. Gating the DMA clock pauses a transfer in place */
    fill(SRAM_BASE + 0x0000, 8192, 0x77000000u);
    int d_base = atomic_load(&dma_cb);
    assert(dma_copy_async(SRAM_BASE + 0x8000, SRAM_BASE + 0x0000, 0x8000, on_dma, NULL) == DMA_OK);
    usleep(3 * 1000);
    assert(pm_clk_disable(PMU_CLK_DMA) == PM_OK);
    usleep(20 * 1000);                                        /* any burst in flight finishes */
    assert(atomic_load(&dma_cb) == d_base);
    assert(mmio_read32(SRAM_BASE + SRAM_SIZE - 4) == 0);      /* end of destination not reached yet */
    usleep(100 * 1000);
    assert(atomic_load(&dma_cb) == d_base && !dma_is_idle()); /* still paused, still busy */
    assert(mmio_read32(SRAM_BASE + SRAM_SIZE - 4) == 0);
    assert(pm_clk_enable(PMU_CLK_DMA) == PM_OK);
    WAIT_FOR_MS(3000, atomic_load(&dma_cb) == d_base + 1);
    assert(atomic_load(&dma_cb) == d_base + 1);
    assert(check(SRAM_BASE + 0x8000, 8192, 0x77000000u));
    printf("  ok: DMA paused with its clock off, finished correctly after ungate\n");

    /* 3. SLEEP: the CPU halts until the timer interrupt, and the ISR has run on return */
    base = atomic_load(&ticks_cb);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    timer_start_oneshot(50000, on_tick, NULL);
    int rc = pm_enter(PM_SLEEP, 2000);
    long dt = ms_since(&t0);
    assert(rc == PM_OK);
    assert(atomic_load(&ticks_cb) == base + 1);               /* ISR completed before pm_enter returned */
    assert(dt >= 48);
    assert(pm_state() == PMU_STATE_RUN);
    assert(pm_wake_count() == 1);
    printf("  ok: SLEEP lasted ~%ld ms, woke on timer IRQ, handler already ran\n", dt);

    /* 4. SLEEP while the DMA works: the classic "CPU naps, DMA moves the data" */
    fill(SRAM_BASE + 0x0000, 1024, 0xA5000000u);
    d_base = atomic_load(&dma_cb);
    assert(dma_copy_async(SRAM_BASE + 0x4000, SRAM_BASE + 0x0000, 4096, on_dma, NULL) == DMA_OK);
    assert(pm_enter(PM_SLEEP, 2000) == PM_OK);
    assert(atomic_load(&dma_cb) == d_base + 1);
    assert(check(SRAM_BASE + 0x4000, 1024, 0xA5000000u));
    assert(pm_wake_count() == 2);
    printf("  ok: CPU slept while DMA copied 4 KB, woke on DMA-done IRQ\n");

    /* 5. STOP mode: rules, then a real stop */
    WAIT_FOR_MS(500, dma_is_idle());
    assert(dma_copy_async(SRAM_BASE + 0x4000, SRAM_BASE + 0x0000, 4096, on_dma, NULL) == DMA_OK);
    assert(pm_enter(PM_STOP, 100) == PM_EBUSY);               /* DMA is running */
    WAIT_FOR_MS(1000, dma_is_idle());
    assert(dma_is_idle());
    usleep(20 * 1000);

    assert(pm_enter(PM_STOP, 100) == PM_ENOWAKE);             /* no wake source chosen */
    assert(pm_set_wake_source(PMU_CLK_TIMER, true) == PM_OK);
    irq_disable(IRQ_TIMER);
    assert(pm_enter(PM_STOP, 100) == PM_ENOWAKE);             /* its IRQ is masked: still no way out */
    irq_enable(IRQ_TIMER);

    clock_gettime(CLOCK_MONOTONIC, &t0);
    assert(pm_enter(PM_STOP, 50) == PM_ETIMEDOUT);            /* valid, but nothing fires */
    dt = ms_since(&t0);
    assert(dt >= 48);
    assert(pm_state() == PMU_STATE_RUN);
    assert(mmio_read32(PMU_BASE + PMU_CLK_ACTIVE) == PMU_CLK_ALL);   /* clocks restored */
    assert(pm_wake_count() == 2);                             /* a timeout is not a wake-up */
    printf("  ok: STOP refused when DMA busy / no wake source; timeout path restores clocks\n");

    pthread_t th;
    atomic_store(&watch_run, 1);
    pthread_create(&th, NULL, watcher, NULL);
    base = atomic_load(&ticks_cb);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    timer_start_oneshot(80000, on_tick, NULL);
    rc = pm_enter(PM_STOP, 3000);
    dt = ms_since(&t0);
    atomic_store(&watch_run, 0);
    pthread_join(th, NULL);
    assert(rc == PM_OK);
    assert(dt >= 78);
    assert(atomic_load(&ticks_cb) == base + 1);
    assert(atomic_load(&seen_stop));
    assert(atomic_load(&active_in_stop) == PMU_CLK_TIMER);    /* only the wake source ran: DMA clock was off */
    assert(mmio_read32(PMU_BASE + PMU_CLK_ACTIVE) == PMU_CLK_ALL);
    assert(pm_wake_count() == 3);
    printf("  ok: STOP lasted ~%ld ms; only the timer clock ran; timer IRQ woke the CPU\n", dt);

    /* DMA works again after STOP */
    fill(SRAM_BASE + 0x1000, 64, 0x3C3C0000u);
    assert(dma_copy_sync(SRAM_BASE + 0x5000, SRAM_BASE + 0x1000, 256, 1000) == DMA_OK);
    assert(check(SRAM_BASE + 0x5000, 64, 0x3C3C0000u));
    printf("  ok: DMA clock back after STOP, copy works\n");

    /* 6. Clock gating is reference counted */
    assert(pm_clk_enable(PMU_CLK_TIMER) == PM_OK);            /* 1 -> 2 */
    assert(pm_clk_disable(PMU_CLK_TIMER) == PM_OK);           /* 2 -> 1: still on */
    assert(mmio_read32(PMU_BASE + PMU_CLK_ACTIVE) & PMU_CLK_TIMER);
    assert(pm_clk_disable(PMU_CLK_TIMER) == PM_OK);           /* 1 -> 0: off */
    assert(!(mmio_read32(PMU_BASE + PMU_CLK_ACTIVE) & PMU_CLK_TIMER));
    assert(pm_clk_disable(PMU_CLK_TIMER) == PM_EINVAL);       /* more disables than enables */
    assert(pm_clk_enable(PMU_CLK_TIMER) == PM_OK);            /* 0 -> 1: on again */
    assert(mmio_read32(PMU_BASE + PMU_CLK_ACTIVE) & PMU_CLK_TIMER);
    assert(pm_clk_enable(0x80) == PM_EINVAL);                 /* no such clock */
    printf("  ok: reference-counted clock enable/disable\n");

    timer_model_shutdown();
    dma_model_shutdown();
    intc_shutdown();
    printf("step 6: all power management tests passed\n");
    return 0;
}
