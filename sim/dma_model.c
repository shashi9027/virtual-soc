#include "dma_model.h"
#include "intc.h"
#include "mmio.h"
#include "pmu_model.h"
#include "soc_regs.h"
#include <pthread.h>
#include <stdbool.h>
#include <unistd.h>

#define CHUNK_WORDS     16     /* words copied per "bus burst"             */
#define CHUNK_DELAY_US  100    /* simulated time per burst                 */

struct chan {
    uint32_t src, dst, len, ctrl;
    uint32_t status;                 /* DONE / ERROR bits only            */
    bool     busy;
    uint32_t cur_src, cur_dst, remain;
    unsigned gen;                    /* bumped on start/abort             */
};

static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  cv = PTHREAD_COND_INITIALIZER;
static pthread_t       tid;
static bool            running, quit;
static bool            gated;            /* clock is off: transfers are paused */
static struct chan     ch[DMA_CH_COUNT];

static bool in_sram(uint32_t addr, uint32_t len)
{
    uint64_t end = (uint64_t)addr + len;
    return addr >= SRAM_BASE && end <= (uint64_t)SRAM_BASE + SRAM_SIZE;
}

static bool request_valid(const struct chan *c)
{
    if (c->len == 0 || (c->len & 3) || (c->src & 3) || (c->dst & 3)) return false;
    if ((c->ctrl & DMA_CTRL_SRC_INC) && !in_sram(c->src, c->len))    return false;
    if ((c->ctrl & DMA_CTRL_DST_INC) && !in_sram(c->dst, c->len))    return false;
    return true;
}

static uint32_t dma_rd(uint32_t off, void *ctx)
{
    (void)ctx;
    if (!pmu_clock_on(PMU_CLK_DMA)) { pmu_note_gated_access(); return 0; }

    unsigned n = off / DMA_CH_STRIDE, reg = off % DMA_CH_STRIDE;
    if (n >= DMA_CH_COUNT) return 0;
    uint32_t v = 0;
    pthread_mutex_lock(&lk);
    struct chan *c = &ch[n];
    switch (reg) {
    case DMA_SRC:    v = c->src; break;
    case DMA_DST:    v = c->dst; break;
    case DMA_LEN:    v = c->len; break;
    case DMA_CTRL:   v = c->ctrl | (c->busy ? DMA_CTRL_START : 0); break;
    case DMA_STATUS: v = c->status | (c->busy ? DMA_ST_BUSY : 0);  break;
    case DMA_REMAIN: v = c->remain; break;
    }
    pthread_mutex_unlock(&lk);
    return v;
}

static void dma_wr(uint32_t off, uint32_t val, void *ctx)
{
    (void)ctx;
    if (!pmu_clock_on(PMU_CLK_DMA)) { pmu_note_gated_access(); return; }   /* write is lost */

    unsigned n = off / DMA_CH_STRIDE, reg = off % DMA_CH_STRIDE;
    if (n >= DMA_CH_COUNT) return;
    pthread_mutex_lock(&lk);
    struct chan *c = &ch[n];
    switch (reg) {
    case DMA_SRC: if (!c->busy) c->src = val; break;   /* locked while busy */
    case DMA_DST: if (!c->busy) c->dst = val; break;
    case DMA_LEN: if (!c->busy) c->len = val; break;
    case DMA_STATUS:
        c->status &= ~(val & (DMA_ST_DONE | DMA_ST_ERROR));   /* W1C */
        break;
    case DMA_CTRL:
        if (!(val & DMA_CTRL_START)) {
            if (c->busy) { c->busy = false; c->gen++; }        /* abort */
            c->ctrl = val & (DMA_CTRL_IRQ_EN | DMA_CTRL_SRC_INC | DMA_CTRL_DST_INC);
        } else if (!c->busy) {                                 /* start */
            c->ctrl = val & (DMA_CTRL_IRQ_EN | DMA_CTRL_SRC_INC | DMA_CTRL_DST_INC);
            c->status &= ~(DMA_ST_DONE | DMA_ST_ERROR);
            if (request_valid(c)) {
                c->cur_src = c->src;
                c->cur_dst = c->dst;
                c->remain  = c->len;
                c->busy    = true;
                c->gen++;
            } else {
                c->status |= DMA_ST_ERROR;
                if (c->ctrl & DMA_CTRL_IRQ_EN) intc_raise(IRQ_DMA);
            }
        }                                                      /* start while busy: ignored */
        break;
    }
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
}

static bool any_busy(void)
{
    for (int i = 0; i < DMA_CH_COUNT; i++) if (ch[i].busy) return true;
    return false;
}

/* Clock gating: transfers pause in place and carry on when the clock returns. */
static void dma_clk_listener(uint32_t mask)
{
    pthread_mutex_lock(&lk);
    gated = !(mask & PMU_CLK_DMA);
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
}

/* The DMA "hardware": round-robin, one burst per busy channel per pass.
 * The CPU keeps running while this thread moves the data. */
static void *dma_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&lk);
    while (!quit) {
        while (!quit && (!any_busy() || gated))
            pthread_cond_wait(&cv, &lk);
        if (quit) break;

        for (int i = 0; i < DMA_CH_COUNT; i++) {
            if (gated) break;
            struct chan *c = &ch[i];
            if (!c->busy) continue;

            uint32_t bytes = c->remain < CHUNK_WORDS * 4 ? c->remain : CHUNK_WORDS * 4;
            uint32_t s = c->cur_src, d = c->cur_dst;
            bool sinc = c->ctrl & DMA_CTRL_SRC_INC;
            bool dinc = c->ctrl & DMA_CTRL_DST_INC;
            unsigned g = c->gen;

            pthread_mutex_unlock(&lk);               /* copy without the lock */
            for (uint32_t k = 0; k < bytes / 4; k++) {
                mmio_write32(d, mmio_read32(s));
                if (sinc) s += 4;
                if (dinc) d += 4;
            }
            usleep(CHUNK_DELAY_US);
            pthread_mutex_lock(&lk);

            if (c->gen != g || !c->busy) continue;   /* aborted or restarted meanwhile */
            c->cur_src = s;
            c->cur_dst = d;
            c->remain -= bytes;
            if (c->remain == 0) {
                c->busy = false;
                c->status |= DMA_ST_DONE;
                if (c->ctrl & DMA_CTRL_IRQ_EN) intc_raise(IRQ_DMA);
            }
        }
    }
    pthread_mutex_unlock(&lk);
    return NULL;
}

void dma_model_init(void)
{
    pthread_mutex_lock(&lk);
    for (int i = 0; i < DMA_CH_COUNT; i++) ch[i] = (struct chan){0};
    gated = false;
    quit = false;
    pthread_mutex_unlock(&lk);

    mmio_register(DMA_BASE, PERIPH_SIZE, dma_rd, dma_wr, NULL);
    pthread_create(&tid, NULL, dma_thread, NULL);
    running = true;
    pmu_add_clock_listener(dma_clk_listener);
}

void dma_model_shutdown(void)
{
    if (!running) return;
    pthread_mutex_lock(&lk);
    quit = true;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&lk);
    pthread_join(tid, NULL);
    running = false;
}
