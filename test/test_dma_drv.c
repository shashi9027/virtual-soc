#include "../sim/mmio.h"
#include "../sim/soc_regs.h"
#include "../sim/intc.h"
#include "../sim/dma_model.h"
#include "../drivers/irq.h"
#include "../drivers/dma_drv.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

#define WAIT_FOR_MS(ms, cond) do { for (int _i = 0; _i < (ms) && !(cond); _i++) usleep(1000); } while (0)

struct job { atomic_int fired; atomic_int status; };
static atomic_int total_cb;

static void on_done(int status, void *arg)
{
    struct job *j = arg;
    atomic_store(&j->status, status);
    atomic_fetch_add(&j->fired, 1);
    atomic_fetch_add(&total_cb, 1);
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

/* A callback that starts a second transfer (callbacks must be able to do this) */
struct chain { uint32_t src, dst, len; struct job *next; };
static void chain_cb(int status, void *arg)
{
    struct chain *c = arg;
    assert(status == DMA_OK);
    assert(dma_copy_async(c->dst, c->src, c->len, on_done, c->next) == DMA_OK);
}

int main(void)
{
    mmio_reset();
    intc_init();
    irq_init();
    dma_model_init();
    dma_drv_init();
    irq_global_enable();

    /* 1. Async copy: returns at once, callback fires with DMA_OK */
    static struct job j1;
    fill(SRAM_BASE + 0x0000, 1024, 0xA5000000u);
    assert(dma_copy_async(SRAM_BASE + 0x4000, SRAM_BASE + 0x0000, 4096, on_done, &j1) == DMA_OK);
    assert(!dma_is_idle());
    WAIT_FOR_MS(1000, atomic_load(&j1.fired) == 1);
    assert(atomic_load(&j1.fired) == 1 && atomic_load(&j1.status) == DMA_OK);
    assert(check(SRAM_BASE + 0x4000, 1024, 0xA5000000u));
    WAIT_FOR_MS(100, dma_is_idle());
    assert(dma_is_idle());
    printf("  ok: async copy, callback fired once with DMA_OK\n");

    /* 2. Blocking copy */
    fill(SRAM_BASE + 0x1000, 256, 0x5A5A0000u);
    assert(dma_copy_sync(SRAM_BASE + 0x5000, SRAM_BASE + 0x1000, 1024, 1000) == DMA_OK);
    assert(check(SRAM_BASE + 0x5000, 256, 0x5A5A0000u));
    printf("  ok: dma_copy_sync returned DMA_OK, data matches\n");

    /* 3. More requests than channels: extras queue up; the 11th is refused.
     *    2 channels + 8 queue slots = 10 accepted. Each job copies 2 KB:
     *    sources are at 0x6000 + i*0x800 (0x6000..0xAFFF),
     *    destinations at 0xB000 + i*0x800 (0xB000..0xFFFF). */
    enum { NJOBS = 10, JLEN = 2048, JSTEP = 0x800 };
    static struct job jobs[NJOBS];
    int base_before = atomic_load(&total_cb);
    for (int i = 0; i < NJOBS; i++)
        fill(SRAM_BASE + 0x6000 + i * JSTEP, JLEN / 4, 0x01000000u * (i + 1));
    for (int i = 0; i < NJOBS; i++)
        assert(dma_copy_async(SRAM_BASE + 0xB000 + i * JSTEP,
                              SRAM_BASE + 0x6000 + i * JSTEP,
                              JLEN, on_done, &jobs[i]) == DMA_OK);
    assert(dma_copy_async(SRAM_BASE + 0x0000, SRAM_BASE + 0x6000, JLEN, on_done, NULL) == DMA_EQFULL);
    WAIT_FOR_MS(2000, atomic_load(&total_cb) == base_before + NJOBS);
    assert(atomic_load(&total_cb) == base_before + NJOBS);
    for (int i = 0; i < NJOBS; i++) {
        assert(atomic_load(&jobs[i].fired) == 1 && atomic_load(&jobs[i].status) == DMA_OK);
        assert(check(SRAM_BASE + 0xB000 + i * JSTEP, JLEN / 4, 0x01000000u * (i + 1)));
    }
    printf("  ok: 10 requests on 2 channels all completed; 11th got DMA_EQFULL\n");

    /* 4. Invalid requests are refused before touching hardware */
    assert(dma_copy_async(SRAM_BASE + 0x100, SRAM_BASE, 0, NULL, NULL)              == DMA_EINVAL);  /* zero length  */
    assert(dma_copy_async(SRAM_BASE + 0x100, SRAM_BASE, 6, NULL, NULL)              == DMA_EINVAL);  /* len % 4      */
    assert(dma_copy_async(SRAM_BASE + 0x102, SRAM_BASE, 16, NULL, NULL)             == DMA_EINVAL);  /* unaligned    */
    assert(dma_copy_async(SRAM_BASE + 0x100, SRAM_BASE + SRAM_SIZE - 8, 16, NULL, NULL) == DMA_EINVAL); /* past SRAM */
    assert(dma_copy_async(0x30000000u, SRAM_BASE, 16, NULL, NULL)                   == DMA_EINVAL);  /* dst not SRAM */
    assert(dma_is_idle());
    printf("  ok: bad length / alignment / range rejected with DMA_EINVAL\n");

    /* 5. Fixed destination, e.g. feeding a peripheral FIFO */
    static struct job j5;
    fill(SRAM_BASE + 0xC000, 16, 0x1000);
    mmio_write32(SRAM_BASE + 0xC204, 0x5E5E5E5Eu);           /* sentinel next to the target */
    dma_req_t r = { .src = SRAM_BASE + 0xC000, .dst = SRAM_BASE + 0xC200, .len = 64,
                    .dst_fixed = true, .cb = on_done, .arg = &j5 };
    assert(dma_submit(&r) == DMA_OK);
    WAIT_FOR_MS(1000, atomic_load(&j5.fired) == 1);
    assert(atomic_load(&j5.fired) == 1);
    assert(mmio_read32(SRAM_BASE + 0xC200) == 0x1000 + 15);
    assert(mmio_read32(SRAM_BASE + 0xC204) == 0x5E5E5E5Eu);
    printf("  ok: fixed-destination request\n");

    /* 6. A callback may submit the next transfer (chained copy: A -> B -> C) */
    static struct job j6b;
    static struct chain ch;
    fill(SRAM_BASE + 0xD000, 64, 0xBEEF0000u);
    ch = (struct chain){ .src = SRAM_BASE + 0xD400, .dst = SRAM_BASE + 0xD800, .len = 256, .next = &j6b };
    assert(dma_copy_async(SRAM_BASE + 0xD400, SRAM_BASE + 0xD000, 256, chain_cb, &ch) == DMA_OK);
    WAIT_FOR_MS(1000, atomic_load(&j6b.fired) == 1);
    assert(atomic_load(&j6b.fired) == 1);
    assert(check(SRAM_BASE + 0xD800, 64, 0xBEEF0000u));
    printf("  ok: chained transfer started from a callback\n");

    /* 7. Sync timeout: caller gives up, transfer still finishes safely */
    int rc = dma_copy_sync(SRAM_BASE + 0x8000, SRAM_BASE + 0x0000, 0x8000, 1);   /* ~70 ms job, 1 ms wait */
    assert(rc == DMA_ETIMEDOUT);
    WAIT_FOR_MS(2000, dma_is_idle());
    assert(dma_is_idle());
    printf("  ok: dma_copy_sync timed out; late completion handled cleanly\n");

    uint32_t ok, err;
    dma_get_stats(&ok, &err);
    assert(err == 0 && ok == 1 + 1 + NJOBS + 1 + 2 + 1);     /* tests 1,2,3,5,6(x2),7 */
    printf("  ok: stats: %u completed, %u errors\n", ok, err);

    dma_model_shutdown();
    intc_shutdown();
    printf("step 5: all DMA driver tests passed\n");
    return 0;
}
