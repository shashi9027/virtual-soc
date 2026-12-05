#include "../sim/mmio.h"
#include "../sim/soc_regs.h"
#include "../sim/intc.h"
#include "../sim/dma_model.h"
#include "../drivers/irq.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

#define WAIT_FOR_MS(ms, cond) do { for (int _i = 0; _i < (ms) && !(cond); _i++) usleep(1000); } while (0)

#define CH(n, reg) (DMA_BASE + DMA_CH_BASE(n) + (reg))

static volatile int done_cnt[DMA_CH_COUNT], err_cnt[DMA_CH_COUNT], isr_hits;

/* One shared IRQ line: the ISR must check every channel's status. */
static void dma_isr(int irq, void *arg)
{
    (void)irq; (void)arg;
    isr_hits++;
    for (int c = 0; c < DMA_CH_COUNT; c++) {
        uint32_t fin = mmio_read32(CH(c, DMA_STATUS)) & (DMA_ST_DONE | DMA_ST_ERROR);
        if (!fin) continue;
        mmio_write32(CH(c, DMA_STATUS), fin);              /* W1C ack */
        if (fin & DMA_ST_DONE)  done_cnt[c]++;
        if (fin & DMA_ST_ERROR) err_cnt[c]++;
    }
}

static void dma_go(int c, uint32_t src, uint32_t dst, uint32_t len, uint32_t flags)
{
    mmio_write32(CH(c, DMA_SRC), src);
    mmio_write32(CH(c, DMA_DST), dst);
    mmio_write32(CH(c, DMA_LEN), len);
    mmio_write32(CH(c, DMA_CTRL), flags | DMA_CTRL_START);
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

#define INC_BOTH (DMA_CTRL_IRQ_EN | DMA_CTRL_SRC_INC | DMA_CTRL_DST_INC)

int main(void)
{
    mmio_reset();
    intc_init();
    irq_init();
    dma_model_init();
    irq_register(IRQ_DMA, dma_isr, NULL);
    irq_enable(IRQ_DMA);
    irq_global_enable();

    /* 1. Memory-to-memory copy runs in the background and raises an IRQ */
    fill(SRAM_BASE + 0x0000, 1024, 0xA5000000u);
    dma_go(0, SRAM_BASE + 0x0000, SRAM_BASE + 0x4000, 4096, INC_BOTH);
    assert(mmio_read32(CH(0, DMA_STATUS)) & DMA_ST_BUSY);   /* started, not finished */
    long cpu_work = 0;
    while (done_cnt[0] == 0 && cpu_work < 100000) { cpu_work++; usleep(50); }
    assert(done_cnt[0] == 1);
    assert(cpu_work > 0);                                    /* CPU was free meanwhile */
    assert(check(SRAM_BASE + 0x4000, 1024, 0xA5000000u));
    assert(!(mmio_read32(CH(0, DMA_STATUS)) & DMA_ST_BUSY));
    assert(mmio_read32(CH(0, DMA_REMAIN)) == 0);
    printf("  ok: 4 KB copy done, data matches (CPU did %ld loop passes meanwhile)\n", cpu_work);

    /* 2. Fixed destination (DST_INC off): every word lands on one address */
    fill(SRAM_BASE + 0x7000, 16, 0x1000);
    dma_go(0, SRAM_BASE + 0x7000, SRAM_BASE + 0x7200, 64,
           DMA_CTRL_IRQ_EN | DMA_CTRL_SRC_INC);
    WAIT_FOR_MS(500, done_cnt[0] == 2);
    assert(done_cnt[0] == 2);
    assert(mmio_read32(SRAM_BASE + 0x7200) == 0x1000 + 15);   /* last word wins */
    assert(mmio_read32(SRAM_BASE + 0x7204) == 0);             /* neighbour untouched */
    printf("  ok: fixed-destination mode\n");

    /* 3. Bad requests give ERROR + IRQ and copy nothing */
    dma_go(0, SRAM_BASE, SRAM_BASE + 0x8000, 6, INC_BOTH);                      /* len not multiple of 4 */
    WAIT_FOR_MS(500, err_cnt[0] == 1);
    assert(err_cnt[0] == 1);
    dma_go(0, SRAM_BASE + SRAM_SIZE - 8, SRAM_BASE + 0x8000, 16, INC_BOTH);     /* source runs past SRAM  */
    WAIT_FOR_MS(500, err_cnt[0] == 2);
    assert(err_cnt[0] == 2);
    assert(mmio_read32(SRAM_BASE + 0x8000) == 0);
    printf("  ok: unaligned length and out-of-range source rejected\n");

    /* 4. Two channels at once, sharing one IRQ line */
    int d0 = done_cnt[0], d1 = done_cnt[1];
    fill(SRAM_BASE + 0x1000, 128, 0x11110000u);
    fill(SRAM_BASE + 0x2000, 128, 0x22220000u);
    dma_go(0, SRAM_BASE + 0x1000, SRAM_BASE + 0x5000, 512, INC_BOTH);
    dma_go(1, SRAM_BASE + 0x2000, SRAM_BASE + 0x6000, 512, INC_BOTH);
    WAIT_FOR_MS(1000, done_cnt[0] == d0 + 1 && done_cnt[1] == d1 + 1);
    assert(done_cnt[0] == d0 + 1 && done_cnt[1] == d1 + 1);
    assert(check(SRAM_BASE + 0x5000, 128, 0x11110000u));
    assert(check(SRAM_BASE + 0x6000, 128, 0x22220000u));
    printf("  ok: two channels copied concurrently\n");

    /* 5. Abort a long transfer part-way through */
    fill(SRAM_BASE + 0x0000, 8192, 0xC0DE0000u);             /* 32 KB source */
    d0 = done_cnt[0];
    dma_go(0, SRAM_BASE + 0x0000, SRAM_BASE + 0x8000, 0x8000, INC_BOTH);
    usleep(5 * 1000);
    mmio_write32(CH(0, DMA_CTRL), 0);                        /* abort */
    assert(!(mmio_read32(CH(0, DMA_STATUS)) & DMA_ST_BUSY));
    usleep(30 * 1000);
    uint32_t remain = mmio_read32(CH(0, DMA_REMAIN));
    assert(remain > 0 && remain < 0x8000);                   /* stopped part-way */
    assert(done_cnt[0] == d0);                               /* no DONE for an abort */
    assert(mmio_read32(SRAM_BASE + 0x8000) == 0xC0DE0000u);  /* start was copied */
    assert(mmio_read32(SRAM_BASE + SRAM_SIZE - 4) == 0);     /* end was not */
    printf("  ok: abort stopped transfer with %u bytes remaining\n", remain);

    dma_model_shutdown();
    intc_shutdown();
    printf("step 4: all DMA tests passed\n");
    return 0;
}
