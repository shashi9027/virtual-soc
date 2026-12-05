#ifndef DMA_MODEL_H
#define DMA_MODEL_H

#include "dma_regs.h"

/* Register the DMA engine on the bus and start its "hardware" thread */
void dma_model_init(void);
void dma_model_shutdown(void);

#endif
