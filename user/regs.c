/* Every general register, NZCV and sp must survive system calls and
 * preemption at EL0 (the EL0 trap frame). */
#include "c2o.h"

long regs_check(long rounds, long seed);

int main(int argc, char **argv) {
    long arg = arg_num(argc, argv);
    long bad = regs_check(30, 0x100 + (arg & 0xff));   /* each process its own values */
    if (bad) fail("regs", "registers changed", bad);
    print("c2o: user: registers kept across system calls and preemption\n");
    return 0;
}
