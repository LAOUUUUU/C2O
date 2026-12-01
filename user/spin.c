/* Busy for arg milliseconds (never sleeps), then exit 0. */
#include "c2o.h"

int main(int argc, char **argv) {
    long arg = arg_num(argc, argv);
    long end = sys_clock_ms() + arg;
    volatile long n = 0;
    while (sys_clock_ms() < end)
        for (int i = 0; i < 10000; i++) n++;
    return 0;
}
