#include "../sim/mmio.h"
#include "../sim/soc_regs.h"
#include "../sim/intc.h"
#include "../sim/timer_model.h"
#include "../drivers/irq.h"
#include "../drivers/timer_drv.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#define WAIT_FOR_MS(ms, cond) do { for (int _i = 0; _i < (ms) && !(cond); _i++) usleep(1000); } while (0)

static volatile int cb_hits;
static void on_tick(void *arg) { (*(volatile int *)arg)++; cb_hits++; }

static long ms_since(const struct timespec *t0)
{
    struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n);
    return (n.tv_sec - t0->tv_sec) * 1000 + (n.tv_nsec - t0->tv_nsec) / 1000000;
}

int main(void)
{
    volatile int user_counter = 0;

    mmio_reset();
    intc_init();
    irq_init();
    timer_model_init();
    timer_drv_init();
    irq_global_enable();

    /* 1. One-shot fires exactly once, after about the requested time */
    struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
    assert(timer_start_oneshot(30000, on_tick, (void *)&user_counter) == 0);
    WAIT_FOR_MS(500, timer_tick_count() == 1);
    long dt = ms_since(&t0);
    assert(timer_tick_count() == 1);
    assert(dt >= 28 && dt < 500);
    usleep(80 * 1000);
    assert(timer_tick_count() == 1);                       /* did not repeat */
    assert(!(mmio_read32(TIMER_BASE + TIMER_CTRL) & TIMER_CTRL_ENABLE));
    printf("  ok: one-shot fired once after ~%ld ms\n", dt);

    /* 2. Periodic timer keeps ticking at the right rate */
    cb_hits = 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    assert(timer_start_periodic(10000, on_tick, (void *)&user_counter) == 0);
    WAIT_FOR_MS(1000, cb_hits >= 10);
    dt = ms_since(&t0);
    assert(cb_hits >= 10);
    assert(dt >= 95 && dt < 600);                          /* ~100 ms for 10 ticks */
    printf("  ok: periodic 10 ms: 10 ticks in %ld ms\n", dt);

    /* 3. VALUE register counts down while running */
    timer_start_oneshot(200000, NULL, NULL);
    uint32_t r1 = timer_remaining_us();
    usleep(50 * 1000);
    uint32_t r2 = timer_remaining_us();
    assert(r1 > r2 && r2 > 0 && r1 <= 200000);
    printf("  ok: remaining %u us -> %u us\n", r1, r2);

    /* 4. Stop prevents further interrupts */
    timer_start_periodic(5000, on_tick, (void *)&user_counter);
    usleep(30 * 1000);
    timer_stop();
    usleep(10 * 1000);                                     /* let any in-flight ISR finish */
    uint32_t frozen = timer_tick_count();
    usleep(60 * 1000);
    assert(timer_tick_count() == frozen);
    printf("  ok: stop halts the timer\n");

    /* 5. Period 0 is rejected */
    assert(timer_start_oneshot(0, NULL, NULL) == -1);
    printf("  ok: zero period rejected\n");

    timer_model_shutdown();
    intc_shutdown();
    printf("step 3: all timer tests passed\n");
    return 0;
}
