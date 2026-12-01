/* A program for the pktest personality, which exists only while the
 * pktest pack's kernel module is loaded (svc #0x7D, native numbering).
 * Built with the user library compiled for that gate. arg 1: sleep that
 * many ms first (so a test can try to remove the pack while it runs), or
 * "exec": exec /bin/hello 5. Exits 7. Our own code. */
#include "c2o.h"

int main(int argc, char **argv) {
    /* "exec": become a native program (hello, exit 5), giving up the
     * pktest personality, so its module can unload while we still run. */
    if (argc > 1 && strcmp(argv[1], "exec") == 0) {
        static const char *const hv[] = { "hello", "5", 0 };
        execv("/bin/hello", hv);
        return 99;
    }
    long ms = arg_num(argc, argv);
    if (ms > 0) sys_sleep_ms(ms);
    print("pktest: hello through the pack's personality, pid ");
    print_num(sys_getpid());
    print("\n");
    return 7;
}
