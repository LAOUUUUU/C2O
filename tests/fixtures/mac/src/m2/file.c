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
    long long page = 0;
    size_t plen = sizeof page;
    int r = sysctlbyname("hw.pagesize", &page, &plen, 0, 0);
    printf("file: hw.pagesize %lld (%d, %zu bytes)\n", page, r, plen);
    printf("file: mmap of 0 bytes %s\n", mmap(0, 0, PROT_READ, MAP_ANON | MAP_PRIVATE, -1, 0) == MAP_FAILED ? "fails" : "works");
    return 0;
}
