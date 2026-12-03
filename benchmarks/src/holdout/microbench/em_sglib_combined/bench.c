/* Auto-generated wrapper for embench sglib-combined.
 *
 * Replaces embench's shared main.c with the microbench convention:
 * ROI_BEGIN() / ROI_END() bracket the timed work, instead of the
 * start_trigger() / stop_trigger() calls embench uses upstream.
 *
 * Generated from the Embench sources by the CHIA gem5-alignment flow (embench_convert.py).
 */

#include "common.h"
#include "support.h"

int main(int argc __attribute__((unused)),
         char *argv[] __attribute__((unused)))
{
    volatile int result;
    int correct;

    initialise_benchmark();
    warm_caches(WARMUP_HEAT);

    ROI_BEGIN();
    result = benchmark();
    ROI_END();

    correct = verify_benchmark(result);
    return !correct;
}
