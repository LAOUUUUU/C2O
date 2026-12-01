/* Busy for arg million loop turns without a single system call: only the
 * timer can take the CPU away from it. */
#include "c2o.h"

int main(int argc, char **argv) {
    long arg = arg_num(argc, argv);
    for (volatile long i = 0; i < arg * 1000000; i++) {}
    return 0;
}
