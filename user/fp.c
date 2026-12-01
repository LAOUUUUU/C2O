/* FP/SIMD state must survive switches: load a pattern into v0-v31, FPCR
 * and FPSR, keep giving the CPU away (yields, and spins long enough to be
 * preempted), then compare. arg seeds the pattern. */
#include "c2o.h"

int fp_check(const uint64_t *in, uint64_t *out, long rounds, uint64_t fpcr, uint64_t fpsr, uint64_t *ctl);

int main(long arg) {
    static uint64_t in[64], out[64], ctl[2];
    for (int i = 0; i < 64; i++) in[i] = 0x0f00000000000000ull * (uint64_t)arg + 0x1234567800000000ull + (uint64_t)i * 0x10101 + (uint64_t)arg;
    uint64_t fpcr = (uint64_t)(arg % 4) << 22;          /* RMode */
    uint64_t fpsr = 1ull << (arg % 5);                   /* one cumulative flag */
    fp_check(in, out, 40, fpcr, fpsr, ctl);
    for (int i = 0; i < 64; i++)
        if (out[i] != in[i]) fail("fp", "vector register changed", i);
    if (ctl[0] != fpcr) fail("fp", "fpcr changed", (long)ctl[0]);
    if (ctl[1] != fpsr) fail("fp", "fpsr changed", (long)ctl[1]);
    print("c2o: user: fp ok (seed ");
    print_num(arg);
    print(")\n");
    return 0;
}
