#include <stdint.h>
#include "common.h"

/*
 * Speculative load wakeup failure amplification.
 *
 * 512 cache-line-sized nodes (32KiB, exceeds 16KiB L1D, fits 512KiB L2)
 * in a random permutation ring. Each of 16384 chase steps loads the node's
 * value (L1D miss ~65%, hits L2), then performs 8 INDEPENDENT additions
 * that all depend directly on the loaded value. The pointer chase serializes
 * the loads (no MLP).
 *
 * BOOM fires spec_ld_wakeup at dcache s1 (lsu.scala:1288-1293), speculatively
 * waking ALL dependents of the load. When the load misses L1D (detected at
 * s2+1), ALL 8 speculated dependents must be squashed and replayed
 * (lsu.scala:1414-1424). With 8 dependents per miss, the replay cost is
 * amplified 8x compared to a single-dependent pointer chase.
 *
 * gem5 models this with boom_spec_ld_miss_penalty=23. The question is
 * whether this penalty correctly accounts for the number of squashed
 * dependents.
 *
 * Cache warmed before ROI with 2 full ring traversals.
 */

#define NNODES 512
#define NCHASE 16384
#define NWARM  1024

struct node {
    struct node *next;
    uint64_t val;
    uint64_t pad[6];
};

static struct node ring[NNODES] __attribute__((aligned(64)));

static void init_ring(void) {
    int perm[NNODES];
    int i;
    for (i = 0; i < NNODES; i++) perm[i] = i;

    unsigned lfsr = 0xACE1u;
    for (i = NNODES - 1; i > 0; i--) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
        int j = lfsr % (i + 1);
        int tmp = perm[i];
        perm[i] = perm[j];
        perm[j] = tmp;
    }
    for (i = 0; i < NNODES; i++) {
        ring[perm[i]].next = &ring[perm[(i + 1) % NNODES]];
        ring[perm[i]].val = (uint64_t)(perm[i] * 7 + 3);
    }
}

__attribute__((noinline))
uint64_t loop(struct node *head) {
    struct node *p = head;
    uint64_t a = 0, b = 0, c = 0, d = 0;
    uint64_t e = 0, f = 0, g = 0, h = 0;
    int i;

    for (i = 0; i < NCHASE; i++) {
        uint64_t v = p->val;
        a += v + 1;
        b += v + 2;
        c += v + 3;
        d += v + 4;
        e += v + 5;
        f += v + 6;
        g += v + 7;
        h += v + 8;
        p = p->next;
    }
    return a + b + c + d + e + f + g + h;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    init_ring();

    struct node *p = &ring[0];
    int i;
    for (i = 0; i < NWARM; i++) p = p->next;

    ROI_BEGIN();
    uint64_t t = loop(&ring[0]);
    ROI_END();
    volatile uint64_t a = t + (uint64_t)p;
}
