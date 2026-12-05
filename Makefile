.RECIPEPREFIX = >
CC      = gcc
CFLAGS  = -Wall -Wextra -g -O0 -pthread -Isim -Idrivers
SIM_SRC = $(wildcard sim/*.c)
DRV_SRC = $(wildcard drivers/*.c)
TESTS   = test_mmio test_irq test_timer test_dma test_dma_drv test_pm

.PHONY: all run demo run-demo asan clean

all: $(TESTS) sensor_demo

test_%: test/test_%.c $(SIM_SRC) $(DRV_SRC)
> $(CC) $(CFLAGS) $^ -o $@

sensor_demo: demo/main.c $(SIM_SRC) $(DRV_SRC)
> $(CC) $(CFLAGS) $^ -o $@

demo: sensor_demo

run: $(TESTS)
> for t in $(TESTS); do ./$$t || exit 1; done

run-demo: sensor_demo
> ./sensor_demo

# optional: rebuild every test with AddressSanitizer + UBSan and run it
asan:
> for t in $(TESTS); do $(CC) $(CFLAGS) -fsanitize=address,undefined test/$$t.c $(SIM_SRC) $(DRV_SRC) -o /tmp/vsoc_asan_$$t && /tmp/vsoc_asan_$$t >/dev/null || exit 1; echo "asan ok: $$t"; done

clean:
> rm -f $(TESTS) sensor_demo
