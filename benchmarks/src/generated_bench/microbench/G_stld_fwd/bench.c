#include <stdint.h>
#include "common.h"

#define ITERS 4096

static volatile uint64_t pad[8];

__attribute__((noinline))
uint64_t loop(uint64_t init) {
    volatile uint64_t slot;
    uint64_t val = init;
    int i;

    for (i = 0; i < ITERS; i++) {
        slot = val;
        val = slot;
        val = val + 1;

        slot = val;
        val = slot;
        val = val + 1;

        slot = val;
        val = slot;
        val = val + 1;

        slot = val;
        val = slot;
        val = val + 1;
    }
    return val;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    uint64_t t = loop((uint64_t)argc);
    ROI_END();
    volatile uint64_t a = t;
}
