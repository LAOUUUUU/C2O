/* M2 fixture: file I/O through stdio and the system calls. Our own code. */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>

int main(void) {
    const char *path = "/tmp/m2-file.txt";
    FILE *f = fopen(path, "w");
    if (!f) return 1;
    for (int i = 1; i <= 100; i++) fprintf(f, "line %d of the test file\n", i);
    fclose(f);
    f = fopen(path, "r");
    char line[64];
    int lines = 0;
    while (fgets(line, sizeof line, f)) lines++;
    printf("file: %d lines, last [%.*s]\n", lines, (int)strcspn(line, "\n"), line);
    fseek(f, 7, SEEK_SET);
    printf("file: at %ld after seeking, next char [%c]\n", ftell(f), fgetc(f));
    fclose(f);
    f = fopen(path, "a");
    fputs("appended\n", f);
    fclose(f);
    int fd = open(path, O_RDONLY);
    struct stat st;
    fstat(fd, &st);
    printf("file: %lld bytes, a regular file: %s\n", (long long)st.st_size, S_ISREG(st.st_mode) ? "yes" : "no");
    char buf[9] = { 0 };
    pread(fd, buf, 8, st.st_size - 9);
    printf("file: pread found [%s], offset still %lld\n", buf, (long long)lseek(fd, 0, SEEK_CUR));
    ssize_t n = read(fd, buf, 4);
    printf("file: read %zd bytes [%.4s]\n", n, buf);
    close(fd);
    printf("file: opening a missing file gives %s\n", fopen("/tmp/m2-no/such", "r") ? "a file" : "NULL");
    /* one write and one read of more than 64 KiB (C2O's native calls move
     * at most 64 KiB each: the Darwin call must loop) */
    static char big[100000], back[100000];
    for (int i = 0; i < (int)sizeof big; i++) big[i] = (char)('a' + i % 26);
    fd = open("/tmp/m2-big.bin", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ssize_t w = write(fd, big, sizeof big);
    close(fd);
    fd = open("/tmp/m2-big.bin", O_RDONLY);
    ssize_t rd = read(fd, back, sizeof back);
    close(fd);
    printf("file: one write of %zd bytes, one read of %zd, %s\n", w, rd, memcmp(big, back, sizeof big) ? "different" : "the same");
    long long page = 0;
    size_t plen = sizeof page;
    int r = sysctlbyname("hw.pagesize", &page, &plen, 0, 0);
    printf("file: hw.pagesize %lld (%d, %zu bytes)\n", page, r, plen);
    printf("file: mmap of 0 bytes %s\n", mmap(0, 0, PROT_READ, MAP_ANON | MAP_PRIVATE, -1, 0) == MAP_FAILED ? "fails" : "works");
    return 0;
}
