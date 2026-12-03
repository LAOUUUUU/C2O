/* M2 fixture: a weak import that libSystem v0 doesn't export is NULL on
 * C2O (on macOS it is there). Expected output written by hand. Our own code. */
#include <stdio.h>
#include <unistd.h>
extern pid_t getppid(void) __attribute__((weak_import));

int main(void) {
    puts(getppid ? "weak: getppid is there" : "weak: getppid is missing (NULL)");
    return 0;
}
