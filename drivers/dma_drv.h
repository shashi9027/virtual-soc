#ifndef DMA_DRV_H
#define DMA_DRV_H

#include <stdbool.h>
#include <stdint.h>

/* Return codes (negative = error) */
#define DMA_OK          0
#define DMA_EINVAL     (-1)   /* bad length / alignment / address range  */
#define DMA_EQFULL     (-2)   /* all channels busy and software queue full */
#define DMA_ETIMEDOUT  (-3)   /* dma_copy_sync() gave up waiting          */
#define DMA_EHW        (-4)   /* hardware reported ERROR (callback status) */

/* Completion callback. status is DMA_OK or DMA_EHW.
 * Runs in interrupt context, with no driver lock held, so it may
 * safely submit another transfer. Keep it short. */
typedef void (*dma_cb_t)(int status, void *arg);

typedef struct {
    uint32_t src, dst, len;      /* addresses and length in bytes          */
    bool     src_fixed;          /* true: read the same address every word */
    bool     dst_fixed;          /* true: write the same address every word */
    dma_cb_t cb;                 /* may be NULL                            */
    void    *arg;
} dma_req_t;

void dma_drv_init(void);         /* call after irq_init() */

int  dma_submit(const dma_req_t *req);
int  dma_copy_async(uint32_t dst, uint32_t src, uint32_t len,
                    dma_cb_t cb, void *arg);
int  dma_copy_sync(uint32_t dst, uint32_t src, uint32_t len,
                   uint32_t timeout_ms);

bool dma_is_idle(void);          /* no transfer running or queued */
void dma_get_stats(uint32_t *completed, uint32_t *errors);

#endif
