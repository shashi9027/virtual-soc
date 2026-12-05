#include "timer_model.h"
#include "intc.h"
#include "mmio.h"
#include "pmu_model.h"
#include "soc_regs.h"
#include <pthread.h>
#include <stdbool.h>
#include <time.h>

static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  cv;                 /* uses CLOCK_MONOTONIC */
static pthread_t       tid;
static bool            running, quit;

static uint32_t       ctrl, load, status;
static struct timespec deadline;
static bool           gated;               /* clock is off: counting is frozen   */
static long long      frozen_ns;           /* time left when the clock was gated */

static void now_ts(struct timespec *t) { clock_gettime(CLOCK_MONOTONIC, t); }

static void add_ns(struct timespec *t, long long ns)
{
    t->tv_sec  += ns / 1000000000LL;
    t->tv_nsec += (long)(ns % 1000000000LL);
    if (t->tv_nsec >= 1000000000L) { t->tv_sec++; t->tv_nsec -= 1000000000L; }
}

static void add_us(struct timespec *t, uint32_t us) { add_ns(t, (long long)us * 1000); }

static int cmp_ts(const struct timespec *a, const struct timespec *b)
{
    if (a->tv_sec != b->tv_sec) return a->tv_sec < b->tv_sec ? -1 : 1;
    if (a->tv_nsec != b->tv_nsec) return a->tv_nsec < b->tv_nsec ? -1 : 1;
    return 0;
}

static uint32_t timer_rd(uint32_t off, void *ctx)
{
    (void)ctx;
    if (!pmu_clock_on(PMU_CLK_TIMER)) { pmu_note_gated_access(); return 0; }

    uint32_t v = 0;
    pthread_mutex_lock(&lk);
    switch (off) {
    case TIMER_CTRL:   v = ctrl;   break;
    case TIMER_LOAD:   v = load;   break;
    case TIMER_STATUS: v = status; break;
    case TIMER_VALUE:
        if (ctrl & TIMER_CTRL_ENABLE) {
            struct timespec n; now_ts(&n);
            if (cmp_ts(&deadline, &n) > 0) {
                long long ns = (deadline.tv_sec - n.tv_sec) * 1000000000LL
                             + (deadline.tv_nsec - n.tv_nsec);
                v = (uint32_t)(ns / 1000);
            }
        }
        break;
    }
    pthread_mutex_unlock(&lk);
    return v;
}

static void timer_wr(uint32_t off, uint32_t val, void *ctx)
{
    (void)ctx;
    if (!pmu_clock_on(PMU_CLK_TIMER)) { pmu_note_gated_access(); return; }  /* write is lost */

    pthread_mutex_lock(&lk);
    switch (off) {
    case TIMER_LOAD:
        load = val;
        break;
    case TIMER_CTRL: {
        bool was_on = ctrl & TIMER_CTRL_ENABLE;
        ctrl = val & (TIMER_CTRL_ENABLE | TIMER_CTRL_PERIODIC | TIMER_CTRL_IRQ_EN);
        if ((ctrl & TIMER_CTRL_ENABLE) && load == 0)
            ctrl &= ~TIMER_CTRL_ENABLE;                 /* period 0: refuse */
        if ((ctrl & TIMER_CTRL_ENABLE) && !was_on) {    /* start counting   */
            now_ts(&deadline);
            add_us(&deadline, load);
        }
        break;
    }
    case TIMER_STATUS:
        status &= ~val;                                  /* write-1-to-clear */
        break;
    }
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
}

/* Clock gating: freeze the countdown, and resume with the same time left. */
static void timer_clk_listener(uint32_t mask)
{
    bool off = !(mask & PMU_CLK_TIMER);

    pthread_mutex_lock(&lk);
    if (!running) { pthread_mutex_unlock(&lk); return; }
    if (off && !gated) {
        gated = true;
        if (ctrl & TIMER_CTRL_ENABLE) {
            struct timespec n; now_ts(&n);
            frozen_ns = 0;
            if (cmp_ts(&deadline, &n) > 0)
                frozen_ns = (deadline.tv_sec - n.tv_sec) * 1000000000LL
                          + (deadline.tv_nsec - n.tv_nsec);
        }
    } else if (!off && gated) {
        gated = false;
        if (ctrl & TIMER_CTRL_ENABLE) {
            now_ts(&deadline);
            add_ns(&deadline, frozen_ns);
        }
    }
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
}

/* The timer "hardware": waits for the deadline, sets EXPIRED, raises the IRQ */
static void *timer_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&lk);
    while (!quit) {
        if (!(ctrl & TIMER_CTRL_ENABLE) || gated) {
            pthread_cond_wait(&cv, &lk);
            continue;
        }
        pthread_cond_timedwait(&cv, &lk, &deadline);
        if (quit) break;
        if (gated) continue;
        struct timespec n; now_ts(&n);
        if ((ctrl & TIMER_CTRL_ENABLE) && cmp_ts(&n, &deadline) >= 0) {
            status |= TIMER_STATUS_EXPIRED;
            if (ctrl & TIMER_CTRL_IRQ_EN) intc_raise(IRQ_TIMER);
            if (ctrl & TIMER_CTRL_PERIODIC) {
                add_us(&deadline, load);                 /* no drift */
                if (cmp_ts(&deadline, &n) <= 0) {        /* fell behind: skip */
                    deadline = n;
                    add_us(&deadline, load);
                }
            } else {
                ctrl &= ~TIMER_CTRL_ENABLE;              /* one-shot done */
            }
        }
    }
    pthread_mutex_unlock(&lk);
    return NULL;
}

void timer_model_init(void)
{
    pthread_condattr_t at;
    pthread_condattr_init(&at);
    pthread_condattr_setclock(&at, CLOCK_MONOTONIC);
    pthread_cond_init(&cv, &at);
    pthread_condattr_destroy(&at);

    pthread_mutex_lock(&lk);
    ctrl = load = status = 0;
    gated = false;
    frozen_ns = 0;
    quit = false;
    running = true;
    pthread_mutex_unlock(&lk);

    mmio_register(TIMER_BASE, PERIPH_SIZE, timer_rd, timer_wr, NULL);
    pthread_create(&tid, NULL, timer_thread, NULL);
    pmu_add_clock_listener(timer_clk_listener);
}

void timer_model_shutdown(void)
{
    pthread_mutex_lock(&lk);
    if (!running) { pthread_mutex_unlock(&lk); return; }
    quit = true;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
    pthread_join(tid, NULL);

    pthread_mutex_lock(&lk);
    running = false;                  /* from now on the clock listener ignores calls */
    pthread_mutex_unlock(&lk);
    pthread_cond_destroy(&cv);
}
