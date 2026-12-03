#include <stdio.h>
#include <stdint.h>
#include "tma_counters.h"
static inline uint64_t csr_cycle(void){ uint64_t v; asm volatile("csrr %0, mcycle":"=r"(v)); return v; }
static inline uint64_t csr_instret(void){ uint64_t v; asm volatile("csrr %0, minstret":"=r"(v)); return v; }
static inline uint64_t csr_hpm3(void){ uint64_t v; asm volatile("csrr %0, mhpmcounter3":"=r"(v)); return v; }
static inline uint64_t csr_hpm4(void){ uint64_t v; asm volatile("csrr %0, mhpmcounter4":"=r"(v)); return v; }
volatile uint64_t buf[4096];
int main(void) {
  // HPM: counter 3 = event class 0 mask bit 0 (exception?) -- use the BOOM encoding: eventSel = (mask << 8) | class.
  // class 0 bit 0 = exception, class 1 bit 2 = load; class 1 bit 1 = branch  (BOOM v3 CSR event map)
  asm volatile("csrw mhpmevent3, %0" :: "r"((1UL << 8) | 1));   // class 1, mask bit0 (load)
  asm volatile("csrw mhpmevent4, %0" :: "r"((1UL << 9) | 1));   // class 1, mask bit1 (store)
  uint64_t c0 = csr_cycle(), i0 = csr_instret();
  tma_snapshot();                       // snapshot 1 = region start
  uint64_t sum = 0;
  for (int r = 0; r < 20; r++) for (int i = 0; i < 4096; i += 7) { buf[i] = buf[(i * 13) & 4095] + i; sum += buf[i] & 3; }
  tma_release_snapshot();
  uint64_t c1 = csr_cycle(), i1 = csr_instret();
  printf("csr: cycles=%lu instret=%lu hpm3(loads)=%lu hpm4(stores)=%lu sum=%lu\n", c1 - c0, i1 - i0, csr_hpm3(), csr_hpm4(), sum);
  tma_snapshot();                       // freeze a consistent set and print it
  printf("mmio: cycles=%lu instret=%lu\n", tma_read(TMA_CYCLES), tma_read(TMA_INSTRET));
  tma_dump_all();
  tma_release_snapshot();
  return 0;
}
