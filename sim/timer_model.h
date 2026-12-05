#ifndef TIMER_MODEL_H
#define TIMER_MODEL_H

#include "timer_regs.h"

/* Register the timer on the bus and start its "hardware" thread */
void timer_model_init(void);
void timer_model_shutdown(void);

#endif
