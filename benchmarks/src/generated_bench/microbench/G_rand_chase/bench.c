#include <stdint.h>
#include "common.h"

/* Serial pointer-chase through a PERMUTED 64KiB linked list.
 * Targets L1D miss handling gap (MD residual 12.54%, gem5 too fast).
 * LFSR-shuffled traversal order defeats hardware prefetching.
 * 4096 nodes x 16 bytes = 64KiB, 2 passes.
 */

#define NNODES 4096
#define NPASS  2

struct node {
    int val;
    struct node *next;
};

static struct node list[NNODES] __attribute__((aligned(64)));
static int perm[NNODES];

__attribute__((noinline))
int loop(int zero, struct node *head) {
    int t = 0;
    for (int pass = 0; pass < NPASS; pass++) {
        struct node *cur = head;
        while (cur != (void*)0) {
            t += cur->val;
            cur = cur->next;
        }
    }
    return t;
}

int main(int argc, char *argv[]) {
    argc &= 10000;

    /* LFSR-based Fisher-Yates shuffle for deterministic permutation */
    for (int i = 0; i < NNODES; i++) perm[i] = i;
    uint32_t lfsr = 0xDEADBEEFu;
    for (int i = NNODES - 1; i > 0; i--) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xD0000001u);
        int j = (int)(lfsr % (unsigned)(i + 1));
        int tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
    }

    /* Build linked list in permuted order */
    for (int i = 0; i < NNODES; i++) list[i].val = i;
    for (int i = 0; i < NNODES - 1; i++) {
        list[perm[i]].next = &list[perm[i + 1]];
    }
    list[perm[NNODES - 1]].next = (void*)0;

    struct node *head = &list[perm[argc]];

    ROI_BEGIN();
    int t = loop(argc, head);
    ROI_END();
    volatile int a = t;
}
