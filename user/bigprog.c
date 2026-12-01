/* K8 part b: run from a program file of more than 6 MiB, over the old 4 MiB
 * exec limit. The boot test (ktest_exec.c) writes /tmp/bigprog: this
 * program followed by 6 MiB of padding the loader never maps; exec still
 * reads the whole file, into the file view window instead of one heap
 * block. Our own code. */
#include "c2o.h"

int main(int argc, char **argv) {
    struct c2o_stat st;
    if (argc < 1 || sys_stat(argv[0], strlen(argv[0]), &st) || st.size < (6u << 20))
        fail("bigprog", "started from a file over 6 MiB", argc);
    print("c2o: user: bigprog: started from a file over 6 MiB\n");
    return 0;
}
