#include <stdint.h>
#include "common.h"

#define ITERS 1024

static uint64_t store_arr[256];

__attribute__((noinline))
uint64_t work(uint64_t init) {
    uint64_t val = init;
    unsigned lfsr = 0xACE1u;
    int i;

    for (i = 0; i < ITERS; i++) {
        __asm__ volatile(
            "sd %0, 0(%1)\n\t"
            "sd %0, 8(%1)\n\t"
            "sd %0, 16(%1)\n\t"
            "sd %0, 24(%1)\n\t"
            "sd %0, 32(%1)\n\t"
            "sd %0, 40(%1)\n\t"
            "sd %0, 48(%1)\n\t"
            "sd %0, 56(%1)\n\t"
            "sd %0, 64(%1)\n\t"
            "sd %0, 72(%1)\n\t"
            "sd %0, 80(%1)\n\t"
            "sd %0, 88(%1)\n\t"
            "sd %0, 96(%1)\n\t"
            "sd %0, 104(%1)\n\t"
            "sd %0, 112(%1)\n\t"
            "sd %0, 120(%1)\n\t"
            "sd %0, 128(%1)\n\t"
            "sd %0, 136(%1)\n\t"
            "sd %0, 144(%1)\n\t"
            "sd %0, 152(%1)\n\t"
            "sd %0, 160(%1)\n\t"
            "sd %0, 168(%1)\n\t"
            "sd %0, 176(%1)\n\t"
            "sd %0, 184(%1)\n\t"
            :
            : "r"(val), "r"(store_arr + (lfsr & 0xF) * 2)
            : "memory"
        );
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
        val += lfsr;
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
