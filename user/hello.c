/* The first EL0 program: say hello, exit with the argument it was given. */
#include "c2o.h"

int main(int argc, char **argv) {
    long arg = arg_num(argc, argv);
    print("c2o: user: hello from EL0, pid ");
    print_num(sys_getpid());
    print("\n");
    return (int)arg;
}
