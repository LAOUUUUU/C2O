/* FP/SIMD state must survive switches: load a pattern into v0-v31, FPCR
 * and FPSR, keep giving the CPU away (yields, and spins long enough to be
 * preempted), then compare. arg seeds the pattern. */
#include "c2o.h"

int fp_check(const uint64_t *in, uint64_t *out, long rounds, uint64_t fpcr, uint64_t fpsr, uint64_t *ctl);
void fp_read(uint64_t *out, uint64_t *ctl);

int main(int argc, char **argv) {
    long arg = arg_num(argc, argv);
    static uint64_t in[64], out[64], ctl[3];
    /* A new process starts with every FP/SIMD register zero: nothing
     * leaks in from the processes before it. */
    fp_read(out, ctl);
    for (int i = 0; i < 64; i++)
        if (out[i]) fail("fp", "vector register not zero at start", i);
    if (ctl[0] || ctl[1] || ctl[2]) fail("fp", "fpcr/fpsr/tpidr not zero at start", (long)(ctl[0] | ctl[1]));
    for (int i = 0; i < 64; i++) in[i] = 0x0f00000000000000ull * (uint64_t)arg + 0x1234567800000000ull + (uint64_t)i * 0x10101 + (uint64_t)arg;
    uint64_t fpcr = (uint64_t)(arg % 4) << 22;          /* RMode */
    uint64_t fpsr = 1ull << (arg % 5);                   /* one cumulative flag */
    fp_check(in, out, 40, fpcr, fpsr, ctl);
    for (int i = 0; i < 64; i++)
        if (out[i] != in[i]) fail("fp", "vector register changed", i);
    if (ctl[0] != fpcr) fail("fp", "fpcr changed", (long)ctl[0]);
    if (ctl[1] != fpsr) fail("fp", "fpsr changed", (long)ctl[1]);
    if (ctl[2] != in[0]) fail("fp", "tpidr_el0 changed", (long)ctl[2]);
    /* Every fp process has its pattern at the same address: each must
     * still see its own (separate address spaces). */
    for (int i = 0; i < 64; i++)
        if (in[i] != 0x0f00000000000000ull * (uint64_t)arg + 0x1234567800000000ull + (uint64_t)i * 0x10101 + (uint64_t)arg)
            fail("fp", "memory changed by another process", i);
    print("c2o: user: fp ok (seed ");
    print_num(arg);
    print(")\n");
    return 0;
}
