#include "dma_drv.h"
#include "irq.h"
#include "mmio.h"
#include "soc_regs.h"
#include "dma_regs.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#define QDEPTH 8
#define CH(n, reg) (DMA_BASE + DMA_CH_BASE(n) + (reg))

/* On a real single-core MCU you would protect this state by disabling
 * interrupts. Here the "CPU" is two threads (caller + interrupt thread),
 * so a mutex plays that role. */
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;

static struct { bool busy; dma_req_t req; } chan[DMA_CH_COUNT];
static dma_req_t queue[QDEPTH];
static unsigned  q_head, q_count;
static uint32_t  n_ok, n_err;

static bool in_sram(uint32_t addr, uint32_t len)
{
    uint64_t end = (uint64_t)addr + len;
    return addr >= SRAM_BASE && end <= (uint64_t)SRAM_BASE + SRAM_SIZE;
}

static bool req_valid(const dma_req_t *r)
{
    if (r->len == 0 || (r->len & 3) || (r->src & 3) || (r->dst & 3)) return false;
    if (!r->src_fixed && !in_sram(r->src, r->len)) return false;
    if (!r->dst_fixed && !in_sram(r->dst, r->len)) return false;
    return true;
}

/* lock must be held */
static void start_channel(int c, const dma_req_t *r)
{
    chan[c].busy = true;
    chan[c].req  = *r;
    mmio_write32(CH(c, DMA_SRC), r->src);
    mmio_write32(CH(c, DMA_DST), r->dst);
    mmio_write32(CH(c, DMA_LEN), r->len);
    mmio_write32(CH(c, DMA_CTRL),
                 DMA_CTRL_START | DMA_CTRL_IRQ_EN |
                 (r->src_fixed ? 0 : DMA_CTRL_SRC_INC) |
                 (r->dst_fixed ? 0 : DMA_CTRL_DST_INC));
}

/* One shared IRQ line: look at every channel. */
static void dma_isr(int irq, void *arg)
{
    (void)irq; (void)arg;
    struct { dma_cb_t cb; void *arg; int status; } fin[DMA_CH_COUNT];
    int nfin = 0;

    pthread_mutex_lock(&lk);
    for (int c = 0; c < DMA_CH_COUNT; c++) {
        uint32_t st = mmio_read32(CH(c, DMA_STATUS)) & (DMA_ST_DONE | DMA_ST_ERROR);
        if (!st) continue;
        mmio_write32(CH(c, DMA_STATUS), st);               /* W1C ack */
        if (!chan[c].busy) continue;

        int status = (st & DMA_ST_ERROR) ? DMA_EHW : DMA_OK;
        if (status == DMA_OK) n_ok++; else n_err++;
        fin[nfin].cb = chan[c].req.cb;
        fin[nfin].arg = chan[c].req.arg;
        fin[nfin].status = status;
        nfin++;
        chan[c].busy = false;

        if (q_count) {                                     /* feed the channel */
            dma_req_t next = queue[q_head];
            q_head = (q_head + 1) % QDEPTH;
            q_count--;
            start_channel(c, &next);
        }
    }
    pthread_mutex_unlock(&lk);

    for (int i = 0; i < nfin; i++)                         /* callbacks: no lock held */
        if (fin[i].cb) fin[i].cb(fin[i].status, fin[i].arg);
}

void dma_drv_init(void)
{
    pthread_mutex_lock(&lk);
    for (int c = 0; c < DMA_CH_COUNT; c++) {
        chan[c].busy = false;
        mmio_write32(CH(c, DMA_CTRL), 0);
        mmio_write32(CH(c, DMA_STATUS), DMA_ST_DONE | DMA_ST_ERROR);
    }
    q_head = q_count = 0;
    n_ok = n_err = 0;
    pthread_mutex_unlock(&lk);

    irq_register(IRQ_DMA, dma_isr, NULL);
    irq_enable(IRQ_DMA);
}

int dma_submit(const dma_req_t *r)
{
    if (!r || !req_valid(r)) return DMA_EINVAL;

    pthread_mutex_lock(&lk);
    for (int c = 0; c < DMA_CH_COUNT; c++) {
        if (!chan[c].busy) {
            start_channel(c, r);
            pthread_mutex_unlock(&lk);
            return DMA_OK;
        }
    }
    if (q_count == QDEPTH) {
        pthread_mutex_unlock(&lk);
        return DMA_EQFULL;
    }
    queue[(q_head + q_count) % QDEPTH] = *r;
    q_count++;
    pthread_mutex_unlock(&lk);
    return DMA_OK;
}

int dma_copy_async(uint32_t dst, uint32_t src, uint32_t len,
                   dma_cb_t cb, void *arg)
{
    dma_req_t r = { .src = src, .dst = dst, .len = len, .cb = cb, .arg = arg };
    return dma_submit(&r);
}

/* ---- blocking wrapper ------------------------------------------------
 * The wait state lives on the heap: if we time out, the request is still
 * in flight and its callback must have something valid to write to.
 * Whoever finishes second (caller or callback) frees it.
 * On an RTOS this would simply be a semaphore. */
enum { SW_PENDING, SW_DONE, SW_ABANDONED };
struct sync_wait { atomic_int state; int status; };

static void sync_cb(int status, void *arg)
{
    struct sync_wait *w = arg;
    w->status = status;
    if (atomic_exchange(&w->state, SW_DONE) == SW_ABANDONED) free(w);
}

int dma_copy_sync(uint32_t dst, uint32_t src, uint32_t len, uint32_t timeout_ms)
{
    struct sync_wait *w = malloc(sizeof *w);
    if (!w) return DMA_EINVAL;
    atomic_init(&w->state, SW_PENDING);
    w->status = DMA_OK;

    int rc = dma_copy_async(dst, src, len, sync_cb, w);
    if (rc != DMA_OK) { free(w); return rc; }

    for (uint32_t i = 0; i < timeout_ms * 10u && atomic_load(&w->state) != SW_DONE; i++)
        usleep(100);

    if (atomic_exchange(&w->state, SW_ABANDONED) == SW_DONE) {
        int st = w->status;
        free(w);
        return st;
    }
    return DMA_ETIMEDOUT;          /* callback will free w when it finishes */
}

bool dma_is_idle(void)
{
    pthread_mutex_lock(&lk);
    bool idle = (q_count == 0);
    for (int c = 0; c < DMA_CH_COUNT; c++) if (chan[c].busy) idle = false;
    pthread_mutex_unlock(&lk);
    return idle;
}

void dma_get_stats(uint32_t *completed, uint32_t *errors)
{
    pthread_mutex_lock(&lk);
    if (completed) *completed = n_ok;
    if (errors)    *errors    = n_err;
    pthread_mutex_unlock(&lk);
}
