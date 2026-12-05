#include "intc.h"
#include "mmio.h"
#include "soc_regs.h"
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <time.h>

static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  cv = PTHREAD_COND_INITIALIZER;
static pthread_t       cpu_tid;
static bool            running;
static bool            quit;
static bool            in_isr;             /* an ISR is executing right now */
static bool            wake_evt;           /* an enabled IRQ arrived since WFI began */

static uint32_t enable, pending, global;
static void (*cpu_entry)(void);

static uint32_t intc_rd(uint32_t off, void *ctx)
{
    (void)ctx;
    uint32_t v = 0;
    pthread_mutex_lock(&lk);
    switch (off) {
    case INTC_ENABLE:  v = enable;            break;
    case INTC_PENDING: v = pending;           break;
    case INTC_ACTIVE:  v = pending & enable;  break;
    case INTC_GLOBAL:  v = global;            break;
    }
    pthread_mutex_unlock(&lk);
    return v;
}

static void intc_wr(uint32_t off, uint32_t val, void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&lk);
    switch (off) {
    case INTC_ENABLE:
        enable = val & ((1u << IRQ_COUNT) - 1);
        if (pending & enable) wake_evt = true;
        break;
    case INTC_CLEAR:  pending &= ~val;                          break;
    case INTC_GLOBAL: global  = val & 1u;                       break;
    }
    pthread_cond_broadcast(&cv);   /* state changed: CPU thread re-checks */
    pthread_mutex_unlock(&lk);
}

void intc_raise(int irq)
{
    if (irq < 0 || irq >= IRQ_COUNT) return;
    pthread_mutex_lock(&lk);
    pending |= 1u << irq;
    if (enable & (1u << irq)) wake_evt = true;   /* a halted CPU wakes on the event itself */
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
}

void intc_set_cpu_entry(void (*entry)(void))
{
    pthread_mutex_lock(&lk);
    cpu_entry = entry;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
}

/* The "CPU": sleeps until an interrupt can be taken, then jumps to the vector */
static void *cpu_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&lk);
    while (!quit) {
        while (!quit && !(cpu_entry && global && (pending & enable)))
            pthread_cond_wait(&cv, &lk);
        if (quit) break;
        void (*fn)(void) = cpu_entry;
        in_isr = true;
        pthread_mutex_unlock(&lk);   /* run the ISR without holding the lock */
        fn();
        pthread_mutex_lock(&lk);
        in_isr = false;
        pthread_cond_broadcast(&cv); /* tell anyone waiting for the ISR to finish */
    }
    pthread_mutex_unlock(&lk);
    return NULL;
}

int intc_wait_irq(uint32_t timeout_ms)
{
    struct timespec ts;
    if (timeout_ms != INTC_WAIT_FOREVER) {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec  += timeout_ms / 1000u;
        ts.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    }

    int rc = 0;
    pthread_mutex_lock(&lk);
    wake_evt = false;                    /* only events from now on count */
    while (!(pending & enable) && !wake_evt) {
        if (timeout_ms == INTC_WAIT_FOREVER) {
            pthread_cond_wait(&cv, &lk);
        } else if (pthread_cond_timedwait(&cv, &lk, &ts) == ETIMEDOUT) {
            rc = ((pending & enable) || wake_evt) ? 0 : -1;
            break;
        }
    }
    pthread_mutex_unlock(&lk);
    return rc;
}

void intc_wait_isr_done(void)
{
    pthread_mutex_lock(&lk);
    while (!quit && cpu_entry && global && (in_isr || (pending & enable)))
        pthread_cond_wait(&cv, &lk);
    pthread_mutex_unlock(&lk);
}

void intc_init(void)
{
    pthread_mutex_lock(&lk);
    enable = pending = global = 0;
    cpu_entry = NULL;
    quit = false;
    in_isr = false;
    wake_evt = false;
    pthread_mutex_unlock(&lk);

    mmio_register(INTC_BASE, PERIPH_SIZE, intc_rd, intc_wr, NULL);
    pthread_create(&cpu_tid, NULL, cpu_thread, NULL);
    running = true;
}

void intc_shutdown(void)
{
    if (!running) return;
    pthread_mutex_lock(&lk);
    quit = true;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
    pthread_join(cpu_tid, NULL);
    running = false;
}
