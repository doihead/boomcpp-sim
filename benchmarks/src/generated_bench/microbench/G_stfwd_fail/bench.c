#include <stdint.h>
#include "common.h"

#define ITERS 4096

__attribute__((noinline))
uint64_t work(uint64_t init) {
    volatile uint64_t slot;
    uint64_t val = init;
    int i;

    for (i = 0; i < ITERS; i++) {
        *((volatile uint8_t *)&slot) = (uint8_t)val;

        val = slot;
        val += 1;

        *((volatile uint8_t *)&slot) = (uint8_t)val;

        val = slot;
        val += 1;

        *((volatile uint8_t *)&slot) = (uint8_t)val;

        val = slot;
        val += 1;

        *((volatile uint8_t *)&slot) = (uint8_t)val;

        val = slot;
        val += 1;
    }
    return val;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = work((uint64_t)argc);
    ROI_END();
    volatile uint64_t r = t;
}
