# Virtual SoC: IRQ + DMA + power management, with no hardware

A small SoC simulated in plain C, plus the drivers that run on it. The "hardware"
(interrupt controller, timer, DMA engine, power/clock unit) is a set of C models
running on threads. The drivers talk to it only through `mmio_read32()` /
`mmio_write32()`, exactly as firmware talks to memory-mapped registers.

## Build and run

    make run         # run all 6 test programs
    make run-demo    # run the sensor-logger demo
    make asan        # (optional) rebuild the tests with AddressSanitizer + UBSan
    make clean

Needs `gcc`, `make` and pthreads (`sudo apt install build-essential`).

## Layout

    sim/       the simulated hardware ("silicon")
      soc_regs.h        memory map: SRAM, INTC, TIMER, DMA, PMU base addresses, IRQ numbers
      mmio.c/.h         the bus: address decoder, SRAM (mutex protected), unmapped = bus fault
      intc.c/.h         interrupt controller + the CPU interrupt thread, WFI support
      timer_model.c/.h  one-shot / periodic timer (microsecond units)
      dma_model.c/.h    2-channel DMA engine, shared IRQ line, abort, fixed/incrementing addresses
      pmu_model.c/.h    clock gating, SLEEP / STOP modes, wake-up, cpu_wfi()
      *_regs.h          register offsets and bit definitions: the "datasheets"
    drivers/   the firmware under development
      irq.c/.h          register ISRs, enable/mask, global enable, priority dispatch
      timer_drv.c/.h    start one-shot / periodic timers with a callback
      dma_drv.c/.h      async + blocking copies, software request queue, callbacks
      pm.c/.h           reference-counted clock gating, SLEEP / STOP entry rules
    test/      one test program per component
    demo/      a low-power sensor logger that uses everything together

## Memory map

| Block | Base | Notes |
|---|---|---|
| SRAM  | `0x20000000` | 64 KB |
| INTC  | `0x40000000` | enable, pending, clear (W1C), active, global |
| TIMER | `0x40001000` | ctrl, load, value, status |
| DMA   | `0x40002000` | 2 channels, stride 0x20: src, dst, len, ctrl, status, remain |
| PMU   | `0x40003000` | clock enable, sleep-deep, wake clocks, status, active clocks, counters |

## How an interrupt travels

    peripheral thread --intc_raise()--> INTC pending bit
        --(enabled and global on)--> CPU thread calls irq_vector()
        --> acks the lowest-numbered active IRQ, calls its handler
        --> timer_drv / dma_drv ISR --> your callback

## What each step taught

1. **MMIO bus**: a register is just a function call that reaches a handler. Drivers never see the difference.
2. **Interrupts**: enable vs global mask, pending bits that survive masking, write-1-to-clear, priority by number.
3. **Timer**: a peripheral that runs by itself and interrupts you; fixed-deadline reloads so it never drifts.
4. **DMA engine**: data moves while the CPU runs; one shared IRQ line means the ISR must check every channel.
5. **DMA driver**: requests queue in software when both channels are busy; callbacks may start the next transfer;
   a blocking wrapper that stays safe when it times out.
6. **Power management**: gating a clock freezes a peripheral and kills its registers; SLEEP vs STOP;
   a wake source must have its clock alive and its interrupt enabled, or STOP would never end.

## Things worth knowing

- **Threads stand in for hardware.** Each peripheral is a thread plus a mutex-protected register file.
  On a real single-core MCU you would protect driver state by disabling interrupts; here the CPU is two
  threads, so the drivers use a mutex instead.
- **The lost-wakeup race.** If an interrupt arrives between "check my flag" and "go to sleep", you can sleep
  through it. Real firmware closes the window by disabling interrupts, checking, executing WFI (which wakes
  on a pending interrupt even while masked) and re-enabling. `demo/main.c` follows that pattern.
- **A driver must power its device first.** Writes to a clock-gated peripheral are silently lost, as on real
  silicon. The demo enables the DMA clock before each transfer and disables it afterwards.
- **Timing tests have generous limits** because a VM can be slow. If one fails once, re-run it; if it keeps
  failing, widen the limit or give the VM more than one CPU core.

## Moving toward real hardware

Every driver goes through `mmio_read32()` / `mmio_write32()`. Replace those two functions with
`*(volatile uint32_t *)addr` accesses, point the base addresses at a real chip's registers, and swap the
mutexes for interrupt masking or RTOS primitives. Most of the driver logic carries over unchanged.

## Ideas to extend it

- A UART model with a TX FIFO, fed by DMA with a fixed destination address (`dst_fixed` already exists).
- Scatter-gather DMA: a linked list of descriptors instead of one register set per transfer.
- Interrupt priorities and nesting.
- Run the drivers under FreeRTOS on the POSIX port and replace the polling waits with semaphores.
- A watchdog timer that resets the system if the main loop stops running.
- Debug with `gdb`: set a breakpoint in `irq_vector` and step into a handler.
