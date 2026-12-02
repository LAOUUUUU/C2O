/* M2 refusal fixture: calls a libSystem function C2O's libSystem v0
 * doesn't have (getppid). dyld lists it at start, the program runs until
 * it calls it, then the stub stops it with the function's name. Our own code. */
#include <stdio.h>
#include <unistd.h>

int main(void) {
    puts("missfn: before the missing call");
    fflush(stdout);
    printf("missfn: parent %d\n", getppid());
    return 0;
}
