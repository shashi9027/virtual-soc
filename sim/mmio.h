#ifndef MMIO_H
#define MMIO_H

#include <stdint.h>

uint32_t mmio_read32(uint32_t addr);
void     mmio_write32(uint32_t addr, uint32_t val);

typedef uint32_t (*mmio_read_fn)(uint32_t offset, void *ctx);
typedef void     (*mmio_write_fn)(uint32_t offset, uint32_t val, void *ctx);

int mmio_register(uint32_t base, uint32_t size,
                  mmio_read_fn rd, mmio_write_fn wr, void *ctx);

void mmio_reset(void);

#endif
