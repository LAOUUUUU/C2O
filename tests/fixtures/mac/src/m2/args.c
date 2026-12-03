/* M2 fixture: arguments, environment and apple[] as dyld hands them to
 * main. Run as: env -i M2_A=one M2_B=two words ./args x "y z" (macrun on
 * C2O). Our own code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *base(const char *p) {
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}

int main(int argc, char **argv, char **envp, char **apple) {
    printf("args: argc %d, program %s\n", argc, base(argv[0]));
    for (int i = 1; i < argc; i++) printf("args: argv[%d] = [%s]\n", i, argv[i]);
    printf("args: argv[argc] is %s\n", argv[argc] ? "set" : "NULL");
    int n = 0;
    for (char **e = envp; *e; e++)
        if (!strncmp(*e, "M2_", 3)) printf("args: env %s\n", *e), n++;
    printf("args: %d M2_ variables\n", n);
    printf("args: getenv M2_B = [%s], missing = %s\n", getenv("M2_B"), getenv("M2_NOPE") ? "set" : "NULL");
    const char *exe = 0;
    for (char **a = apple; *a; a++)
        if (!strncmp(*a, "executable_path=", 16)) exe = *a + 16;
    printf("args: executable_path names %s\n", exe ? base(exe) : "nothing");
    return 5;
}
