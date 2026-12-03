#include <stdint.h>
#include "common.h"

#define NNODES 1024
#define REPS   32

struct node {
    struct node *next;
    uint64_t pad[7];
};

static struct node arena[NNODES];

static void init_chain(void) {
    uint8_t visited[NNODES];
    int i;
    for (i = 0; i < NNODES; i++) visited[i] = 0;

    uint16_t lfsr = 0xACE1u;
    int cur = 0;
    visited[0] = 1;
    int placed = 1;

    while (placed < NNODES) {
        lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
        int candidate = lfsr % NNODES;
        if (!visited[candidate]) {
            arena[cur].next = &arena[candidate];
            visited[candidate] = 1;
            cur = candidate;
            placed++;
        }
    }
    arena[cur].next = &arena[0];
}

__attribute__((noinline))
uint64_t loop(struct node *head, int total) {
    struct node *p = head;
    uint64_t sum = 0;
    int i;

    for (i = 0; i < total; i++) {
        p = p->next;
        sum += (uint64_t)p;
    }
    return sum;
}

int main(int argc, char *argv[]) {
    argc &= 10000;
    init_chain();

    ROI_BEGIN();
    uint64_t t = loop(&arena[0], NNODES * REPS + argc);
    ROI_END();
    volatile uint64_t a = t;
}
