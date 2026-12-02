/* M2 refusal fixture: uses a libSystem variable C2O's libSystem v0
 * doesn't have (optarg): dyld refuses to start it. Our own code. */
#include <stdio.h>
#include <unistd.h>

int main(void) {
    printf("missdata: optarg %p\n", (void *)optarg);
    return 0;
}
