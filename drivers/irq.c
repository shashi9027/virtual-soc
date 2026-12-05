#include "irq.h"
#include "intc.h"
#include "mmio.h"
#include "soc_regs.h"

static irq_handler_t handlers[IRQ_COUNT];
static void         *handler_arg[IRQ_COUNT];
static volatile uint32_t spurious;

/* The interrupt vector. Services the highest-priority (lowest-numbered)
 * active IRQ; the INTC thread calls us again if more are pending. */
static void irq_vector(void)
{
    uint32_t active = mmio_read32(INTC_BASE + INTC_ACTIVE);
    for (int i = 0; i < IRQ_COUNT; i++) {
        if (!(active & (1u << i))) continue;
        mmio_write32(INTC_BASE + INTC_CLEAR, 1u << i);   /* ack */
        if (handlers[i]) handlers[i](i, handler_arg[i]);
        else             spurious++;
        return;
    }
}

void irq_init(void)
{
    for (int i = 0; i < IRQ_COUNT; i++) { handlers[i] = 0; handler_arg[i] = 0; }
    spurious = 0;
    mmio_write32(INTC_BASE + INTC_ENABLE, 0);
    mmio_write32(INTC_BASE + INTC_CLEAR, 0xFFFFFFFFu);
    mmio_write32(INTC_BASE + INTC_GLOBAL, 0);
    intc_set_cpu_entry(irq_vector);
}

int irq_register(int irq, irq_handler_t h, void *arg)
{
    if (irq < 0 || irq >= IRQ_COUNT) return -1;
    handlers[irq] = h;
    handler_arg[irq] = arg;
    return 0;
}

void irq_enable(int irq)
{
    uint32_t en = mmio_read32(INTC_BASE + INTC_ENABLE);
    mmio_write32(INTC_BASE + INTC_ENABLE, en | (1u << irq));
}

void irq_disable(int irq)
{
    uint32_t en = mmio_read32(INTC_BASE + INTC_ENABLE);
    mmio_write32(INTC_BASE + INTC_ENABLE, en & ~(1u << irq));
}

void irq_global_enable(void)  { mmio_write32(INTC_BASE + INTC_GLOBAL, 1); }
void irq_global_disable(void) { mmio_write32(INTC_BASE + INTC_GLOBAL, 0); }
uint32_t irq_spurious_count(void) { return spurious; }
