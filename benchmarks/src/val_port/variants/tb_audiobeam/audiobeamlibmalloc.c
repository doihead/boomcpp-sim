#include "audiobeamlibmalloc.h"

#define AUDIOBEAM_HEAP_SIZE 10000

/* PORTED (val_port): 8-byte alignment (pristine: 4).  The pristine allocator
 * targets 32-bit machines; on rv64 the 4-byte-aligned blocks hold doubles and
 * pointers, so BOOM/gem5 trap with store-address-misaligned (spike+pk hid it). */
static char audiobeam_simulated_heap[ AUDIOBEAM_HEAP_SIZE ] __attribute__((aligned(16)));
static unsigned int audiobeam_freeHeapPos;

void *audiobeam_malloc( unsigned int numberOfBytes )
{
  void *currentPos = ( void * )&audiobeam_simulated_heap[  audiobeam_freeHeapPos  ];
  /* Get an 8-byte address for alignment purposes (PORTED: was 4) */
  audiobeam_freeHeapPos += ( ( numberOfBytes + 8 ) & ( unsigned int )0xfffffff8 );
  return currentPos;
}
