/* sleep MS: sleep that many milliseconds. Our own code. */
#include "c2o.h"

int main(int argc, char **argv) {
    long ms = arg_num(argc, argv);
    return sys_sleep_ms(ms) ? 1 : 0;
}
