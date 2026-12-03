#include <stdint.h>
#include "common.h"

#define NNODES  256
#define LAPS     64
#define LINE_BYTES 64

struct node {
    struct node *next;
    uint64_t pad[7];
};

static struct node arena[NNODES]
    __attribute__((aligned(64)));

static void build_permutation(void) {
    uint16_t perm[NNODES];
    int i;
    for (i = 0; i < NNODES; i++) perm[i] = i;

    uint32_t lfsr = 0xACE1u;
    for (i = NNODES - 1; i > 0; i--) {
        uint32_t bit;
        bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (lfsr >> 1) | (bit << 15);
        int j = lfsr % (i + 1);
        uint16_t tmp = perm[i];
        perm[i] = perm[j];
        perm[j] = tmp;
    }

    for (i = 0; i < NNODES - 1; i++) {
        arena[perm[i]].next = &arena[perm[i + 1]];
    }
    arena[perm[NNODES - 1]].next = &arena[perm[0]];
}

__attribute__((noinline))
uint64_t loop(struct node *head) {
    struct node *cur = head;
    uint64_t sum = 0;
    int i;

    for (i = 0; i < NNODES * LAPS; i++) {
        sum += (uint64_t)cur;
        cur = cur->next;
    }
    return sum;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    build_permutation();

    struct node *head = &arena[0];
    /* Warm the cache by traversing once */
    {
        struct node *w = head;
        int i;
        for (i = 0; i < NNODES; i++) w = w->next;
    }

    ROI_BEGIN();
    uint64_t t = loop(head);
    ROI_END();
    volatile uint64_t a = t;
}
