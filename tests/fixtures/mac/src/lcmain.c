/* M1 fixture: an ordinary macOS program (LC_MAIN, dyld, libSystem). M1
 * refuses it cleanly ("needs dyld"); M2 will run it. Our own code. */
#include <stdio.h>

int main(void) {
    printf("Hello from an LC_MAIN program\n");
    return 0;
}
