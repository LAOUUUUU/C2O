/* M2 fixture built WITHOUT the Apple SDK: clang + ld64.lld against our own
 * libSystem.tbd (mk/mac.mk). Its own declarations, no headers. Runs on
 * macOS too (same install name and symbols). Our own code. */
typedef unsigned long size_t;
int printf(const char *, ...);
void *malloc(size_t);
void free(void *);
char *strcpy(char *, const char *);
size_t strlen(const char *);

int main(int argc, char **argv) {
    char *p = malloc(64);
    strcpy(p, "linked against our own libSystem.tbd");
    printf("tbdhello: %s (%zu bytes), argc %d, %s\n", p, strlen(p), argc, argc > 1 ? argv[1] : "-");
    free(p);
    return 3;
}
