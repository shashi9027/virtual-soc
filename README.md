# Virtual SoC: IRQ, DMA and Power Management in C

A small System-on-Chip simulated in C, together with the drivers that run on it. **No hardware needed.**

The interrupt controller, timer, DMA engine and power/clock unit are C models running on threads. The drivers talk to them only through `mmio_read32()` / `mmio_write32()`, the way firmware talks to memory-mapped registers.

## Features

- **MMIO bus** with address decoding, 64 KB of SRAM and bus faults on unmapped addresses
- **Interrupt controller** with per-IRQ enable, global mask, pending bits, write-1-to-clear and WFI
- **Timer driver** for one-shot and periodic callbacks, using fixed-deadline reloads to avoid drift
- **2-channel DMA** with a shared IRQ line, software request queue, abort, and async or blocking copies
- **Power management** with reference-counted clock gating and SLEEP / STOP modes
- **Tests** for each component, plus a low-power sensor logger demo

## Getting started

You need `gcc`, `make` and pthreads. On Ubuntu or Debian:

```bash
sudo apt install build-essential git
git clone https://github.com/shashi9027/virtual-soc.git
cd virtual-soc
```

| Command | What it does |
|---|---|
| `make run` | Run all 6 test programs |
| `make run-demo` | Run the sensor logger demo |
| `make asan` | Rebuild the tests with AddressSanitizer and UBSan (optional) |
| `make clean` | Remove build output |

## Project layout

```text
sim/        simulated hardware ("silicon")
  soc_regs.h        memory map and IRQ numbers
  mmio.c/.h         bus: address decoder, mutex-protected SRAM, bus faults
  intc.c/.h         interrupt controller, CPU interrupt thread, WFI support
  timer_model.c/.h  one-shot / periodic timer (microsecond units)
  dma_model.c/.h    2-channel DMA engine, abort, fixed/incrementing addresses
  pmu_model.c/.h    clock gating, SLEEP / STOP, wake-up, cpu_wfi()
  *_regs.h          register offsets and bit definitions (the "datasheets")
drivers/    firmware
  irq.c/.h          ISR registration, masking, priority dispatch
  timer_drv.c/.h    timers with callbacks
  dma_drv.c/.h      DMA copies, request queue, callbacks
  pm.c/.h           clock gating and sleep entry rules
test/       one test program per component
demo/       low-power sensor logger using everything together
```

## Memory map

| Block | Base address | Registers |
|---|---|---|
| SRAM  | `0x20000000` | 64 KB |
| INTC  | `0x40000000` | enable, pending, clear (W1C), active, global |
| TIMER | `0x40001000` | ctrl, load, value, status |
| DMA   | `0x40002000` | 2 channels, stride `0x20`: src, dst, len, ctrl, status, remain |
| PMU   | `0x40003000` | clock enable, sleep-deep, wake clocks, status, active clocks, counters |

## Interrupt flow

```mermaid
flowchart TD
    A["Peripheral thread calls intc_raise()"] --> B["INTC sets pending bit"]
    B -->|"IRQ enabled and global interrupts on"| C["CPU thread calls irq_vector()"]
    C --> D["Acknowledge lowest-numbered active IRQ"]
    D --> E["Driver ISR: timer_drv or dma_drv"]
    E --> F["Application callback"]
```

## Design notes

- **Threads stand in for hardware.** Each peripheral is a thread with a mutex-protected register file. A single-core MCU would protect driver state by disabling interrupts, but here the CPU is two threads, so the drivers use a mutex.
- **Lost-wakeup race.** An interrupt arriving between "check the flag" and "go to sleep" can be missed. Real firmware disables interrupts, checks, executes WFI (which wakes on a pending interrupt even while masked) and re-enables them. `demo/main.c` follows this pattern.
- **Power the device first.** Writes to a clock-gated peripheral are silently lost. The demo enables the DMA clock before each transfer and disables it afterwards.
- **STOP needs a valid wake source.** Its clock must be running and its interrupt enabled, otherwise STOP would never end.
- **Timing tests have generous limits** because VMs can be slow. If one fails once, re-run it. If it keeps failing, widen the limit or give the VM more than one CPU core.

## Porting to real hardware

All drivers access registers through `mmio_read32()` / `mmio_write32()`. To port them:

1. Replace those two functions with `*(volatile uint32_t *)addr` accesses.
2. Point the base addresses and register definitions at the target chip.
3. Replace the mutexes with interrupt masking or RTOS primitives.

Most of the driver logic should carry over, though registers and behaviour differ between chips.

## Roadmap

- [ ] UART model with a TX FIFO, fed by DMA using a fixed destination address
- [ ] Scatter-gather DMA with linked descriptors
- [ ] Interrupt priorities and nesting
- [ ] Drivers on the FreeRTOS POSIX port, with semaphores instead of polling waits
- [ ] Watchdog timer

## Debugging

Build with debug symbols, run a program under `gdb`, set a breakpoint on `irq_vector` and step into a handler.
