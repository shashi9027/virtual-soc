#ifndef IRQ_H
#define IRQ_H

#include <stdint.h>

typedef void (*irq_handler_t)(int irq, void *arg);

void     irq_init(void);                       /* hook the CPU vector       */
int      irq_register(int irq, irq_handler_t h, void *arg);
void     irq_enable(int irq);
void     irq_disable(int irq);
void     irq_global_enable(void);
void     irq_global_disable(void);
uint32_t irq_spurious_count(void);

#endif
