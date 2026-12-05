#include "pm.h"
#include "dma_drv.h"
#include "mmio.h"
#include "pmu_model.h"      /* cpu_wfi(): stands in for the WFI instruction */
#include "soc_regs.h"
#include "intc_regs.h"
#include "pmu_regs.h"
#include <pthread.h>

#define NCLK 2
/* which interrupt each peripheral clock's device raises */
static const int clk_irq[NCLK] = { IRQ_TIMER, IRQ_DMA };

static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static int refs[NCLK];

static int idx_of(uint32_t bit)
{
    if (bit == 0 || (bit & (bit - 1)) || (bit & ~PMU_CLK_ALL)) return -1;   /* exactly one valid bit */
    return __builtin_ctz(bit);
}

static void pmu_set_bits(uint32_t reg, uint32_t bits)
{ mmio_write32(PMU_BASE + reg, mmio_read32(PMU_BASE + reg) | bits); }

static void pmu_clear_bits(uint32_t reg, uint32_t bits)
{ mmio_write32(PMU_BASE + reg, mmio_read32(PMU_BASE + reg) & ~bits); }

void pm_init(void)
{
    pthread_mutex_lock(&lk);
    for (int i = 0; i < NCLK; i++) refs[i] = 1;      /* each device owns its clock at boot */
    mmio_write32(PMU_BASE + PMU_CLK_EN, PMU_CLK_ALL);
    mmio_write32(PMU_BASE + PMU_WAKE_CLK, 0);
    mmio_write32(PMU_BASE + PMU_SLEEPDEEP, 0);
    pthread_mutex_unlock(&lk);
}

int pm_clk_enable(uint32_t clk_bit)
{
    int i = idx_of(clk_bit);
    if (i < 0) return PM_EINVAL;
    pthread_mutex_lock(&lk);
    if (refs[i]++ == 0) pmu_set_bits(PMU_CLK_EN, clk_bit);      /* first user turns it on */
    pthread_mutex_unlock(&lk);
    return PM_OK;
}

int pm_clk_disable(uint32_t clk_bit)
{
    int i = idx_of(clk_bit);
    if (i < 0) return PM_EINVAL;
    pthread_mutex_lock(&lk);
    if (refs[i] == 0) { pthread_mutex_unlock(&lk); return PM_EINVAL; }
    if (--refs[i] == 0) pmu_clear_bits(PMU_CLK_EN, clk_bit);    /* last user turns it off */
    pthread_mutex_unlock(&lk);
    return PM_OK;
}

int pm_set_wake_source(uint32_t clk_bit, bool enable)
{
    if (idx_of(clk_bit) < 0) return PM_EINVAL;
    pthread_mutex_lock(&lk);
    if (enable) pmu_set_bits(PMU_WAKE_CLK, clk_bit);
    else        pmu_clear_bits(PMU_WAKE_CLK, clk_bit);
    pthread_mutex_unlock(&lk);
    return PM_OK;
}

/* Can at least one running, interrupt-enabled peripheral wake us from STOP? */
static bool have_wake_source(void)
{
    uint32_t alive = mmio_read32(PMU_BASE + PMU_WAKE_CLK) & mmio_read32(PMU_BASE + PMU_CLK_EN);
    uint32_t irqen = mmio_read32(INTC_BASE + INTC_ENABLE);
    for (int i = 0; i < NCLK; i++)
        if ((alive & (1u << i)) && (irqen & (1u << clk_irq[i]))) return true;
    return false;
}

int pm_enter(pm_mode_t mode, uint32_t timeout_ms)
{
    if (mode == PM_STOP) {
        if (!dma_is_idle())       return PM_EBUSY;     /* STOP would freeze a live transfer */
        if (!have_wake_source())  return PM_ENOWAKE;   /* we would sleep forever            */
        mmio_write32(PMU_BASE + PMU_SLEEPDEEP, 1);
    } else {
        mmio_write32(PMU_BASE + PMU_SLEEPDEEP, 0);
    }

    int rc = cpu_wfi(timeout_ms);                      /* <- the CPU is halted in here */

    mmio_write32(PMU_BASE + PMU_SLEEPDEEP, 0);
    return rc == 0 ? PM_OK : PM_ETIMEDOUT;
}

int pm_state(void)           { return (int)mmio_read32(PMU_BASE + PMU_STATUS); }
uint32_t pm_wake_count(void) { return mmio_read32(PMU_BASE + PMU_WAKE_COUNT); }
