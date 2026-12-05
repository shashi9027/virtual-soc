#include "../sim/mmio.h"
#include "../sim/soc_regs.h"
#include <assert.h>
#include <stdio.h>

static uint32_t fake_reg;

static uint32_t fake_rd(uint32_t off, void *ctx) { (void)ctx; return off == 0 ? fake_reg : 0; }
static void fake_wr(uint32_t off, uint32_t v, void *ctx) { (void)ctx; if (off == 0) fake_reg = v; }

int main(void)
{
    mmio_reset();

    /* SRAM round trip */
    mmio_write32(SRAM_BASE + 0x10, 0x12345678);
    assert(mmio_read32(SRAM_BASE + 0x10) == 0x12345678);

    /* Peripheral routing */
    mmio_register(TIMER_BASE, PERIPH_SIZE, fake_rd, fake_wr, NULL);
    mmio_write32(TIMER_BASE, 0xCAFEBABE);
    assert(mmio_read32(TIMER_BASE) == 0xCAFEBABE);

    /* Unmapped address should fault, not crash */
    assert(mmio_read32(0x50000000) == 0xDEADBEEF);

    printf("step 1: all MMIO tests passed\n");
    return 0;
}
