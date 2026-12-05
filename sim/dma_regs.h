#ifndef DMA_REGS_H
#define DMA_REGS_H

/* DMA engine: 2 independent channels sharing one interrupt line (IRQ_DMA).
 * Channel n registers start at DMA_BASE + n * DMA_CH_STRIDE. */
#define DMA_CH_COUNT   2
#define DMA_CH_STRIDE  0x20u
#define DMA_CH_BASE(n) ((n) * DMA_CH_STRIDE)

#define DMA_SRC     0x00u  /* RW  source address (4-byte aligned)          */
#define DMA_DST     0x04u  /* RW  destination address (4-byte aligned)     */
#define DMA_LEN     0x08u  /* RW  length in bytes (multiple of 4)          */
#define DMA_CTRL    0x0Cu  /* RW  see bits below                           */
#define DMA_STATUS  0x10u  /* R/W1C BUSY (ro), DONE, ERROR                 */
#define DMA_REMAIN  0x14u  /* R   bytes still to copy                      */

#define DMA_CTRL_START    (1u << 0)  /* 1 = start; writing 0 while busy aborts */
#define DMA_CTRL_IRQ_EN   (1u << 1)  /* raise IRQ_DMA on DONE or ERROR         */
#define DMA_CTRL_SRC_INC  (1u << 2)  /* advance source address each word       */
#define DMA_CTRL_DST_INC  (1u << 3)  /* advance destination address each word  */

#define DMA_ST_BUSY   (1u << 0)
#define DMA_ST_DONE   (1u << 1)
#define DMA_ST_ERROR  (1u << 2)

#endif
