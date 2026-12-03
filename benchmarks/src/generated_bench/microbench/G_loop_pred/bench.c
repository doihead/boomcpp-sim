#include <stdint.h>
#include "common.h"

#define OUTER 256

static volatile int trip_counts[8] = {7, 13, 19, 23, 29, 37, 41, 43};

__attribute__((noinline))
int work(int init) {
    int acc = init;
    int outer;
    int t0 = trip_counts[0];
    int t1 = trip_counts[1];
    int t2 = trip_counts[2];
    int t3 = trip_counts[3];
    int t4 = trip_counts[4];
    int t5 = trip_counts[5];
    int t6 = trip_counts[6];
    int t7 = trip_counts[7];

    for (outer = 0; outer < OUTER; outer++) {
        int i;
        for (i = 0; i < t0; i++) { acc ^= (acc << 3) + i; }
        for (i = 0; i < t1; i++) { acc ^= (acc << 3) + i; }
        for (i = 0; i < t2; i++) { acc ^= (acc << 3) + i; }
        for (i = 0; i < t3; i++) { acc ^= (acc << 3) + i; }
        for (i = 0; i < t4; i++) { acc ^= (acc << 3) + i; }
        for (i = 0; i < t5; i++) { acc ^= (acc << 3) + i; }
        for (i = 0; i < t6; i++) { acc ^= (acc << 3) + i; }
        for (i = 0; i < t7; i++) { acc ^= (acc << 3) + i; }
    }

    return acc;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    ROI_BEGIN();
    int t = work(argc);
    ROI_END();
    volatile int a = t;
}
