#include "pmu_model.h"
#include "intc.h"
#include "mmio.h"
#include "soc_regs.h"
#include <pthread.h>
#include <stdatomic.h>

#define MAX_LISTENERS 4

static pthread_mutex_t lk        = PTHREAD_MUTEX_INITIALIZER;  /* PMU registers   */
static pthread_mutex_t notify_lk = PTHREAD_MUTEX_INITIALIZER;  /* serialises listener calls */

static uint32_t clk_en = PMU_CLK_ALL, wake_clk, sleepdeep;
static int      state = PMU_STATE_RUN;
static uint32_t wake_count, gated_acc;
static atomic_uint active = PMU_CLK_ALL;       /* clocks really running (lock-free to read) */

static pmu_clock_listener_t listeners[MAX_LISTENERS];
static int nlisteners;

/* lock must be held */
static void recompute_locked(void)
{
    uint32_t m = (state == PMU_STATE_STOP) ? (clk_en & wake_clk) : clk_en;
    atomic_store(&active, m);
}

/* Call with no PMU lock held. Every listener always gets the newest mask. */
static void notify(void)
{
    pthread_mutex_lock(&notify_lk);
    uint32_t m = atomic_load(&active);
    for (int i = 0; i < nlisteners; i++) listeners[i](m);
    pthread_mutex_unlock(&notify_lk);
}

static uint32_t pmu_rd(uint32_t off, void *ctx)
{
    (void)ctx;
    uint32_t v = 0;
    pthread_mutex_lock(&lk);
    switch (off) {
    case PMU_CLK_EN:     v = clk_en;                    break;
    case PMU_SLEEPDEEP:  v = sleepdeep;                 break;
    case PMU_WAKE_CLK:   v = wake_clk;                  break;
    case PMU_STATUS:     v = (uint32_t)state;           break;
    case PMU_CLK_ACTIVE: v = atomic_load(&active);      break;
    case PMU_WAKE_COUNT: v = wake_count;                break;
    case PMU_GATED_ACC:  v = gated_acc;                 break;
    }
    pthread_mutex_unlock(&lk);
    return v;
}

static void pmu_wr(uint32_t off, uint32_t val, void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&lk);
    switch (off) {
    case PMU_CLK_EN:    clk_en    = val & PMU_CLK_ALL; break;
    case PMU_SLEEPDEEP: sleepdeep = val & 1u;          break;
    case PMU_WAKE_CLK:  wake_clk  = val & PMU_CLK_ALL; break;
    default: break;                                    /* the rest are read-only */
    }
    recompute_locked();
    pthread_mutex_unlock(&lk);
    notify();
}

bool pmu_clock_on(uint32_t clk_bit)   { return atomic_load(&active) & clk_bit; }
uint32_t pmu_active_clocks(void)      { return atomic_load(&active); }

void pmu_note_gated_access(void)
{
    pthread_mutex_lock(&lk);
    gated_acc++;
    pthread_mutex_unlock(&lk);
}

void pmu_add_clock_listener(pmu_clock_listener_t fn)
{
    pthread_mutex_lock(&notify_lk);
    int known = 0;
    for (int i = 0; i < nlisteners; i++) if (listeners[i] == fn) known = 1;
    if (!known && nlisteners < MAX_LISTENERS) listeners[nlisteners++] = fn;
    fn(atomic_load(&active));                    /* bring the newcomer up to date */
    pthread_mutex_unlock(&notify_lk);
}

void pmu_model_init(void)
{
    pthread_mutex_lock(&lk);
    clk_en = PMU_CLK_ALL;
    wake_clk = 0;
    sleepdeep = 0;
    state = PMU_STATE_RUN;
    wake_count = gated_acc = 0;
    recompute_locked();
    pthread_mutex_unlock(&lk);

    mmio_register(PMU_BASE, PERIPH_SIZE, pmu_rd, pmu_wr, NULL);
    notify();
}

int cpu_wfi(uint32_t timeout_ms)
{
    pthread_mutex_lock(&lk);
    state = sleepdeep ? PMU_STATE_STOP : PMU_STATE_SLEEP;
    recompute_locked();                          /* STOP gates every clock not in WAKE_CLK */
    pthread_mutex_unlock(&lk);
    notify();

    int rc = intc_wait_irq(timeout_ms);          /* the CPU is halted here */

    pthread_mutex_lock(&lk);
    state = PMU_STATE_RUN;
    if (rc == 0) wake_count++;
    recompute_locked();                          /* clocks come back before the ISR runs */
    pthread_mutex_unlock(&lk);
    notify();

    if (rc == 0) intc_wait_isr_done();           /* like hardware: ISR runs before the next instruction */
    return rc;
}
