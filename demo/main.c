/*
 * Virtual SoC demo: a low-power sensor logger.
 *
 *   timer (every 5 ms) --IRQ--> ISR stores a sensor reading in RAM buffer A or B
 *   buffer full        --------> main loop powers up the DMA and starts a copy
 *                                to the "log" area (the CPU is free meanwhile)
 *   DMA done           --IRQ--> main loop powers the DMA down again
 *   nothing to do      --------> CPU sleeps: SLEEP while a DMA copy runs,
 *                                STOP (only the timer clock alive) otherwise
 *
 * At the end every logged sample is checked against the value that should
 * have been produced, and the time spent asleep is reported.
 */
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
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#define SAMPLE_PERIOD_US  5000
#define BATCH_SAMPLES     64
#define BATCH_BYTES       (BATCH_SAMPLES * 4)
#define NBATCH            6

#define BUF(i)    (SRAM_BASE + 0x0000u + (uint32_t)(i) * 0x100u)   /* two ping-pong buffers */
#define LOG_BASE  (SRAM_BASE + 0x1000u)                            /* the "log" area        */

/* a made-up sensor: any deterministic function lets us verify the data later */
static uint32_t sensor_value(uint32_t n) { return 2000u + (n * 37u) % 101u; }

/* ---- shared between the interrupt side and the main loop ---- */
static atomic_int  full_buf = -1;     /* index of a full buffer waiting for the DMA, or -1 */
static atomic_int  dma_done;          /* set by the DMA callback                           */
static atomic_uint samples_taken;
static atomic_uint overruns;          /* buffer filled before the previous one was drained */

/* Timer interrupt: take one sample. Touches only interrupt-side state plus the flags above. */
static void on_sample(void *arg)
{
    (void)arg;
    static uint32_t n, fill;
    static int cur;

    mmio_write32(BUF(cur) + 4 * fill, sensor_value(n));
    n++; fill++;
    atomic_store(&samples_taken, n);

    if (fill == BATCH_SAMPLES) {
        fill = 0;
        if (atomic_load(&full_buf) >= 0) atomic_fetch_add(&overruns, 1);   /* main was too slow */
        atomic_store(&full_buf, cur);
        cur ^= 1;
    }
}

static void on_dma(int status, void *arg)
{
    (void)arg;
    if (status == DMA_OK) atomic_store(&dma_done, 1);
}

/* ---- small helpers ---- */
static struct timespec t_start;

static double now_ms(void)
{
    struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n);
    return (n.tv_sec - t_start.tv_sec) * 1000.0 + (n.tv_nsec - t_start.tv_nsec) / 1e6;
}

#define LOG(...) do { printf("[%7.1f ms] ", now_ms()); printf(__VA_ARGS__); printf("\n"); } while (0)

int main(void)
{
    clock_gettime(CLOCK_MONOTONIC, &t_start);

    /* --- boot: bring up the SoC and its drivers --- */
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

    pm_clk_disable(PMU_CLK_DMA);                 /* the DMA stays powered down until needed */
    pm_set_wake_source(PMU_CLK_TIMER, true);     /* the timer may wake us from STOP         */

    printf("== virtual SoC demo: %d batches x %d samples, one sample every %d ms ==\n",
           NBATCH, BATCH_SAMPLES, SAMPLE_PERIOD_US / 1000);
    LOG("boot done: DMA clock off, timer is the STOP wake source");
    timer_start_periodic(SAMPLE_PERIOD_US, on_sample, NULL);

    int    started = 0, logged = 0;
    bool   dma_busy = false;
    double ms_sleep = 0, ms_stop = 0;

    /* --- main loop: the classic  disable-IRQs / check / WFI / enable-IRQs  pattern --- */
    while (logged < NBATCH) {
        irq_global_disable();                                    /* like "cpsid i" */

        if (atomic_exchange(&dma_done, 0)) {                     /* a log write finished */
            pm_clk_disable(PMU_CLK_DMA);
            dma_busy = false;
            logged++;
            LOG("batch %d logged (DMA done)  -> DMA clock off", logged - 1);
        } else if (atomic_load(&full_buf) >= 0 && !dma_busy) {   /* a buffer is ready to save */
            int fb = atomic_exchange(&full_buf, -1);
            pm_clk_enable(PMU_CLK_DMA);                          /* power up before touching it */
            int rc = dma_copy_async(LOG_BASE + (uint32_t)started * BATCH_BYTES, BUF(fb),
                                    BATCH_BYTES, on_dma, NULL);
            if (rc != DMA_OK) { fprintf(stderr, "DMA submit failed: %d\n", rc); return 1; }
            dma_busy = true;
            LOG("batch %d full (buffer %c)    -> DMA clock on, copying %d bytes to log slot %d",
                started, 'A' + fb, BATCH_BYTES, started);
            started++;
        } else {                                                 /* nothing to do: sleep */
            pm_mode_t mode = dma_busy ? PM_SLEEP : PM_STOP;      /* STOP is refused while DMA runs */
            double t0 = now_ms();
            int rc = pm_enter(mode, 1000);
            double dt = now_ms() - t0;
            if (rc != PM_OK) { fprintf(stderr, "pm_enter failed: %d\n", rc); return 1; }
            if (mode == PM_STOP) ms_stop += dt; else ms_sleep += dt;
        }

        irq_global_enable();                                     /* like "cpsie i": pending IRQ runs now */
        intc_wait_isr_done();                                    /* sim: the ISR finishes before the next instruction */
    }

    double total_ms = now_ms();
    timer_stop();
    while (!dma_is_idle()) usleep(1000);

    /* --- verify: every logged sample must be exactly what the sensor produced --- */
    unsigned bad = 0, checked = NBATCH * BATCH_SAMPLES;
    for (unsigned n = 0; n < checked; n++)
        if (mmio_read32(LOG_BASE + 4 * n) != sensor_value(n)) bad++;

    uint32_t completed, errors;
    dma_get_stats(&completed, &errors);

    printf("\n== summary ==\n");
    printf(" samples taken          : %u (%u of them logged)\n", atomic_load(&samples_taken), checked);
    printf(" data verification      : %s (%u bad of %u)\n", bad == 0 ? "OK" : "FAILED", bad, checked);
    printf(" buffer overruns        : %u\n", atomic_load(&overruns));
    printf(" DMA transfers          : %u completed, %u errors\n", completed, errors);
    printf(" run time               : %.0f ms\n", total_ms);
    printf(" CPU in STOP            : %.0f ms (%.1f%%)\n", ms_stop,  100.0 * ms_stop  / total_ms);
    printf(" CPU in SLEEP           : %.0f ms (%.1f%%)\n", ms_sleep, 100.0 * ms_sleep / total_ms);
    printf(" CPU running            : %.0f ms (%.1f%%)\n", total_ms - ms_stop - ms_sleep,
           100.0 * (total_ms - ms_stop - ms_sleep) / total_ms);
    printf(" CPU wake-ups           : %u\n", pm_wake_count());
    printf(" gated-register accesses: %u (0 = no driver touched a powered-down device)\n",
           mmio_read32(PMU_BASE + PMU_GATED_ACC));

    timer_model_shutdown();
    dma_model_shutdown();
    intc_shutdown();
    return (bad == 0 && errors == 0 && atomic_load(&overruns) == 0) ? 0 : 1;
}
