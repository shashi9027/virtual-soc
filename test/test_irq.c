#include "../sim/mmio.h"
#include "../sim/soc_regs.h"
#include "../sim/intc.h"
#include "../drivers/irq.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static volatile int hits[IRQ_COUNT];
static volatile int order[16];
static volatile int norder;

static void handler(int irq, void *arg)
{
    (void)arg;
    hits[irq]++;
    order[norder++] = irq;
}

/* wait up to ~500 ms for cond to become true */
#define WAIT_FOR(cond) do { for (int _i = 0; _i < 500 && !(cond); _i++) usleep(1000); } while (0)

int main(void)
{
    mmio_reset();
    intc_init();
    irq_init();
    irq_register(IRQ_TIMER, handler, NULL);
    irq_register(IRQ_DMA,   handler, NULL);

    /* 1. Enabled IRQ is delivered to its handler */
    irq_enable(IRQ_TIMER);
    irq_global_enable();
    intc_raise(IRQ_TIMER);
    WAIT_FOR(hits[IRQ_TIMER] == 1);
    assert(hits[IRQ_TIMER] == 1);
    assert((mmio_read32(INTC_BASE + INTC_PENDING) & 1u) == 0);   /* acked */
    printf("  ok: enabled IRQ delivered and acked\n");

    /* 2. Masked IRQ stays pending, fires once unmasked */
    irq_disable(IRQ_TIMER);
    intc_raise(IRQ_TIMER);
    usleep(50 * 1000);
    assert(hits[IRQ_TIMER] == 1);
    assert(mmio_read32(INTC_BASE + INTC_PENDING) & 1u);
    irq_enable(IRQ_TIMER);
    WAIT_FOR(hits[IRQ_TIMER] == 2);
    assert(hits[IRQ_TIMER] == 2);
    printf("  ok: masked IRQ held pending, delivered after unmask\n");

    /* 3. Global disable blocks everything */
    irq_global_disable();
    intc_raise(IRQ_TIMER);
    usleep(50 * 1000);
    assert(hits[IRQ_TIMER] == 2);
    irq_global_enable();
    WAIT_FOR(hits[IRQ_TIMER] == 3);
    assert(hits[IRQ_TIMER] == 3);
    printf("  ok: global disable blocks, re-enable delivers\n");

    /* 4. Priority: lower IRQ number is serviced first */
    irq_enable(IRQ_DMA);
    irq_global_disable();
    norder = 0;
    intc_raise(IRQ_DMA);
    intc_raise(IRQ_TIMER);
    irq_global_enable();
    WAIT_FOR(norder == 2);
    assert(norder == 2 && order[0] == IRQ_TIMER && order[1] == IRQ_DMA);
    printf("  ok: priority order TIMER before DMA\n");

    /* 5. IRQ with no handler is counted as spurious, not a crash */
    irq_enable(5);
    intc_raise(5);
    WAIT_FOR(irq_spurious_count() == 1);
    assert(irq_spurious_count() == 1);
    printf("  ok: spurious IRQ counted\n");

    intc_shutdown();
    printf("step 2: all IRQ tests passed\n");
    return 0;
}
