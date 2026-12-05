#include "mmio.h"
#include "soc_regs.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_REGIONS 8

struct region {
    uint32_t base, size;
    mmio_read_fn rd;
    mmio_write_fn wr;
    void *ctx;
};

static struct region regions[MAX_REGIONS];
static int nregions;
static uint8_t sram[SRAM_SIZE];
static pthread_mutex_t sram_lk = PTHREAD_MUTEX_INITIALIZER;  /* CPU and DMA share SRAM */

int mmio_register(uint32_t base, uint32_t size,
                  mmio_read_fn rd, mmio_write_fn wr, void *ctx)
{
    if (nregions >= MAX_REGIONS) return -1;
    regions[nregions++] = (struct region){base, size, rd, wr, ctx};
    return 0;
}

void mmio_reset(void)
{
    nregions = 0;
    pthread_mutex_lock(&sram_lk);
    memset(sram, 0, sizeof sram);
    pthread_mutex_unlock(&sram_lk);
}

static struct region *find_region(uint32_t addr)
{
    for (int i = 0; i < nregions; i++)
        if (addr >= regions[i].base && addr < regions[i].base + regions[i].size)
            return &regions[i];
    return NULL;
}

uint32_t mmio_read32(uint32_t addr)
{
    if (addr >= SRAM_BASE && addr + 4 <= SRAM_BASE + SRAM_SIZE) {
        uint32_t v;
        pthread_mutex_lock(&sram_lk);
        memcpy(&v, &sram[addr - SRAM_BASE], 4);
        pthread_mutex_unlock(&sram_lk);
        return v;
    }
    struct region *r = find_region(addr);
    if (!r) {
        fprintf(stderr, "BUS FAULT: read from unmapped 0x%08x\n", addr);
        return 0xDEADBEEF;
    }
    return r->rd(addr - r->base, r->ctx);
}

void mmio_write32(uint32_t addr, uint32_t val)
{
    if (addr >= SRAM_BASE && addr + 4 <= SRAM_BASE + SRAM_SIZE) {
        pthread_mutex_lock(&sram_lk);
        memcpy(&sram[addr - SRAM_BASE], &val, 4);
        pthread_mutex_unlock(&sram_lk);
        return;
    }
    struct region *r = find_region(addr);
    if (!r) {
        fprintf(stderr, "BUS FAULT: write to unmapped 0x%08x\n", addr);
        return;
    }
    r->wr(addr - r->base, val, r->ctx);
}
