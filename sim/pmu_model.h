#ifndef PMU_MODEL_H
#define PMU_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include "pmu_regs.h"

#define CPU_WFI_FOREVER 0xFFFFFFFFu

/* Register the PMU on the bus. Without calling this, all clocks simply stay on. */
void pmu_model_init(void);

/* Used by the other peripheral models */
bool     pmu_clock_on(uint32_t clk_bit);   /* is this clock running right now?  */
uint32_t pmu_active_clocks(void);
void     pmu_note_gated_access(void);      /* a register access hit a gated peripheral */

/* Peripheral models register here to hear about clock changes.
 * The listener is called at once with the current mask, then on every change. */
typedef void (*pmu_clock_listener_t)(uint32_t active_mask);
void pmu_add_clock_listener(pmu_clock_listener_t fn);

/* Stands in for the CPU's WFI instruction: halts the CPU until an enabled
 * interrupt is pending (and serviced). Enters SLEEP or STOP depending on
 * PMU_SLEEPDEEP. Returns 0 on wake-up, -1 on timeout. */
int cpu_wfi(uint32_t timeout_ms);

#endif
